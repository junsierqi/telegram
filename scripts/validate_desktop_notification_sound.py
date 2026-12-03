"""Verify actual muted desktop notification audio against an owned TCP/SQLite service."""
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

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def wait_marker(path: Path, child: subprocess.Popen) -> None:
    deadline = time.monotonic() + 30
    while not path.exists():
        assert child.poll() is None, "Desktop exited before notification step " + path.name
        assert time.monotonic() < deadline, "Notification step timed out: " + path.name
        time.sleep(.005)


def verify(binary: Path, qt_bin: Path | None, evidence: Path, theme: str,
           expected_qt: str | None = None) -> None:
    names = (
        "client/src/app_desktop/main.cpp", "client/cmake/DesktopApplication.cmake",
        "client/src/app_desktop/notifications/notification_sound_player.h",
        "client/src/app_desktop/notifications/notification_sound_player.cpp",
        "client/src/app_desktop/tests/notification_sound_smoke.h",
        "client/src/app_desktop/tests/notification_sound_smoke.cpp",
        "client/src/app_desktop/assets/application/notifications/msg_incoming.mp3",
    )
    inputs = {name: ROOT / name for name in names}
    assert all(path.stat().st_mtime_ns <= binary.stat().st_mtime_ns for path in inputs.values()), "Rebuild sound inputs"
    hashes = {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in inputs.items()}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="desktop-notification-sound-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        preferences = capture / "Telegram-like"
        preferences.mkdir(parents=True)
        (preferences / "app_desktop_workflow_test.ini").write_bytes(
            ("[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n").encode())
        storage = {"db_file": str(folder / "service.sqlite3")}
        app = ServerApplication(**storage)
        environment = os.environ.copy()
        environment.update({
            "QT_QPA_PLATFORM": "offscreen", "QT_SCALE_FACTOR": "1",
        })
        if qt_bin is not None:
            environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
            environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        with local_server(app) as address, Peer(address) as bob, Peer(address) as alice:
            bob.login("bob")
            alice.login("alice")
            command = [str(binary.resolve()), "--ui-notification-sound-smoke", "--host", address[0],
                       "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "notification-sound-desktop", "--conversation", "conv_alice_bob",
                       "--cache-file", "", "--smoke-save-dir", str(capture)]
            log = evidence / "workflow-output.log"
            with log.open("wb") as output:
                child = subprocess.Popen(command, env=environment, stdout=output, stderr=subprocess.STDOUT)
                try:
                    for phase in range(6):
                        prefix = capture / ("incoming-" + str(phase))
                        wait_marker(Path(str(prefix) + "-ready"), child)
                        current = alice.request(MessageType.NOTIFICATION_RULES_GET_REQUEST, {})["payload"]
                        if phase in (3, 4, 5):
                            change = {"revision": current["revision"], "category": "private", "enabled": phase != 3}
                            if phase == 4:
                                change["exceptions"] = [{"conversation_id": "conv_alice_bob", "muted_until_ms": 0,
                                                          "sound_enabled": False, "preview_enabled": True}]
                            if phase == 5:
                                change["exceptions"] = [{"conversation_id": "conv_alice_bob", "remove": True}]
                            result = alice.request(MessageType.NOTIFICATION_RULES_UPDATE_REQUEST, change)
                            assert result["type"] == "notification_rules_response", result["type"]
                        response = bob.request(MessageType.MESSAGE_SEND, {
                            "conversation_id": "conv_alice_bob", "text": "Owned notification sound " + str(phase),
                            "silent": phase == 1,
                        })
                        assert response["type"] == "message_deliver", response["type"]
                        Path(str(prefix) + "-sent").write_bytes(b"sent")
                        wait_marker(Path(str(prefix) + "-checked"), child)
                    assert child.wait(timeout=20) == 0, "Desktop notification audio failed"
                finally:
                    if child.poll() is None:
                        # Only this test's own Popen child is terminated on failure.
                        child.terminate()
                        child.wait(timeout=15)
                    for picture in capture.glob("*.png"):
                        shutil.copy2(picture, evidence / picture.name)
            text = log.read_text(encoding="utf-8", errors="replace")
            log.write_bytes(re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", text).encode())
        for picture in capture.glob("*.png"):
            shutil.copy2(picture, evidence / picture.name)
        assert "[ok] actual desktop notification master volume and incoming policies" in text
        versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", text)
        assert versions and versions[1] == versions[2]
        if expected_qt is not None:
            assert versions[1] == expected_qt
        restored = ServerApplication(**storage)
        assert [item["text"] for item in restored.state.conversations["conv_alice_bob"].messages
                if item["text"].startswith("Owned notification sound ")] == [
                    "Owned notification sound " + str(phase) for phase in range(6)]
        assert "notifications/volume" not in restored.state.account_settings.get("u_alice", {})
        assert hashes == {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in inputs.items()}
        assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
        (evidence / "verification.json").write_bytes(json.dumps({
            "validation_type": "real-product-path Qt/SDK/TCP/SQLite and local volume; fixture-only muted output",
            "theme": theme, "binary_sha256": binary_hash, "source_sha256": hashes,
            "compiled_qt": versions[1], "runtime_qt": versions[2], "sqlite_reload": True,
            "physical_speaker_accepted": False, "whole_page_pixel_parity_accepted": False,
        }, indent=2).encode())
    print("[ok] actual native notification volume, six incoming policies and SQLite reload", theme)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="notification-sound-evidence-") as temporary:
        verify(args.binary, args.qt_bin, args.evidence_dir or Path(temporary),
               args.theme, args.expected_qt_version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
