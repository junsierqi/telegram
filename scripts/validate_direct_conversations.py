"""Exercise project private conversations and Saved Messages over TCP and storage."""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import error, snapshot
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def open_chat(peer, target):
    reply = peer.request(MessageType.CONVERSATION_OPEN_DIRECT_REQUEST, {"target_user_id": target})
    assert reply["type"] == "conversation_updated", reply
    return reply["payload"]


def check_direct(**storage):
    app = ServerApplication(**storage)
    app.auth_service.register(username="direct_friend", password="direct_friend_pw",
                              display_name="Direct Fixture", device_id="fixture-registration")
    open_request = MessageType.CONVERSATION_OPEN_DIRECT_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as friend:
        alice.login("alice")
        bob.login("bob")
        friend.login("direct_friend")
        assert open_chat(alice, bob.actor)["conversation_id"] == "conv_alice_bob"
        error(alice, open_request, {"target_user_id": "missing"}, "unknown_user")
        before = set(app.state.conversations)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
            error(alice, open_request, {"target_user_id": friend.actor}, "unknown")
        assert set(app.state.conversations) == before
        dm = open_chat(alice, friend.actor)
        dm_id = dm["conversation_id"]
        assert dm["title"] == "Direct Fixture" and dm["peer_kind"] == "user"
        assert snapshot(friend, dm_id)["title"] == "Alice"
        assert any(frame["type"] == "conversation_updated" and frame["payload"]["conversation_id"] == dm_id
                   and frame["payload"]["title"] == "Alice" for frame in friend.pending)
        assert open_chat(friend, alice.actor)["conversation_id"] == dm_id
        assert snapshot(bob, dm_id) is None
        for operation, payload in (
            (MessageType.CONVERSATION_PIN_TOGGLE_REQUEST, {"pinned": True}),
            (MessageType.CONVERSATION_ARCHIVE_TOGGLE_REQUEST, {"archived": True}),
            (MessageType.CONVERSATION_MUTE_UPDATE_REQUEST, {"muted_until_ms": -1}),
        ):
            reply = alice.request(operation, {"conversation_id": dm_id, **payload})
            assert reply["type"] != "error", reply
        own, other = open_chat(alice, friend.actor), open_chat(friend, alice.actor)
        assert own["pinned"] and own["archived"] and own["muted_until_ms"] == -1
        assert not other["pinned"] and not other["archived"] and other["muted_until_ms"] == 0
        saved = open_chat(alice, alice.actor)
        saved_id = saved["conversation_id"]
        assert saved["title"] == "Saved Messages" and saved["participant_user_ids"] == [alice.actor]
        for conversation_id in (dm_id, saved_id):
            error(alice, MessageType.CONVERSATION_ADD_PARTICIPANT,
                  {"conversation_id": conversation_id, "user_id": bob.actor}, "invalid_conversation_kind")
            error(alice, MessageType.CONVERSATION_REMOVE_PARTICIPANT,
                  {"conversation_id": conversation_id, "user_id": alice.actor}, "invalid_conversation_kind")
        assert snapshot(friend, saved_id) is None and snapshot(bob, saved_id) is None
        error(bob, MessageType.MESSAGE_SEND, {"conversation_id": saved_id, "text": "unauthorized"},
              "conversation_access_denied")
        for conversation_id, text in ((dm_id, "Direct message"), (saved_id, "Personal note")):
            sent = alice.request(MessageType.MESSAGE_SEND, {"conversation_id": conversation_id, "text": text})
            assert sent["type"] == "message_deliver", sent
            assert snapshot(alice, conversation_id)["messages"][-1]["text"] == text
        assert snapshot(friend, dm_id)["messages"][-1]["text"] == "Direct message"

    restarted = ServerApplication(**storage)
    with local_server(restarted) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as friend:
        alice.login("alice")
        friend.login("direct_friend")
        assert open_chat(friend, alice.actor)["conversation_id"] == dm_id
        reopened = open_chat(alice, friend.actor)
        assert reopened["pinned"] and reopened["archived"] and reopened["muted_until_ms"] == -1
        assert open_chat(alice, alice.actor)["conversation_id"] == saved_id
        assert snapshot(alice, saved_id)["messages"][-1]["text"] == "Personal note"
        assert snapshot(friend, dm_id)["messages"][-1]["text"] == "Direct message"
        assert snapshot(friend, saved_id) is None


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-direct-chat-") as directory:
        check_direct(db_file=str(Path(directory) / "runtime.sqlite3"))
        print("[ok ] SQLite direct chat and private Saved Messages survived restart")
        check_direct(state_file=str(Path(directory) / "runtime.json"))
        print("[ok ] JSON direct chat and private Saved Messages survived restart")
