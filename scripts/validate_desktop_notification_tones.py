"""Verify real native category/peer Default and No sound against an owned service."""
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
from server.server.protocol import MessageType

CASES = ("success", "save-failure", "closed", "stale", "covered")


def wait_marker(path: Path, child: subprocess.Popen) -> None:
    deadline = time.monotonic() + 40
    while not path.exists():
        assert not (path.parent / "ui-failed").exists(), "Desktop tone workflow reported failure"
        assert child.poll() is None, "Desktop exited before tone step " + path.name
        assert time.monotonic() < deadline, "Tone step timed out: " + path.name
        time.sleep(.005)


def verify(binary: Path, qt_bin: Path | None, evidence: Path, scenario: str,
           theme: str, expected_qt: str | None) -> None:
    names = (
        "client/src/app_desktop/main.cpp", "client/cmake/DesktopApplication.cmake",
        "client/src/backend/backend_models.h", "client/src/transport/control_plane_client.cpp",
        "client/src/app_desktop/tests/notification_tones_smoke.h",
        "client/src/app_desktop/tests/notification_tones_smoke.cpp",
        "server/server/app.py", "server/server/protocol.py", "server/server/services/notification_rules.py",
    )
    inputs = {name: ROOT / name for name in names}
    assert all(path.stat().st_mtime_ns <= binary.stat().st_mtime_ns for path in inputs.values()), "Rebuild tone inputs"
    hashes = {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in inputs.items()}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="desktop-notification-tones-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        preferences = capture / "Telegram-like"
        preferences.mkdir(parents=True)
        (preferences / "app_desktop_workflow_test.ini").write_bytes(
            ("[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n").encode())
        (capture / "notification-tones-input.json").write_bytes(json.dumps({"case": scenario}).encode())
        storage = {"db_file": str(folder / "service.sqlite3")}
        app = ServerApplication(**storage)
        original_dispatch = app.dispatch
        ui_session = ""
        requests = []
        failed = False
        release = threading.Event()
        replacement_metadata_release = threading.Event()
        replacement_metadata: list[dict[str, bool]] = []

        def observed_dispatch(message, **options):
            nonlocal ui_session, failed
            is_ui = message.get("session_id") == ui_session and bool(ui_session)
            is_change = is_ui and message.get("type") == "notification_rules_update_request"
            if is_change:
                requests.append(message.get("payload", {}))
            if is_change and scenario == "save-failure" and not failed:
                original_save = app.state.save_runtime_state

                def fail_changed_sound():
                    nonlocal failed
                    rules = app.state.account_settings.get("u_alice", {}).get("notification_rules", {})
                    if not rules.get("category_sounds", {}).get("private", True):
                        failed = True
                        raise OSError("Owned native tone save failure")
                    return original_save()

                with patch.object(app.state, "save_runtime_state", side_effect=fail_changed_sound):
                    response = original_dispatch(message, **options)
            else:
                response = original_dispatch(message, **options)
            if (message.get("type") == "login_request"
                    and message.get("payload", {}).get("device_id") == "notification-tones-desktop"):
                assert response["type"] == "login_response"
                ui_session = response["payload"]["session_id"]
            if (scenario == "stale" and message.get("type") == "notification_rules_get_request"
                    and message.get("actor_user_id") == "u_bob"):
                stage = {"released_after_ownership": False, "timed_out": False}
                replacement_metadata.append(stage)
                assert response["type"] == "notification_rules_response"
                assert response["payload"]["revision"] == 0
                marker = (
                    "[notification-stale-fixture] distinct_actor=1 source_bound=1 "
                    "source_revision=1 current_uncached=1"
                )
                deadline = time.monotonic() + 15
                # Keep the replacement's own metadata pending through the old-result assertions.
                while not replacement_metadata_release.is_set():
                    if log.is_file() and marker in log.read_text(encoding="utf-8", errors="replace"):
                        stage["released_after_ownership"] = True
                        break
                    if time.monotonic() >= deadline:
                        stage["timed_out"] = True
                        raise AssertionError("Replacement metadata lacked the ownership marker")
                    time.sleep(.005)
            if is_change and scenario in ("closed", "stale", "covered"):
                assert response["type"] == "notification_rules_response"
                (capture / "tone-save-started").write_bytes(b"started")
                assert release.wait(15), "Owned native tone response not released"
            return response

        app.dispatch = observed_dispatch
        environment = os.environ.copy()
        environment.update({"QT_QPA_PLATFORM": "offscreen", "QT_SCALE_FACTOR": "1"})
        if qt_bin is not None:
            environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
            environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        log = evidence / "workflow-output.log"
        with local_server(app) as address, Peer(address) as owner, Peer(address) as bob:
            owner.login("alice")
            bob.login("bob")
            command = [str(binary.resolve()), "--ui-notification-tones-smoke", "--host", address[0],
                       "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "notification-tones-desktop", "--conversation", "conv_alice_bob",
                       "--cache-file", "", "--smoke-save-dir", str(capture)]
            failure = None
            with log.open("wb") as output:
                child = subprocess.Popen(command, env=environment, stdout=output, stderr=subprocess.STDOUT)
                try:
                    if scenario == "success":
                        wait_marker(capture / "incoming-0-ready", child)

                        def send(phase: int) -> None:
                            response = bob.request(MessageType.MESSAGE_SEND, {
                                "conversation_id": "conv_alice_bob", "text": "Owned tone policy " + str(phase),
                            })
                            assert response["type"] == "message_deliver"

                        send(0)
                        wait_marker(capture / "incoming-1-ready", child)
                        current = owner.request(MessageType.NOTIFICATION_RULES_GET_REQUEST, {})["payload"]
                        changed = owner.request(MessageType.NOTIFICATION_RULES_UPDATE_REQUEST, {
                            "revision": current["revision"], "category": "private", "category_sound_enabled": True,
                        })
                        assert changed["type"] == "notification_rules_response"
                        send(1)
                    elif scenario in ("closed", "stale", "covered"):
                        wait_marker(capture / "tone-response-release", child)
                        release.set()
                    exit_code = child.wait(timeout=40)
                    assert exit_code == 0, "Actual native tone workflow failed with exit " + str(exit_code)
                    assert all(
                        item["released_after_ownership"] and not item["timed_out"]
                        for item in replacement_metadata
                    ), "Replacement metadata fixture did not settle cleanly"
                except Exception as error:
                    failure = error
                finally:
                    release.set()
                    replacement_metadata_release.set()
                    if child.poll() is None:
                        try:
                            child.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            child.terminate()
                            child.wait(timeout=15)
            output_text = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", log.read_text(encoding="utf-8", errors="replace"))
            log.write_bytes(output_text.encode())
            for picture in capture.glob("*.png"):
                shutil.copy2(picture, evidence / picture.name)
            (evidence / "workflow-result.json").write_bytes(json.dumps({
                "case": scenario, "theme": theme, "returncode": child.returncode,
                "binary_sha256": binary_hash, "source_sha256": hashes, "replacement_metadata": replacement_metadata,
                "validation_type": "real-product-path Qt/SDK/TCP; fixture-only owned account/muted output",
            }, indent=2).encode())
            if failure is not None:
                print(output_text[-6500:])
                raise failure
        assert "[ok] actual desktop category and peer notification tones" in output_text
        assert len(requests) == (12 if scenario == "success" else 2 if scenario == "save-failure" else 1)
        assert failed == (scenario == "save-failure")
        restored = ServerApplication(**storage)
        if scenario == "stale":
            assert restored.notification_rules.get("u_bob")["revision"] == 0
        rules = restored.notification_rules.get("u_alice")
        if scenario == "success":
            assert rules["revision"] == 13 and all(rules["category_sounds"].values())
            assert len(rules["exceptions"]) == 1 and rules["exceptions"][0]["inherit_sound"]
            assert [item["text"] for item in restored.state.conversations["conv_alice_bob"].messages
                    if item["text"].startswith("Owned tone policy ")] == ["Owned tone policy 0", "Owned tone policy 1"]
        else:
            assert rules["revision"] == 1 and not rules["category_sounds"]["private"] and not rules["exceptions"]
        versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", output_text)
        assert versions and versions[1] == versions[2]
        if expected_qt is not None:
            assert versions[1] == expected_qt
        assert hashes == {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in inputs.items()}
        assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
        (evidence / "verification.json").write_bytes(json.dumps({
            "case": scenario, "theme": theme,
            "validation_type": "real-product-path native Qt/SDK/TCP/SQLite; fixture-only owned users/muted output/fault",
            "compiled_qt": versions[1], "runtime_qt": versions[2], "binary_sha256": binary_hash,
            "source_sha256": hashes, "replacement_metadata": replacement_metadata, "sqlite_reload": True, "request_count": len(requests),
            "physical_speaker_accepted": False, "whole_page_pixel_parity_accepted": False,
        }, indent=2).encode())
    print("[ok] actual native notification tones", scenario, theme, "and durable policy")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="notification-tones-evidence-") as temporary:
        for scenario in CASES if args.case == "all" else (args.case,):
            verify(args.binary, args.qt_bin, (args.evidence_dir or Path(temporary)) / scenario,
                   scenario, args.theme, args.expected_qt_version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
