"""Verify native account-local volume and real incoming audio against an owned service."""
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
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType

CASES = ("success", "local-failure", "cloud-failure")


def wait_marker(path: Path, child: subprocess.Popen) -> None:
    deadline = time.monotonic() + 40
    while not path.exists():
        assert not (path.parent / "ui-failed").exists(), "Native volume workflow failed"
        assert child.poll() is None, "Desktop exited before " + path.name
        assert time.monotonic() < deadline, "Volume workflow timed out: " + path.name
        time.sleep(.005)


def verify(binary: Path, qt_bin: Path | None, evidence: Path, scenario: str,
           theme: str, expected_qt: str | None) -> None:
    names = (
        "client/src/app_desktop/main.cpp", "client/cmake/DesktopApplication.cmake",
        "client/src/app_desktop/notifications/notification_volume_settings.h",
        "client/src/app_desktop/notifications/notification_volume_settings.cpp",
        "client/src/app_desktop/notifications/notification_sound_player.h",
        "client/src/app_desktop/notifications/notification_sound_player.cpp",
        "client/src/app_desktop/tests/notification_volume_smoke.h",
        "client/src/app_desktop/tests/notification_volume_smoke.cpp",
    )
    inputs = {name: ROOT / name for name in names}
    assert all(path.stat().st_mtime_ns <= binary.stat().st_mtime_ns for path in inputs.values()), "Rebuild volume inputs"
    hashes = {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in inputs.items()}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="desktop-notification-volume-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        preferences = capture / "Telegram-like"
        preferences.mkdir(parents=True)
        (preferences / "app_desktop_workflow_test.ini").write_bytes(
            ("[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n").encode())
        (capture / "volume-case").write_bytes(scenario.encode())
        storage = {"db_file": str(folder / "service.sqlite3")}
        app = ServerApplication(**storage)
        original_dispatch = app.dispatch
        ui_session = ""
        requests = []
        failed = False

        def observed_dispatch(message, **options):
            nonlocal ui_session, failed
            is_change = (ui_session and message.get("session_id") == ui_session
                         and message.get("type") == "notification_rules_update_request")
            if is_change:
                requests.append(message["payload"])
            if is_change and scenario == "cloud-failure" and not failed:
                original_save = app.state.save_runtime_state

                def fail_changed_policy():
                    nonlocal failed
                    if app.notification_rules.get("u_alice")["exceptions"]:
                        failed = True
                        raise OSError("Owned policy persistence failure")
                    original_save()

                with patch.object(app.state, "save_runtime_state", side_effect=fail_changed_policy):
                    response = original_dispatch(message, **options)
            else:
                response = original_dispatch(message, **options)
            if (message.get("type") == "login_request"
                    and message.get("payload", {}).get("device_id") == "notification-volume-desktop"):
                assert response["type"] == "login_response"
                ui_session = response["payload"]["session_id"]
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
        with local_server(app) as address, Peer(address) as bob, Peer(address) as owner:
            bob.login("bob")
            owner.login("alice")
            command = [str(binary.resolve()), "--ui-notification-volume-smoke", "--host", address[0],
                       "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "notification-volume-desktop", "--conversation", "conv_alice_bob",
                       "--cache-file", "", "--smoke-save-dir", str(capture)]
            with log.open("wb") as output:
                child = subprocess.Popen(command, env=environment, stdout=output, stderr=subprocess.STDOUT)
                try:
                    if scenario == "success":
                        for phase in range(3):
                            wait_marker(capture / ("volume-incoming-" + str(phase) + "-ready"), child)
                            if phase == 2:
                                changed = owner.request(MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST, {
                                    "notifications_enabled": False, "message_preview_enabled": True,
                                })
                                assert changed["type"] == "account_settings_response"
                            sent = bob.request(MessageType.MESSAGE_SEND, {
                                "conversation_id": "conv_alice_bob",
                                "text": "Owned notification volume " + str(phase),
                            })
                            assert sent["type"] == "message_deliver"
                    assert child.wait(timeout=45) == 0, "Native volume process failed"
                except BaseException as error:
                    failure = error
                finally:
                    if child.poll() is None:
                        child.terminate()
                        child.wait(timeout=15)
            text = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", log.read_text(encoding="utf-8", errors="replace"))
            log.write_bytes(text.encode())
        for picture in capture.glob("*.png"):
            shutil.copy2(picture, evidence / picture.name)
        (evidence / "workflow-result.json").write_bytes(json.dumps({
            "case": scenario, "theme": theme, "returncode": child.returncode,
            "binary_sha256": binary_hash, "source_sha256": hashes,
        }, indent=2).encode())
        if failure is not None:
            print(text[-6500:])
            raise failure
        assert (capture / "volume-ui-passed").exists()
        assert len(requests) == (2 if scenario == "cloud-failure" else 1), requests
        assert failed == (scenario == "cloud-failure")
        restored = ServerApplication(**storage)
        rules = restored.notification_rules.get("u_alice")
        assert len(rules["exceptions"]) == 1 and rules["exceptions"][0]["sound_enabled"]
        assert rules["revision"] == (2 if scenario == "success" else 1)
        assert rules["account_enabled"] == (scenario != "success")
        assert rules["category_sounds"] == {name: True for name in ("private", "groups", "channels")}
        assert rules["categories"] == {name: True for name in ("private", "groups", "channels")}
        assert not any("volume" in key for key in restored.state.account_settings["u_alice"])
        local = (preferences / "app_desktop_workflow_test.ini").read_text(encoding="utf-8-sig")
        assert "volume" in local and "18" in local
        if scenario == "success":
            assert "62" in local
            assert [item["text"] for item in restored.state.conversations["conv_alice_bob"].messages
                    if item["text"].startswith("Owned notification volume ")] == [
                        "Owned notification volume " + str(phase) for phase in range(3)]
        versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", text)
        assert versions and versions[1] == versions[2]
        if expected_qt is not None:
            assert versions[1] == expected_qt
        assert hashes == {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in inputs.items()}
        assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
        (evidence / "verification.json").write_bytes(json.dumps({
            "case": scenario, "theme": theme,
            "validation_type": "real-product-path Qt/SDK/TCP/SQLite/QSettings; fixture-only muted output/owned failures",
            "compiled_qt": versions[1], "runtime_qt": versions[2], "binary_sha256": binary_hash,
            "source_sha256": hashes, "sqlite_reload": True, "request_count": len(requests),
            "physical_speaker_accepted": False, "whole_page_pixel_parity_accepted": False,
        }, indent=2).encode())
    print("[ok] actual native category/peer notification volume", scenario, theme)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="notification-volume-evidence-") as temporary:
        for scenario in CASES if args.case == "all" else (args.case,):
            verify(args.binary, args.qt_bin, (args.evidence_dir or Path(temporary)) / scenario,
                   scenario, args.theme, args.expected_qt_version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
