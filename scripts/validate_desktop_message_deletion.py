"""Actual desktop confirmations over an owned durable message-deletion service."""
from __future__ import annotations

import argparse
from collections import Counter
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

from scripts.validate_connection_resume import Peer
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType

CONVERSATION = "conv_alice_bob"
FIXTURES = [
    ("cancel-owned", "u_alice"), ("incoming-hide", "u_bob"), ("own-hide", "u_alice"),
    ("bulk-own-1", "u_alice"), ("bulk-own-2", "u_alice"), ("error-retry", "u_alice"),
    ("lost-ack", "u_alice"), ("stale-reply", "u_alice"), ("keep", "u_bob"),
]


def visible(app: ServerApplication, actor: str) -> set[str]:
    row = next(peer for peer in app.chat_service.sync_for_user(actor)
               if peer.conversation_id == CONVERSATION)
    return {message.message_id for message in row.messages if not message.deleted}


def verify(binary: Path, evidence: Path, qt_bin: Path | None,
           expected_qt_version: str | None) -> None:
    inputs = [
        ROOT / "client/src/app_desktop/main.cpp",
        ROOT / "client/src/app_desktop/tests/message_deletion_smoke.cpp",
        ROOT / "client/src/app_desktop/tests/message_deletion_smoke.h",
        ROOT / "client/src/backend/chat_backend.h",
        ROOT / "client/src/transport/control_plane_client.h",
        ROOT / "client/src/transport/control_plane_client.cpp",
        ROOT / "client/cmake/DesktopApplication.cmake",
    ]
    stale = [str(path.relative_to(ROOT)) for path in inputs
             if path.stat().st_mtime_ns > binary.stat().st_mtime_ns]
    assert not stale, "Desktop binary predates deletion inputs: " + ", ".join(stale)
    hashes = {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest()
              for path in inputs}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="desktop-message-deletion-") as temporary:
        folder = Path(temporary)
        storage = {"db_file": str(folder / "service.sqlite3"), "attachment_dir": str(folder / "blobs")}
        app = ServerApplication(**storage)
        app.state.conversations[CONVERSATION].messages = [
            {"message_id": identifier, "sender_user_id": actor, "text": identifier + " fixture body",
             "created_at_ms": 1_700_000_000_000 + index}
            for index, (identifier, actor) in enumerate(FIXTURES)
        ]
        app.state.save_runtime_state()
        local = threading.local()
        save = app.state.save_runtime_state
        failed_save, dropped = threading.Event(), threading.Event()
        attempts, saves, legacy = [], [], []

        def controlled_save():
            operation = getattr(local, "operation", "")
            if operation:
                saves.append(operation)
            if operation == "error-retry" and not failed_save.is_set():
                failed_save.set()
                raise OSError("Owned desktop deletion save failure")
            save()

        app.state.save_runtime_state = controlled_save
        delete_messages = app.chat_service.delete_messages

        def observed_delete(**options):
            selected = list(options["message_ids"])
            before = app.state.conversations[CONVERSATION].change_seq
            row = {"ids": selected, "request_id": options["request_id"],
                   "everyone": options["for_everyone"], "before": before}
            attempts.append(row)
            local.operation = selected[0]
            try:
                return delete_messages(**options)
            finally:
                local.operation = ""
                row["after"] = app.state.conversations[CONVERSATION].change_seq

        app.chat_service.delete_messages = observed_delete
        dispatch = app.dispatch

        def controlled_dispatch(message, **options):
            if message.get("type") == MessageType.MESSAGE_DELETE.value:
                legacy.append(True)
            response = dispatch(message, **options)
            if (message.get("type") == MessageType.MESSAGE_DELETE_BATCH_REQUEST.value
                    and message.get("payload", {}).get("message_ids") == ["stale-reply"]
                    and response.get("type") == "message_delete_batch_response"):
                (folder / "stale.ready").write_text("ready", encoding="utf-8")
                deadline = time.monotonic() + 15
                while not (folder / "stale.release").exists() and time.monotonic() < deadline:
                    time.sleep(.01)
                assert (folder / "stale.release").exists(), "Owned stale reply was not released"
            return response

        app.dispatch = controlled_dispatch
        env = os.environ.copy()
        env["QT_QPA_PLATFORM"] = "offscreen"
        if qt_bin:
            env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
            env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
            original = server.RequestHandlerClass

            class Stream:
                def __init__(self, stream):
                    self.stream = stream

                def write(self, frame):
                    message = json.loads(frame)
                    body = message.get("payload", {})
                    if message.get("type") == "message_delete_batch_response":
                        if body.get("deleted_message_ids") == ["lost-ack"] and not dropped.is_set():
                            dropped.set()
                            return len(frame)
                        result = self.stream.write(frame)
                        if body.get("deleted_message_ids") == ["stale-reply"]:
                            (folder / "stale.replied").write_text("written", encoding="utf-8")
                        return result
                    return self.stream.write(frame)

                def __getattr__(self, name):
                    return getattr(self.stream, name)

            class Handler(original):
                def setup(self):
                    super().setup()
                    self.wfile = Stream(self.wfile)

            server.RequestHandlerClass = Handler
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                with Peer(server.server_address) as observer, Peer(server.server_address) as bob:
                    observer.login("alice")
                    bob.login("bob")
                    try:
                        result = subprocess.run([
                            str(binary.resolve()), "--ui-message-deletion-smoke",
                            "--host", server.server_address[0], "--port", str(server.server_address[1]),
                            "--user", "alice", "--password", "alice_pw", "--device", "message-deletion-ui",
                            "--conversation", CONVERSATION, "--cache-file", "", "--smoke-save-dir", str(folder),
                        ], env=env, capture_output=True, text=True, timeout=90)
                    finally:
                        (folder / "stale.release").write_text("release", encoding="utf-8")
                    for picture in folder.glob("*.png"):
                        shutil.copy2(picture, evidence / picture.name)
                    if result.returncode:
                        print(re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", result.stdout + result.stderr))
                        print("Observed deletion selection sizes:", [len(row["ids"]) for row in attempts])
                    assert result.returncode == 0, "Actual desktop message deletion failed"
                    assert "[ok] real desktop own/shared message deletion" in result.stdout
                    versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", result.stdout)
                    assert versions and versions[1] == versions[2], "Compiled/runtime Qt mismatch"
                    if expected_qt_version:
                        assert versions[1] == expected_qt_version, "Unexpected Qt version"
                    for peer in (observer, bob):
                        assert peer.request(MessageType.CONVERSATION_SYNC, {})["type"] == "conversation_sync"
                    private = {"incoming-hide", "own-hide", "error-retry", "lost-ack", "stale-reply"}
                    shared = {"bulk-own-1", "bulk-own-2"}
                    assert {message["payload"]["message_id"] for message in observer.pending
                            if message["type"] == "message_deleted"} == private | shared
                    assert {message["payload"]["message_id"] for message in bob.pending
                            if message["type"] == "message_deleted"} == shared
            finally:
                server.shutdown()
                thread.join(5)
                assert not thread.is_alive(), "Owned desktop deletion server failed to stop"
        assert not legacy, "Project UI silently fell back to the old single-message API"
        assert len(attempts) == 8 and all("cancel-owned" not in row["ids"] for row in attempts)
        assert failed_save.is_set() and dropped.is_set()
        for identifier in ("error-retry", "lost-ack"):
            selected = [row for row in attempts if row["ids"] == [identifier]]
            assert len(selected) == 2 and selected[0]["request_id"] == selected[1]["request_id"]
        lost = [row for row in attempts if row["ids"] == ["lost-ack"]]
        assert lost[1]["before"] == lost[1]["after"]
        assert Counter(saves)["lost-ack"] == 1
        assert [row["everyone"] for row in attempts] == [False, False, True, False, False, False, False, False]
        expected_alice = {"cancel-owned", "keep"}
        expected_bob = {identifier for identifier, _ in FIXTURES} - shared
        assert visible(app, "u_alice") == expected_alice and visible(app, "u_bob") == expected_bob
        restored = ServerApplication(**storage)
        assert visible(restored, "u_alice") == expected_alice and visible(restored, "u_bob") == expected_bob
        assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
        assert hashes == {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest()
                          for path in inputs}
        (evidence / "verification.json").write_text(json.dumps({
            "validation_type": "real-product-path; actual Qt controls and owned TCP/SQLite service",
            "binary_sha256": binary_hash, "source_sha256": hashes,
            "compiled_qt": versions[1], "runtime_qt": versions[2],
            "settings_isolated": True, "preview_provider_used": False,
            "hardware_used": False, "pixel_parity_accepted": False,
            "screenshots": {path.name: hashlib.sha256(path.read_bytes()).hexdigest()
                            for path in evidence.glob("*.png")},
        }, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual desktop cancel/own/shared deletion, draft/error/retry/stale guards and SQLite reload")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    if not args.binary.is_file():
        parser.error("--binary must be a built desktop executable")
    with tempfile.TemporaryDirectory(prefix="desktop-message-deletion-evidence-") as temporary:
        verify(args.binary, args.evidence_dir or Path(temporary), args.qt_bin, args.expected_qt_version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
