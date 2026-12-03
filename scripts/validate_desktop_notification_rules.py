"""Exercise authoritative desktop notification policy with held real TCP responses."""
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

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType

CASES = ("initial-enabled", "initial-failure-disabled", "late-account-push")


def wait_marker(path: Path, child: subprocess.Popen) -> None:
    deadline = time.monotonic() + 25
    while not path.exists():
        assert not (path.parent / "ui-failed").exists(), "Desktop reported a notification freshness failure"
        assert child.poll() is None, "Desktop exited before freshness step " + path.name
        assert time.monotonic() < deadline, "Freshness step timed out: " + path.name
        time.sleep(.005)


def verify(binary: Path, qt_bin: Path | None, evidence: Path, scenario: str,
           expected_qt: str | None) -> None:
    names = (
        "client/src/app_desktop/main.cpp", "client/cmake/DesktopApplication.cmake",
        "client/src/app_desktop/tests/notification_rules_smoke.h",
        "client/src/app_desktop/tests/notification_rules_smoke.cpp",
        "client/src/app_desktop/notifications/notification_sound_player.cpp",
    )
    inputs = {name: ROOT / name for name in names}
    assert all(path.stat().st_mtime_ns <= binary.stat().st_mtime_ns for path in inputs.values()), "Rebuild freshness inputs"
    hashes = {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in inputs.items()}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="desktop-notification-rules-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        capture.mkdir()
        (capture / "notification-rules-input.json").write_bytes(json.dumps({"case": scenario}).encode())
        storage = {"db_file": str(folder / "service.sqlite3")}
        app = ServerApplication(**storage)
        release_first = threading.Event()
        release_all = threading.Event()
        first_captured = threading.Event()
        second_captured = threading.Event()
        held_responses = []
        original_dispatch = app.dispatch

        def observed_dispatch(message, **options):
            response = original_dispatch(message, **options)
            if (message.get("type") != "notification_rules_get_request"
                    or message.get("actor_user_id") != "u_alice"):
                return response
            held_responses.append({
                "revision": response.get("payload", {}).get("revision"),
                "account_enabled": response.get("payload", {}).get("account_enabled"),
            })
            ordinal = len(held_responses)
            if ordinal == 1:
                first_captured.set()
                assert release_first.wait(15), "Owned initial response release missing"
                if scenario == "initial-failure-disabled":
                    response = {**response, "type": "error", "payload": {
                        "code": "unknown", "message": "Owned initial policy failure",
                    }}
            elif scenario != "initial-failure-disabled":
                second_captured.set()
                assert release_all.wait(15), "Owned late response release missing"
            return response

        app.dispatch = observed_dispatch
        environment = os.environ.copy()
        environment.update({"QT_QPA_PLATFORM": "offscreen", "QT_SCALE_FACTOR": "1"})
        if qt_bin is not None:
            environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
            environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        log = evidence / "workflow-output.log"
        with local_server(app) as address, Peer(address) as bob, Peer(address) as owner:
            bob.login("bob")
            owner.login("alice")
            if scenario == "initial-failure-disabled":
                changed = owner.request(MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST, {
                    "notifications_enabled": False, "message_preview_enabled": False,
                })
                assert changed["type"] == "account_settings_response"
            command = [str(binary.resolve()), "--ui-notification-rules-smoke", "--host", address[0],
                       "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "notification-rules-desktop", "--conversation", "conv_alice_bob",
                       "--cache-file", "", "--smoke-save-dir", str(capture)]
            failure = None
            with log.open("wb") as output:
                child = subprocess.Popen(command, env=environment, stdout=output, stderr=subprocess.STDOUT)
                try:
                    wait_marker(capture / "ui-ready", child)
                    assert first_captured.wait(1), "Actual initial request was not captured"

                    def account_enabled(enabled: bool) -> None:
                        changed = owner.request(MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST, {
                            "notifications_enabled": enabled, "message_preview_enabled": enabled,
                        })
                        assert changed["type"] == "account_settings_response"

                    def send(phase: int) -> None:
                        response = bob.request(MessageType.MESSAGE_SEND, {
                            "conversation_id": "conv_alice_bob", "text": "Owned notification freshness " + str(phase),
                        })
                        assert response["type"] == "message_deliver"
                        (capture / ("incoming-" + str(phase) + "-sent")).write_bytes(b"sent")

                    if scenario == "late-account-push":
                        account_enabled(False)
                    send(0)
                    wait_marker(capture / "initial-policy-checked", child)
                    release_first.set()
                    if scenario == "late-account-push":
                        wait_marker(capture / "second-ready", child)
                        send(1)
                        wait_marker(capture / "third-ready", child)
                        assert second_captured.wait(1), "Actual older disabled response was not captured"
                        account_enabled(True)
                        send(2)
                        wait_marker(capture / "release-all-ready", child)
                        release_all.set()
                        (capture / "server-released").write_bytes(b"released")
                        wait_marker(capture / "fourth-ready", child)
                        send(3)
                    else:
                        wait_marker(capture / "release-all-ready", child)
                        release_all.set()
                        (capture / "server-released").write_bytes(b"released")
                    wait_marker(capture / "ui-finished", child)
                    assert child.wait(timeout=15) == 0, "Actual notification freshness failed"
                except Exception as error:
                    failure = error
                finally:
                    release_first.set()
                    release_all.set()
                    if child.poll() is None:
                        try:
                            child.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            child.terminate()
                            child.wait(timeout=15)
            text = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", log.read_text(encoding="utf-8", errors="replace"))
            log.write_bytes(text.encode())
            (evidence / "held-responses.json").write_bytes(json.dumps(held_responses, indent=2).encode())
            for picture in capture.glob("*.png"):
                shutil.copy2(picture, evidence / picture.name)
            if failure is not None:
                print(text[-6000:])
                raise failure
        assert "[ok] actual desktop authoritative notification freshness" in text
        versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", text)
        assert versions and versions[1] == versions[2]
        if expected_qt is not None:
            assert versions[1] == expected_qt
        restored = ServerApplication(**storage)
        messages = [item["text"] for item in restored.state.conversations["conv_alice_bob"].messages
                    if item["text"].startswith("Owned notification freshness ")]
        assert messages == ["Owned notification freshness " + str(phase)
                            for phase in range(4 if scenario == "late-account-push" else 1)]
        assert hashes == {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in inputs.items()}
        assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
        (evidence / "verification.json").write_bytes(json.dumps({
            "case": scenario, "validation_type": "real-product-path native Qt/SDK/TCP/SQLite; fixture-only held response",
            "compiled_qt": versions[1], "runtime_qt": versions[2], "binary_sha256": binary_hash,
            "source_sha256": hashes, "sqlite_reload": True, "physical_speaker_accepted": False,
        }, indent=2).encode())
    print("[ok] actual native authoritative notification policy", scenario)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="notification-rules-evidence-") as temporary:
        for scenario in CASES if args.case == "all" else (args.case,):
            verify(args.binary, args.qt_bin, (args.evidence_dir or Path(temporary)) / scenario,
                   scenario, args.expected_qt_version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
