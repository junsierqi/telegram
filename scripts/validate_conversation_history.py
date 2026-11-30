"""Exercise personal and shared conversation history operations over TCP."""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import snapshot
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def check_conversation_history(**storage):
    app = ServerApplication(**storage)
    peer_id = "conv_alice_bob"
    operation = MessageType.CONVERSATION_HISTORY_UPDATE_REQUEST

    def send(peer, conversation, text):
        reply = peer.request(MessageType.MESSAGE_SEND, {"conversation_id": conversation, "text": text})
        assert reply["type"] == "message_deliver", reply["payload"]
        return reply["payload"]["message_id"]

    def update(peer, conversation=peer_id, **options):
        return peer.request(operation, {"conversation_id": conversation, **options})

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        old = send(alice, peer_id, "Before personal clear https://example.test/previous")
        attachment = alice.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": peer_id, "filename": "old-clear.txt", "size_bytes": 1, "content_b64": "YQ==",
        })["payload"]["attachment_id"]
        cursor = snapshot(bob, peer_id)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture storage failure")):
            assert update(bob)["payload"]["code"] == "unknown"
        assert snapshot(bob, peer_id)["messages"] == cursor["messages"]
        cleared = update(bob)["payload"]
        assert not cleared["removed"] and cleared["conversation"]["messages"] == []
        assert snapshot(alice, peer_id)["messages"] == cursor["messages"]
        assert not snapshot(bob, peer_id)["messages"]
        call = bob.request(MessageType.CONVERSATION_SYNC, {
            "versions": {peer_id: cursor["version"]}, "cursors": {peer_id: old},
        })["payload"]
        changed = next(row for row in call["conversations"] if row["conversation_id"] == peer_id)
        assert changed["full_snapshot"] and not changed["messages"]
        search = bob.request(MessageType.MESSAGE_SEARCH_REQUEST, {
            "query": "Before personal clear", "conversation_id": peer_id,
        })
        assert search["payload"]["results"] == []
        shared = bob.request(MessageType.SHARED_MEDIA_PAGE_REQUEST, {"conversation_id": peer_id, "kind": "links"})
        assert shared["payload"]["entries"] == []
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                           {"attachment_id": attachment})["payload"]["code"] == "attachment_access_denied"
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                             {"attachment_id": attachment})["payload"]["content_b64"] == "YQ=="
        assert bob.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": peer_id, "source_message_id": old, "target_conversation_id": peer_id,
        })["payload"]["code"] == "unknown_message"
        assert alice.request(MessageType.MESSAGE_EDIT, {
            "conversation_id": peer_id, "message_id": old, "text": "Editing a hidden row",
        })["type"] == "message_edited"
        snapshot(bob, peer_id)
        assert not any(frame["type"] == "message_edited" and frame["payload"]["message_id"] == old for frame in bob.pending)
        fresh = send(alice, peer_id, "After personal clear")
        assert [msg["message_id"] for msg in snapshot(bob, peer_id)["messages"]] == [fresh]

        removed = update(bob, remove_conversation=True)["payload"]
        assert removed["removed"] and snapshot(bob, peer_id) is None
        sync = bob.request(MessageType.CONVERSATION_SYNC, {"cursors": {peer_id: fresh}})["payload"]
        assert peer_id in sync["removed_conversation_ids"]
        assert snapshot(alice, peer_id)["messages"]
        reopened = open_chat(bob, alice.actor)
        assert reopened["conversation_id"] == peer_id and not reopened["messages"]
        assert update(bob, remove_conversation=True)["payload"]["removed"]
        resumed = send(alice, peer_id, "Returned to the list from the live sender")
        visible = snapshot(bob, peer_id)
        assert [message["message_id"] for message in visible["messages"]] == [resumed]
        assert any(frame["type"] == "conversation_updated"
                   and frame["payload"]["conversation_id"] == peer_id
                   and [message["message_id"] for message in frame["payload"]["messages"]] == [resumed]
                   for frame in bob.pending)

        group = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "History group", "participant_user_ids": [bob.actor],
        })["payload"]["conversation_id"]
        group_original = send(alice, group, "Group history only hidden from one viewer")
        assert update(bob, group, for_everyone=True)["payload"]["code"] == "conversation_permission_denied"
        assert not update(bob, group)["payload"]["conversation"]["messages"]
        assert snapshot(alice, group)["messages"][-1]["message_id"] == group_original
        assert update(alice, for_everyone=True)["payload"]["conversation"]["messages"] == []
        assert snapshot(bob, peer_id)["messages"] == []
        assert not app.state.conversations[peer_id].messages
        assert any(frame["type"] == "conversation_history_updated" for frame in bob.pending)

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert not snapshot(bob, group)["messages"] and snapshot(alice, group)["messages"][-1]["message_id"] == group_original
        assert not snapshot(alice, peer_id)["messages"] and not snapshot(bob, peer_id)["messages"]
        new = send(bob, peer_id, "Works after shared removal and restart")
        assert snapshot(alice, peer_id)["messages"][-1]["message_id"] == new


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-conversation-history-") as directory:
        check_conversation_history(db_file=str(Path(directory) / "runtime.sqlite3"))
        print("[ok ] SQLite per-user and shared history changes, reappearance and restart")
        check_conversation_history(state_file=str(Path(directory) / "runtime.json"))
        print("[ok ] JSON per-user and shared history changes, reappearance and restart")
