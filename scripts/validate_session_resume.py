"""Verify authoritative own-session metadata and existing-token recovery."""
from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T


def verify(**storage: str) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address:
        with Peer(address) as original:
            original.login("alice")
            credential, actor = original.credential, original.actor
            response = original.request(T.SESSION_INFO_REQUEST, {})
            assert response["type"] == "session_info_response"
            info = response["payload"]
            assert info["session_id"] == credential and info["user_id"] == actor
            assert info["device_id"] == "connection-fixture-alice" and info["identifier"] == "alice"
            assert set(info) == {"session_id", "user_id", "device_id", "display_name", "identifier"}
            before = set(app.state.sessions)
            for payload in ([], None, False, 0, "", {"user_id": "u_bob"}, {"device_id": "foreign"},
                            {"session_id": "foreign"}):
                rejected = original.request(T.SESSION_INFO_REQUEST, payload)
                assert rejected["type"] == "error"
            assert set(app.state.sessions) == before
            wrong_actor = original.request(T.SESSION_INFO_REQUEST, {}, actor="u_bob")
            assert wrong_actor["type"] == "error"
            assert original.request(T.PROFILE_GET_REQUEST, {})["type"] != "error"
        with Peer(address) as resumed, Peer(address) as other, Peer(address) as anonymous:
            resumed.credential, resumed.actor = credential, actor
            other.login("bob")
            before = set(app.state.sessions)
            denied = anonymous.request(T.SESSION_INFO_REQUEST, {})
            assert denied["type"] == "error"
            app.state.users[actor].email = "recovery-alice@example.test"
            app.state.save_runtime_state()
            response = resumed.request(T.SESSION_INFO_REQUEST, {})
            assert response["type"] == "session_info_response"
            assert response["payload"]["identifier"] == "recovery-alice@example.test"
            assert response["payload"]["device_id"] == "connection-fixture-alice"
            assert set(app.state.sessions) == before, "Recovery issued another credential"
            sent = other.request(T.MESSAGE_SEND, {
                "conversation_id": "conv_alice_bob", "text": "Live delivery after existing-token recovery",
            })
            assert sent["type"] == "message_deliver"
            resumed.expect_delivery(sent["payload"]["message_id"])
            ended = resumed.request(T.SESSION_END_REQUEST, {})
            assert ended["type"] == "session_end_response"
            rejected = resumed.request(T.SESSION_INFO_REQUEST, {})
            assert rejected["type"] == "error" and rejected["payload"]["code"] == "invalid_session"
            assert other.request(T.PROFILE_GET_REQUEST, {})["type"] != "error"
    restored = ServerApplication(**storage)
    assert credential not in restored.state.sessions
    assert restored.state.users[actor].email == "recovery-alice@example.test"
    print("[ok] real TCP strict own-session authority, anonymous/foreign rejection, no new token, live route and reload")


def verify_sdk(binary: Path, **storage: str) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address:
        result = subprocess.run([str(binary.resolve()), address[0], str(address[1])],
                                capture_output=True, text=True, timeout=60)
        assert result.returncode == 0, result.stdout + result.stderr
        assert "actual Qt-free saved-session identity/recovery/isolation ok" in result.stdout
        assert len(app.state.sessions) == 2, "SDK recovery minted or revoked a credential"
    print("[ok] actual Qt-free existing-session SDK, authoritative device and current-owner isolation")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--sdk-only", action="store_true")
    args = parser.parse_args()
    if args.sdk_only and args.binary is None:
        parser.error("--sdk-only requires --binary")
    with tempfile.TemporaryDirectory(prefix="session-recovery-") as temporary:
        for key, suffix in (("state_file", "json"), ("db_file", "sqlite3")):
            if not args.sdk_only:
                verify(**{key: str(Path(temporary) / ("service." + suffix))})
            if args.binary is not None:
                verify_sdk(args.binary, **{key: str(Path(temporary) / ("sdk." + suffix))})
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
