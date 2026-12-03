"""Verify current-session-only termination through real TCP and durable storage."""
from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T


def verify(**storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as active, Peer(address) as candidate, \
            Peer(address) as mirror, Peer(address) as other, Peer(address) as anonymous:
        active.login("alice")
        candidate.login("alice")
        mirror.login("alice")
        other.login("bob")
        ended = candidate.credential
        retained = {active.credential, mirror.credential, other.credential}
        device = app.state.sessions[ended].device_id
        assert app.state.sessions[active.credential].device_id == device
        response = anonymous.request(T.SESSION_END_REQUEST, {})
        assert response["type"] == "error"
        for payload in ({"session_id": active.credential}, {"user_id": "u_bob"}, [], "invalid"):
            response = candidate.request(T.SESSION_END_REQUEST, payload)
            assert response["type"] == "error"
            assert response["payload"]["code"] == "invalid_input_payload"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned end-session write failure")):
            response = candidate.request(T.SESSION_END_REQUEST, {})
        assert response["type"] == "error" and response["payload"]["code"] == "unknown"
        assert ended in app.state.sessions
        assert ended in app.connection_registry.active_sessions()
        assert candidate.request(T.PROFILE_GET_REQUEST, {})["type"] != "error"
        assert ended in ServerApplication(**storage).state.sessions
        response = candidate.request(T.SESSION_END_REQUEST, {})
        assert response["type"] == "session_end_response" and response["payload"] == {"ok": True}
        assert ended not in app.state.sessions
        assert ended not in app.connection_registry.active_sessions()
        assert retained <= app.state.sessions.keys()
        assert app.state.devices[device].active
        response = candidate.request(T.PROFILE_GET_REQUEST, {})
        assert response["type"] == "error" and response["payload"]["code"] == "invalid_session"
        for peer in (active, mirror, other):
            assert peer.request(T.PROFILE_GET_REQUEST, {})["type"] != "error"
        sent = other.request(T.MESSAGE_SEND, {
            "conversation_id": "conv_alice_bob", "text": "Still live after candidate termination",
        })
        assert sent["type"] != "error", sent.get("payload", {}).get("code")
        active.expect_delivery(sent["payload"]["message_id"])
        mirror.expect_delivery(sent["payload"]["message_id"])
    restored = ServerApplication(**storage)
    assert ended not in restored.state.sessions and retained <= restored.state.sessions.keys()
    assert restored.state.devices[device].active
    print("[ok] real TCP self-session end, strict target, failed-write rollback, same-device/other-account isolation, live push and reload")


def verify_sdk(binary: Path, **storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address:
        result = subprocess.run([str(binary.resolve()), address[0], str(address[1])],
                                capture_output=True, text=True, timeout=55)
        assert result.returncode == 0, result.stdout + result.stderr
        assert "actual Qt-free current-session termination/isolation ok" in result.stdout
    print("[ok] actual Qt-free session termination SDK against owned TCP service")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--sdk-only", action="store_true")
    args = parser.parse_args()
    if args.sdk_only and args.binary is None:
        parser.error("--sdk-only requires --binary")
    with tempfile.TemporaryDirectory(prefix="session-end-") as temporary:
        for key, suffix in (("state_file", "json"), ("db_file", "sqlite3")):
            if not args.sdk_only:
                verify(**{key: str(Path(temporary) / ("service." + suffix))})
            if args.binary is not None:
                verify_sdk(args.binary, **{key: str(Path(temporary) / ("sdk." + suffix))})
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
