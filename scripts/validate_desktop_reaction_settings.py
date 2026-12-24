"""Exercise actual native reaction preferences through the shared SDK and owned SQLite service."""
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
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError

CASES = ("success", "save-failure", "get-failure", "closed", "covered", "stale", "late")
GET = "reaction_notification_settings_get_request"
UPDATE = "reaction_notification_settings_update_request"


def check_account_switch(witness: dict, logins: list[str]) -> None:
    flags = {"provider_changed", "session_changed", "generation_changed", "source_retained",
             "source_store_preserved", "independent_store", "canonical_target", "source_request_pending"}
    assert set(witness) == flags | {"source_actor", "target_actor"}
    assert witness["source_actor"] == "u_alice" and witness["target_actor"] == "u_bob"
    assert all(witness[field] is True for field in flags)
    assert logins == ["u_bob"], "Actual distinct reaction account login missing"


def verify(binary: Path, qt_bin: Path | None, evidence: Path, scenario: str,
           theme: str, expected_qt: str | None) -> None:
    inputs = [
        "client/src/app_desktop/main.cpp", "client/cmake/DesktopApplication.cmake",
        "client/src/app_desktop/notifications/reaction_settings_controller.cpp",
        "client/src/app_desktop/notifications/reaction_settings_controller.h",
        "client/src/app_desktop/tests/reaction_settings_smoke.cpp",
        "client/src/app_desktop/tests/reaction_settings_smoke.h",
        "client/src/transport/control_plane_client.cpp", "client/src/backend/backend_models.h",
    ]
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns for name in inputs), "Rebuild reaction inputs"
    hashes = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in inputs}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="desktop-reaction-settings-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        preferences = capture / "Telegram-like"
        preferences.mkdir(parents=True)
        settings_file = preferences / "app_desktop_workflow_test.ini"
        settings_file.write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") +
            "\n[preview]\nnotifications/reactions/messages=0\nnotifications/reactions/polls=0\n"
            "notifications/reactions/showSender=false\n", encoding="utf-8")
        (capture / "reaction-case").write_text(scenario, encoding="utf-8")
        storage = {"db_file": str(folder / "service.sqlite3")}
        app = ServerApplication(**storage)
        original_dispatch = app.dispatch
        ui_session = ""
        failed = False
        held = False
        requests = []
        switched_logins = []
        release = threading.Event()

        def wait_release(marker: str) -> None:
            (capture / (marker + "-held")).write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 35
            while not release.is_set() and not (capture / (marker + "-release")).exists():
                if time.monotonic() > deadline:
                    raise TimeoutError("Owned native reaction gate " + marker)
                release.wait(.005)

        def observed_dispatch(message, **options):
            nonlocal ui_session, failed, held
            owned = ui_session and message.get("session_id") == ui_session
            kind = message.get("type")
            if owned and kind == UPDATE:
                requests.append(message["payload"])
                if scenario in ("closed", "covered", "stale") and not held:
                    held = True
                    wait_release("reaction-save")
                if scenario == "save-failure" and not failed:
                    original_save = app.state.save_runtime_state

                    def fail_changed_state():
                        nonlocal failed
                        if app.reaction_notification_settings.get("u_alice")["revision"]:
                            failed = True
                            raise OSError("Owned reaction persistence failure")
                        original_save()

                    with patch.object(app.state, "save_runtime_state", side_effect=fail_changed_state):
                        return original_dispatch(message, **options)
            if owned and kind == GET and scenario == "get-failure" and not failed:
                failed = True
                with patch.object(app.reaction_notification_settings, "get",
                                  side_effect=ServiceError(ErrorCode.UNKNOWN, "Owned initial reaction load failure")):
                    return original_dispatch(message, **options)
            response = original_dispatch(message, **options)
            if owned and kind == GET and scenario == "late" and not held:
                held = True
                wait_release("reaction-get")
            if kind == "login_request" and message.get("payload", {}).get("device_id") == "reaction-settings-desktop":
                assert response["type"] == "login_response"
                ui_session = response["payload"]["session_id"]
            if kind == "login_request" and message.get("payload", {}).get("device_id") == "reaction-stale-bob":
                assert response["type"] == "login_response"
                switched_logins.append(response["payload"]["user_id"])
            return response

        app.dispatch = observed_dispatch
        environment = os.environ.copy()
        environment.update({"QT_QPA_PLATFORM": "offscreen", "QT_SCALE_FACTOR": "1"})
        if qt_bin is not None:
            environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
            environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        log = evidence / "workflow-output.log"
        failure = None
        account_api = {}
        with local_server(app) as address, Peer(address) as owner:
            owner.login("alice")
            command = [str(binary.resolve()), "--ui-reaction-settings-smoke", "--host", address[0],
                       "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "reaction-settings-desktop", "--conversation", "conv_alice_bob",
                       "--cache-file", "", "--smoke-save-dir", str(capture)]
            with log.open("wb") as output:
                child = subprocess.Popen(command, env=environment, stdout=output, stderr=subprocess.STDOUT)
                try:
                    if scenario in ("success", "save-failure", "get-failure", "late"):
                        deadline = time.monotonic() + 65
                        while not (capture / "reaction-remote-ready").exists():
                            assert child.poll() is None, "Desktop exited before remote preference update"
                            assert time.monotonic() < deadline, "Native reaction marker timed out"
                            time.sleep(.005)
                        payload = ({"revision": 0, "messages_from": 1} if scenario == "late" else
                                   {"revision": 2, "poll_votes_from": 0})
                        response = owner.request(MessageType.REACTION_NOTIFICATION_SETTINGS_UPDATE_REQUEST, payload)
                        assert response["type"] == "reaction_notification_settings_response", response
                    assert child.wait(timeout=75) == 0, "Actual reaction desktop process failed"
                except BaseException as error:
                    failure = error
                finally:
                    release.set()
                    if child.poll() is None:
                        child.terminate()
                        child.wait(timeout=15)
            text = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", log.read_text(encoding="utf-8", errors="replace"))
            log.write_text(text, encoding="utf-8")
            if failure is None and scenario == "stale":
                source = owner.request(MessageType.REACTION_NOTIFICATION_SETTINGS_GET_REQUEST, {})
                assert source["type"] == "reaction_notification_settings_response"
                with Peer(address) as target_owner:
                    target_owner.login("bob")
                    result = target_owner.request(MessageType.REACTION_NOTIFICATION_SETTINGS_GET_REQUEST, {})
                    assert result["type"] == "reaction_notification_settings_response"
                account_api = {"source": source["payload"], "target": result["payload"]}
        for picture in capture.glob("*.png"):
            shutil.copy2(picture, evidence / picture.name)
        account_path = capture / "reaction-account-switch.json"
        if account_path.exists():
            shutil.copy2(account_path, evidence / account_path.name)
        if failure is not None:
            print(text[-6500:])
            raise failure
        assert (capture / "reaction-ui-passed").exists()
        restored_app = ServerApplication(**storage)
        restored = restored_app.reaction_notification_settings.get("u_alice")
        simple = scenario in ("closed", "covered", "stale", "late")
        assert restored == {"revision": 1 if simple else 5, "messages_from": 1 if simple else 2,
                            "poll_votes_from": 2, "show_previews": simple}, restored
        assert failed == (scenario in ("get-failure", "save-failure"))
        assert len(requests) == (0 if scenario == "late" else 1 if simple else 5 if scenario == "save-failure" else 4)
        account_switch = None
        if scenario == "stale":
            account_switch = json.loads((evidence / "reaction-account-switch.json").read_text(encoding="utf-8"))
            check_account_switch(account_switch, switched_logins)
            target_preferences = restored_app.reaction_notification_settings.get("u_bob")
            assert target_preferences == {"revision": 0, "messages_from": 2, "poll_votes_from": 2, "show_previews": True}
            assert account_api == {"source": restored, "target": target_preferences}
        else:
            assert not switched_logins
        local = settings_file.read_text(encoding="utf-8-sig")
        for suffix, value in (("messages", "0"), ("polls", "0"), ("showSender", "false")):
            assert "reactions\\" + suffix + "=" + value in local or "reactions/" + suffix + "=" + value in local, local
        versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", text)
        assert versions and versions[1] == versions[2]
        if expected_qt is not None:
            assert versions[1] == expected_qt
        assert hashes == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in inputs}
        assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
        (evidence / "verification.json").write_text(json.dumps({
            "case": scenario, "theme": theme, "validation_type": "actual-native/SDK/TCP/SQLite",
            "source_sha256": hashes, "binary_sha256": binary_hash, "request_count": len(requests),
            "sqlite_reload": restored, "compiled_qt": versions[1], "runtime_qt": versions[2],
            "account_switch": account_switch, "account_api": account_api,
            "actual_activity_delivery_accepted": False, "whole_page_pixel_parity_accepted": False,
        }, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual native reaction settings", scenario, theme)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="reaction-settings-evidence-") as temporary:
        for scenario in CASES if args.case == "all" else (args.case,):
            verify(args.binary, args.qt_bin, (args.evidence_dir or Path(temporary)) / scenario,
                   scenario, args.theme, args.expected_qt_version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
