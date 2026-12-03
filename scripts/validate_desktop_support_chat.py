"""Exercise native support confirmation against an owned SQLite/TCP service."""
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
from scripts.validate_connection_resume import local_server
from scripts.validate_support_chat import register_operator
from server.server.app import ServerApplication

CASES = ("success", "unavailable", "save-failure", "cancel-pending", "stale-account", "covered-pending",
         "dismiss-covered")


def verify_case(binary: Path, evidence: Path, qt_bin: Path | None, expected_qt: str | None,
                theme: str, scenario: str) -> None:
    names = (
        "client/src/app_desktop/main.cpp", "client/src/app_desktop/tests/support_chat_smoke.cpp",
        "client/src/app_desktop/tests/support_chat_smoke.h", "client/cmake/DesktopApplication.cmake",
        "client/src/backend/chat_backend.h", "client/src/transport/control_plane_client.cpp",
        "client/src/transport/control_plane_client.h", "shared/include/shared/protocol/errors.h",
        "shared/include/shared/protocol/message_types.h",
    )
    inputs = {name: ROOT / name for name in names}
    assert all(path.stat().st_mtime_ns <= binary.stat().st_mtime_ns for path in inputs.values()), "Rebuild support UI inputs"
    hashes = {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in inputs.items()}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="desktop-support-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        preferences = capture / "Telegram-like"
        preferences.mkdir(parents=True)
        (preferences / "app_desktop_workflow_test.ini").write_bytes(
            ("[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n").encode())
        storage = {"db_file": str(folder / "service.sqlite3")}
        app = ServerApplication(**storage)
        operator = register_operator(app)
        app.support_user_id = "" if scenario == "unavailable" else operator["user_id"]
        (capture / "support-test-input.json").write_bytes(json.dumps({
            "case": scenario, "operator_id": operator["user_id"],
        }).encode())
        requests = []
        original_dispatch = app.dispatch

        def observed_dispatch(message, **options):
            if message.get("type") != "support_chat_request":
                return original_dispatch(message, **options)
            requests.append(message.get("actor_user_id"))
            if scenario == "save-failure" and len(requests) == 1:
                save = app.state.save_runtime_state

                def fail_new_chat_save():
                    if any(set(item.participant_user_ids) == {"u_alice", operator["user_id"]}
                           for item in app.state.conversations.values()):
                        raise OSError("owned support save failure")
                    return save()

                with patch.object(app.state, "save_runtime_state", side_effect=fail_new_chat_save):
                    return original_dispatch(message, **options)
            response = original_dispatch(message, **options)
            if scenario in ("cancel-pending", "stale-account", "covered-pending", "dismiss-covered"):
                (capture / "support-request-started").write_bytes(b"held")
                deadline = time.monotonic() + 6
                while not (capture / "support-response-release").exists():
                    assert time.monotonic() < deadline, "Owned support response release missing"
                    time.sleep(.005)
            return response

        app.dispatch = observed_dispatch
        environment = os.environ.copy()
        environment["QT_QPA_PLATFORM"] = "offscreen"
        environment["QT_SCALE_FACTOR"] = "1"
        if qt_bin is not None:
            environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
            environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        with local_server(app) as address:
            command = [str(binary.resolve()), "--ui-support-chat-smoke", "--host", address[0],
                       "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "support-desktop-" + scenario, "--conversation", "conv_alice_bob",
                       "--cache-file", "", "--smoke-save-dir", str(capture)]
            try:
                child = subprocess.run(command, env=environment, text=True, encoding="utf-8", errors="replace",
                                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
                output = child.stdout
            except subprocess.TimeoutExpired as failure:
                output = failure.stdout or b""
                if isinstance(output, bytes):
                    output = output.decode("utf-8", errors="replace")
                for picture in capture.glob("*.png"):
                    shutil.copy2(picture, evidence / picture.name)
                (evidence / "timeout-output.log").write_bytes(
                    re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", output).encode())
                raise AssertionError("Actual desktop support workflow timed out") from None
        for picture in capture.glob("*.png"):
            shutil.copy2(picture, evidence / picture.name)
        output = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", output)
        (evidence / "workflow-output.log").write_bytes(output.encode())
        if child.returncode:
            print(output)
        assert child.returncode == 0, "Actual desktop support workflow failed"
        assert "[ok] actual desktop support " + scenario in output
        assert requests == ["u_alice"] * (2 if scenario == "save-failure" else 1)
        restored = ServerApplication(**storage)
        conversations = [item for item in restored.state.conversations.values()
                         if set(item.participant_user_ids) == {"u_alice", operator["user_id"]}]
        if scenario == "unavailable":
            assert not conversations
        else:
            assert len(conversations) == 1
            messages = conversations[0].messages
            if scenario in ("success", "save-failure"):
                assert [item["text"] for item in messages] == ["Owned desktop support question"]
            else:
                assert not messages, "Cancelled support UI sent a question"
        versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", output)
        assert versions and versions[1] == versions[2]
        if expected_qt is not None:
            assert versions[1] == expected_qt
        assert hashes == {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in inputs.items()}
        assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
        (evidence / "verification.json").write_bytes(json.dumps({
            "validation_type": "real-product-path Qt/SDK/TCP/SQLite; fixture-only faults/held response/operator setup",
            "case": scenario, "theme": theme, "binary_sha256": binary_hash, "source_sha256": hashes,
            "compiled_qt": versions[1], "runtime_qt": versions[2], "request_count": len(requests),
            "sqlite_reloaded": True, "whole_page_pixel_parity_accepted": False,
        }, indent=2).encode())
    print("[ok] actual native support", scenario, theme, "and durable service state")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path)
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    args = parser.parse_args()
    if not args.binary.is_file():
        parser.error("--binary must name the built desktop application")
    with tempfile.TemporaryDirectory(prefix="support-ui-evidence-") as temporary:
        for scenario in CASES if args.case == "all" else (args.case,):
            verify_case(args.binary, (args.evidence_dir or Path(temporary)) / scenario,
                        args.qt_bin, args.expected_qt_version, args.theme, scenario)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
