"""Exercise native activity cards against an owned, durable TCP service."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_notification_activity import activity_state, unread_activity
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType as T, ServiceError

CASES = (
    "reaction", "poll", "no-sender", "no-content", "source-none", "blocked",
    "device-disabled", "device-disabled-read", "quiet", "read-before-popup", "verify-failure", "read-failure",
    "covered", "stale", "controller-closed", "cooldown", "distinct-kind",
)


def verify(binary: Path, qt_bin: Path | None, evidence: Path, scenario: str,
           theme: str, expected_qt: str | None) -> None:
    inputs = [
        "client/src/app_desktop/main.cpp",
        "client/src/app_desktop/notifications/activity_notifications.cpp",
        "client/src/app_desktop/notifications/activity_notifications.h",
        "client/src/app_desktop/tests/notification_activity_smoke.cpp",
        "client/src/app_desktop/tests/notification_activity_smoke.h",
        "client/src/notifications/activity_state.cpp",
        "client/src/transport/control_plane_client.cpp",
    ]
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns for name in inputs), "Rebuild activity inputs"
    hashes = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in inputs}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="desktop-notification-activity-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        preferences = capture / "Telegram-like"
        preferences.mkdir(parents=True)
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") +
            "\n[notifications]\nDesktop notifications=" +
            ("false" if scenario in ("device-disabled", "device-disabled-read") else "true") +
            "\nPlay a sound=true\n", encoding="utf-8")
        storage = {"db_file": str(folder / "service.sqlite3")}
        app = ServerApplication(**storage)
        original_dispatch = app.dispatch
        ui_session = ""
        held = False
        failed = False
        release = threading.Event()
        requests: list[str] = []

        def hold(marker: str) -> None:
            (capture / (marker + "-held")).write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 45
            while not release.is_set() and not (capture / (marker + "-release")).exists():
                if time.monotonic() > deadline:
                    raise TimeoutError("Owned activity gate " + marker)
                release.wait(.005)

        def dispatch(message, **options):
            nonlocal ui_session, held, failed
            kind = message.get("type")
            owned = bool(ui_session and message.get("session_id") == ui_session)
            if owned:
                requests.append(kind)
            if owned and kind == "notification_activity_read_request":
                if scenario == "covered" and not held:
                    held = True
                    hold("activity-read")
                if scenario == "read-failure" and not failed:
                    failed = True
                    with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned read write failure")):
                        return original_dispatch(message, **options)
            if owned and kind == "notification_activity_get_request" and scenario == "verify-failure" and not failed:
                failed = True
                with patch.object(app.chat_service, "get_notification_activity",
                                  side_effect=ServiceError(ErrorCode.UNKNOWN, "Owned verification failure")):
                    return original_dispatch(message, **options)
            response = original_dispatch(message, **options)
            if owned and kind == "notification_activity_get_request" and not held and scenario in (
                "read-before-popup", "stale", "controller-closed",
            ):
                held = True
                hold("activity-verify")
            if kind == "login_request" and message.get("payload", {}).get("device_id") == "notification-activity-desktop":
                assert response["type"] == "login_response"
                ui_session = response["payload"]["session_id"]
            return response

        app.dispatch = dispatch
        environment = os.environ.copy()
        environment.update({"QT_QPA_PLATFORM": "offscreen", "QT_SCALE_FACTOR": "1"})
        if qt_bin is not None:
            environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
            environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        log = evidence / "workflow-output.log"
        failure = None
        with local_server(app) as address, Peer(address) as owner, Peer(address) as reactor:
            owner.login("alice")
            reactor.login("bob")

            def write(peer: Peer, kind: T, payload: dict) -> dict:
                response = peer.request(kind, payload)
                assert response["type"] != "error", response.get("payload", {}).get("code")
                return response["payload"]

            group = write(owner, T.CONVERSATION_CREATE, {
                "participant_user_ids": ["u_bob"], "title": "Actual notifications",
            })
            conversation_id = group["conversation_id"]

            def create_target() -> dict:
                if scenario in ("poll", "distinct-kind"):
                    message = write(owner, T.POLL_CREATE_CONFIGURED_REQUEST, {
                        "conversation_id": conversation_id, "question": "Actual vote target",
                        "options": ["First", "Second"], "multiple_choice": False,
                        "settings": {"public_votes": True},
                    })
                else:
                    message = write(owner, T.MESSAGE_SEND, {
                        "conversation_id": conversation_id, "text": "Owned activity target",
                    })
                return {"conversation_id": conversation_id, "message_id": message["message_id"]}

            target = create_target()
            if scenario == "quiet":
                write(reactor, T.MESSAGE_REACTION, {**target, "emoji": "👍"})
                target = create_target()
            if scenario in ("no-sender", "source-none"):
                write(owner, T.REACTION_NOTIFICATION_SETTINGS_UPDATE_REQUEST, {
                    "revision": 0, **({"show_previews": False} if scenario == "no-sender" else {"messages_from": 0}),
                })
            if scenario == "no-content":
                write(owner, T.ACCOUNT_SETTINGS_UPDATE_REQUEST, {
                    "notifications_enabled": True, "message_preview_enabled": False,
                })
            if scenario == "blocked":
                write(owner, T.BLOCK_USER_REQUEST, {"target_user_id": "u_bob"})
            (capture / "notification-activity-input.json").write_text(json.dumps({
                "case": scenario, "conversation_id": conversation_id, "peer_title": "Actual notifications",
                "actor_name": app.state.users["u_bob"].public_display_name,
            }), encoding="utf-8")
            command = [str(binary.resolve()), "--ui-notification-activity-smoke", "--host", address[0],
                       "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "notification-activity-desktop", "--conversation", conversation_id,
                       "--cache-file", "", "--smoke-save-dir", str(capture)]
            with log.open("wb") as output:
                child = subprocess.Popen(command, env=environment, stdout=output, stderr=subprocess.STDOUT)

                def wait_marker(name: str) -> None:
                    deadline = time.monotonic() + 55
                    while not (capture / name).exists():
                        assert child.poll() is None, "Desktop exited before " + name
                        assert time.monotonic() < deadline, "Native marker timed out: " + name
                        time.sleep(.005)

                try:
                    wait_marker("activity-ui-ready")
                    write(reactor, T.POLL_VOTE_REQUEST if scenario == "poll" else T.MESSAGE_REACTION,
                          {**target, **({"option_indices": [0]} if scenario == "poll" else {"emoji": "👍"})})
                    if scenario in ("read-before-popup", "stale", "controller-closed"):
                        wait_marker("activity-verify-observed")
                        if scenario == "read-before-popup":
                            current = unread_activity(owner)["items"]
                            assert len(current) == 1
                            write(owner, T.NOTIFICATION_ACTIVITY_READ_REQUEST,
                                  {**target, "event_ids": [current[0]["event_id"]]})
                            wait_marker("activity-read-observed")
                        release.set()
                        (capture / "activity-verify-released").write_text("ready", encoding="utf-8")
                    if scenario in ("cooldown", "distinct-kind"):
                        wait_marker("activity-second-ready")
                        if scenario == "distinct-kind":
                            write(reactor, T.POLL_VOTE_REQUEST, {**target, "option_indices": [0]})
                        else:
                            write(reactor, T.MESSAGE_REACTION, {**target, "emoji": "👍"})
                            write(reactor, T.MESSAGE_REACTION, {**target, "emoji": "❤️"})
                            wait_marker("activity-third-ready")
                            write(reactor, T.MESSAGE_REACTION, {**target, "emoji": "❤️"})
                            write(reactor, T.MESSAGE_REACTION, {**target, "emoji": "👍"})
                    if scenario == "read-failure":
                        wait_marker("activity-read-failure-observed")
                        assert unread_activity(owner)["items"], "Failed persistence cleared server unread state"
                    assert child.wait(timeout=80) == 0, "Actual activity desktop process failed"
                except BaseException as error:
                    failure = error
                finally:
                    release.set()
                    if child.poll() is None:
                        child.terminate()
                        child.wait(timeout=15)
            final_state = activity_state(owner)
        text = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", log.read_text(encoding="utf-8", errors="replace"))
        log.write_text(text, encoding="utf-8")
        for picture in capture.glob("*.png"):
            shutil.copy2(picture, evidence / picture.name)
        if failure is not None:
            print(text[-6500:])
            raise failure
        assert (capture / "activity-ui-passed").exists()
        retained = scenario in ("source-none", "blocked", "device-disabled", "stale", "controller-closed")
        assert sum(item["unread"] for item in final_state["items"]) == int(retained), final_state
        restored = ServerApplication(**storage).chat_service.list_notification_activity("u_alice")
        assert restored == final_state, "Activity state changed on SQLite reload"
        assert failed == (scenario in ("verify-failure", "read-failure"))
        versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", text)
        assert versions and versions[1] == versions[2]
        assert expected_qt is None or versions[1] == expected_qt
        assert hashes == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in inputs}
        assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
        (evidence / "verification.json").write_text(json.dumps({
            "case": scenario, "theme": theme, "validation_type": "native/SDK/TCP/SQLite",
            "source_sha256": hashes, "binary_sha256": binary_hash, "requests": requests,
            "sqlite_reload": restored, "compiled_qt": versions[1], "runtime_qt": versions[2],
            "whole_page_pixel_parity_accepted": False,
        }, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual native activity", scenario, theme)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="activity-evidence-") as temporary:
        for scenario in CASES if args.case == "all" else (args.case,):
            verify(args.binary, args.qt_bin, (args.evidence_dir or Path(temporary)) / scenario,
                   scenario, args.theme, args.expected_qt_version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
