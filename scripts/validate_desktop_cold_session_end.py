"""Revoke a real desktop device before any settings/modal page was opened."""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.state import ConversationRecord


DEVICE = "cold-session-end-fixture"


def verify_desktop(binary: Path, evidence: Path, qt_bin: Path | None, *,
                   account_deleted: bool = False, **storage) -> None:
    evidence.mkdir(parents=True, exist_ok=True)
    marker = evidence / "session-end-ready"
    marker.unlink(missing_ok=True)
    app = ServerApplication(**storage)
    app.state.conversations["conv_alice_bob"] = ConversationRecord(
        "conv_alice_bob", ["u_alice", "u_bob"], [{
            "message_id": f"cold_session_{index:04d}", "sender_user_id": "u_alice",
            "text": f"Owned session history {index}", "created_at_ms": 1_700_000_000_000 + index,
        } for index in range(120)], peer_kind="user",
    )
    app.state.save_runtime_state()
    dispatch = app.dispatch
    history_started = threading.Event()
    release_history = threading.Event()
    prepared_pages = []

    def held_history(message, **options):
        response = dispatch(message, **options)
        if (message.get("type") == "conversation_sync"
                and message.get("payload", {}).get("conversation_ids") == ["conv_alice_bob"]
                and message.get("payload", {}).get("history_limits", {}).get("conv_alice_bob") == 25):
            assert response["type"] == "conversation_sync"
            prepared_pages.append(len(response["payload"]["conversations"]))
            history_started.set()
            assert release_history.wait(10), "The owned revoked-history response was not released"
        return response

    app.dispatch = held_history
    env = os.environ.copy()
    env.setdefault("QT_QPA_PLATFORM", "offscreen")
    if qt_bin:
        env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
        env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
        env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    with local_server(app) as address, Peer(address) as control:
        control.login("alice")
        process = subprocess.Popen([
            str(binary.resolve()), "--ui-session-end-smoke", "--host", address[0],
            "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
            "--device", DEVICE, "--conversation", "conv_alice_bob", "--cache-file", "",
            "--smoke-save-dir", str(evidence.resolve()),
        ], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline and process.poll() is None:
                if marker.is_file() and history_started.is_set():
                    break
                time.sleep(.005)
            assert marker.is_file() and history_started.is_set(), "The actual cold window did not become ready"
            assert sum(session.device_id == DEVICE for session in app.state.sessions_for_user("u_alice")) == 1
            response = (control.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
                        if account_deleted else control.request(
                            MessageType.DEVICE_REVOKE_REQUEST, {"device_id": DEVICE},
                        ))
            assert response["type"] == ("account_delete_response" if account_deleted else "device_list_response")
            assert not any(session.device_id == DEVICE for session in app.state.sessions_for_user("u_alice"))
            release_history.set()
            output, _ = process.communicate(timeout=25)
            if process.returncode:
                print("[cold-session-end] exit", hex(process.returncode & 0xffffffff))
                print(re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", output))
            assert process.returncode == 0, "The actual cold-window session-end workflow failed"
            assert prepared_pages == [1]
            control_reply = control.request(MessageType.CONVERSATION_SYNC, {})
            if account_deleted:
                assert control_reply["type"] == "error" and control_reply["payload"]["code"] == "invalid_session"
            else:
                assert control_reply["type"] == "conversation_sync"
        finally:
            release_history.set()
            if process.poll() is None:
                process.terminate()
                process.communicate(timeout=10)
    restored = ServerApplication(**storage)
    if account_deleted:
        assert "u_alice" not in restored.state.users and DEVICE not in restored.state.devices
    else:
        assert not restored.state.devices[DEVICE].active and "u_alice" in restored.state.users
    assert "u_bob" in restored.state.users
    print("[ok] real cold-window", "account removal" if account_deleted else "device revocation",
          "cleared account/history, showed login and rejected a prepared late page")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="desktop-cold-session-end-") as directory:
        evidence = args.evidence_dir or Path(directory) / "evidence"
        for account_deleted in (False, True):
            name = "account" if account_deleted else "device"
            verify_desktop(args.binary, evidence / name, args.qt_bin, account_deleted=account_deleted,
                           db_file=str(Path(directory) / f"{name}.sqlite3"))
