"""Verify voluntary invitation redemption and approval through TCP."""
from __future__ import annotations

import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error, snapshot
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def check_invites(**storage):
    app = ServerApplication(**storage)
    create = MessageType.INVITE_LINK_CREATE_REQUEST
    redeem = MessageType.INVITE_LINK_REDEEM_REQUEST
    revoke = MessageType.INVITE_LINK_REVOKE_REQUEST
    links = MessageType.INVITE_LINK_LIST_REQUEST
    pending = MessageType.JOIN_REQUEST_LIST_REQUEST
    resolve = MessageType.JOIN_REQUEST_RESOLVE_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        channel = alice.request(MessageType.CONVERSATION_CREATE, {"peer_kind": "channel", "title": "Approval fixture"})
        channel_id = channel["payload"]["conversation_id"]
        target = {"conversation_id": channel_id}
        assert alice.request(MessageType.MESSAGE_SEND, {**target, "text": "Private history"})["type"] == "message_deliver"
        error(alice, create, {**target, "expires_at_ms": -1}, "invalid_invite_policy")
        error(bob, create, {**target, "approval_required": True}, "conversation_access_denied")
        first = alice.request(create, {**target, "approval_required": True})
        assert first["type"] == "invite_link_create_response"
        invitation = first["payload"]
        token = {"token": invitation["token"]}
        assert invitation["token"] not in repr(app.state._runtime_payload())
        applied = bob.request(redeem, token)
        assert applied["type"] == "invite_link_redeem_response"
        assert applied["payload"] == {**target, "status": "pending", "conversation": None}
        assert bob.request(redeem, token)["payload"]["status"] == "pending"
        assert snapshot(bob, channel_id) is None
        error(bob, pending, target, "conversation_access_denied")
        assert len(alice.request(pending, target)["payload"]["requests"]) == 1

    if storage:
        app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        restored = alice.request(links, target)["payload"]["links"]
        assert restored == [{
            "invite_id": invitation["invite_id"], "approval_required": True, "expires_at_ms": 0,
        }]
        queue = alice.request(pending, target)["payload"]["requests"]
        assert len(queue) == 1 and queue[0]["user_id"] == "u_bob"
        decision = {**target, "user_id": "u_bob", "approved": True}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(alice, resolve, decision, "unknown")
            assert snapshot(bob, channel_id) is None
            assert alice.request(pending, target)["payload"]["requests"] == queue
        assert alice.request(resolve, {**decision, "approved": False})["type"] == "join_request_resolve_response"
        assert snapshot(bob, channel_id) is None
        assert bob.request(redeem, token)["payload"]["status"] == "pending"
        assert alice.request(revoke, {**target, "invite_id": invitation["invite_id"]})["type"] == "invite_link_revoke_response"
        assert not alice.request(pending, target)["payload"]["requests"]
        error(bob, redeem, token, "invite_invalid_or_expired")
        error(alice, resolve, decision, "join_request_not_found")

        with patch.object(app.chat_service, "_now_ms", return_value=1000):
            expires = alice.request(create, {**target, "approval_required": True, "expires_at_ms": 2000})["payload"]
            assert bob.request(redeem, {"token": expires["token"]})["payload"]["status"] == "pending"
        with patch.object(app.chat_service, "_now_ms", return_value=2000):
            error(bob, redeem, {"token": expires["token"]}, "invite_invalid_or_expired")
            error(alice, resolve, decision, "invite_invalid_or_expired")
        assert snapshot(bob, channel_id) is None

        allowed = alice.request(create, {**target, "approval_required": True})["payload"]
        assert bob.request(redeem, {"token": allowed["token"]})["payload"]["status"] == "pending"
        assert alice.request(resolve, decision)["type"] == "join_request_resolve_response"
        assert snapshot(bob, channel_id)["messages"][0]["text"] == "Private history"
        error(bob, pending, target, "conversation_permission_denied")
        assert bob.request(MessageType.CONVERSATION_LEAVE_REQUEST, {**target, "confirmed": True})["type"] == "conversation_updated"
        direct = alice.request(create, target)["payload"]
        assert bob.request(redeem, {"token": direct["token"]})["payload"]["status"] == "joined"
        assert app.state.conversations[channel_id].participant_user_ids.count("u_bob") == 1


if __name__ == "__main__":
    with TemporaryDirectory(prefix="invitation-links-") as directory:
        check_invites(state_file=str(Path(directory) / "state.json"))
        check_invites(db_file=str(Path(directory) / "state.sqlite3"))
    print("[ok] persisted invite links, pending access, approval, rejection, expiry, revocation and rollback")
