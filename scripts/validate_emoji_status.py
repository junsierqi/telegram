"""Exercise private account status writes, expiry and recovery through TCP."""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    get, set_status = MessageType.EMOJI_STATUS_GET_REQUEST, MessageType.EMOJI_STATUS_SET_REQUEST
    peer_details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    peer = {"conversation_id": "conv_alice_bob"}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as second_device:
        alice.login("alice")
        bob.login("bob")
        second = second_device.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "status-alice-device",
        })["payload"]
        second_device.credential, second_device.actor = second["session_id"], second["user_id"]
        request = {"text": "🌙", "duration_seconds": 900, "revision": 0}
        assert bob.request(set_status, request)["payload"]["code"] == "conversation_permission_denied"
        assert alice.request(set_status, {**request, "text": "plain text"})["payload"]["code"] == "invalid_input_payload"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("no storage")):
            assert alice.request(set_status, request)["type"] == "error"
        initial = alice.request(get, {})["payload"]
        assert not initial["text"] and initial["revision"] == 0
        assert not bob.request(peer_details, peer)["payload"]["emoji_status"]["text"]
        assert not any(frame["type"] == "peer_emoji_status_changed" for frame in bob.pending)
        result = alice.request(set_status, request)["payload"]
        assert result == {"text": "🌙", "expires_at_ms": (now + 900) * 1000, "premium": True, "revision": 1}
        assert second_device.request(get, {})["payload"] == result
        published = bob.request(peer_details, peer)["payload"]["emoji_status"]
        assert published == {"text": "🌙", "expires_at_ms": (now + 900) * 1000}
        event, = [frame for frame in bob.pending if frame["type"] == "peer_emoji_status_changed"]
        assert event["session_id"] == bob.credential and event["actor_user_id"] == alice.actor
        assert event["payload"] == {"user_id": alice.actor}
        assert alice.request(peer_details, peer)["payload"]["emoji_status"] == {"text": "", "expires_at_ms": 0}
        assert any(frame["type"] == "emoji_status_changed" and frame["payload"] == result for frame in second_device.pending)
        assert second_device.request(set_status, request)["payload"]["code"] == "emoji_status_conflict"

    now += 901
    restored = ServerApplication(clock=lambda: now, **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        expired = alice.request(get, {})["payload"]
        assert expired == {"text": "", "expires_at_ms": 0, "premium": True, "revision": 1}
        assert bob.request(peer_details, peer)["payload"]["emoji_status"] == {"text": "", "expires_at_ms": 0}
        permanent = alice.request(set_status, {"text": "☕", "revision": 1})["payload"]
        assert permanent["text"] == "☕" and permanent["expires_at_ms"] == 0 and permanent["revision"] == 2
        assert bob.request(peer_details, peer)["payload"]["emoji_status"] == {"text": "☕", "expires_at_ms": 0}
        cleared = alice.request(set_status, {"text": "", "revision": 2})["payload"]
        assert not cleared["text"] and cleared["revision"] == 3
        assert bob.request(peer_details, peer)["payload"]["emoji_status"] == {"text": "", "expires_at_ms": 0}


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-emoji-status-") as directory:
        verify(db_file=str(Path(directory) / "status.sqlite"))
        print("[ok ] SQLite entitlement, validation, device updates, rollback, expiry and clearing")
        verify(state_file=str(Path(directory) / "status.json"))
        print("[ok ] JSON entitlement, validation, device updates, rollback, expiry and clearing")
