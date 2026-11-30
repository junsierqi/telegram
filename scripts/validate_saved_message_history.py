"""Verify Saved Messages clearing, removal and cleanup over live TCP."""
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


def check_saved_history(**storage):
    app = ServerApplication(**storage)
    operation = MessageType.SAVED_MESSAGES_HISTORY_UPDATE_REQUEST
    private_chat = "conv_alice_bob"

    def attach(peer, conversation, filename):
        reply = peer.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": conversation, "filename": filename, "mime_type": "text/plain",
            "size_bytes": 1, "content_b64": "YQ==",
        })
        assert reply["type"] == "message_deliver", reply["payload"]
        return reply["payload"]

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as second:
        alice.login("alice")
        bob.login("bob")
        resumed = second.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "saved-history-secondary",
        })["payload"]
        second.credential, second.actor = resumed["session_id"], resumed["user_id"]
        saved = open_chat(alice, alice.actor)["conversation_id"]
        delivered = alice.request(MessageType.MESSAGE_SEND, {"conversation_id": saved, "text": "Original note"})
        assert delivered["type"] == "message_deliver"
        pending = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": saved, "text": "Future reminder", "scheduled_at_ms": 9_000_000_000_000,
        })["payload"]
        orphaned = attach(alice, saved, "Private file")
        retained = attach(alice, saved, "Shared file")
        forwarded = alice.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": saved, "source_message_id": retained["message_id"],
            "target_conversation_id": private_chat,
        })
        assert forwarded["type"] == "message_deliver"
        assert bob.request(operation, {"conversation_id": saved})["payload"]["code"] == "conversation_access_denied"
        assert alice.request(operation, {"conversation_id": private_chat})["payload"]["code"] == "conversation_access_denied"
        request = {"conversation_id": saved}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("injected save failure")):
            assert alice.request(operation, request)["payload"]["code"] == "unknown"
        assert len(snapshot(alice, saved)["messages"]) == 3 and orphaned["attachment_id"] in app.state.attachments
        cleared = alice.request(operation, request)
        assert not cleared["payload"]["removed"] and cleared["payload"]["conversation"]["messages"] == []
        assert not snapshot(second, saved)["messages"] and snapshot(bob, saved) is None
        assert any(frame["type"] == "saved_messages_history_updated" for frame in second.pending)
        assert not any(frame["type"] == "saved_messages_history_updated" for frame in bob.pending)
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                             {"attachment_id": orphaned["attachment_id"]})["payload"]["code"] == "unknown_attachment"
        rows = alice.request(MessageType.SCHEDULED_MESSAGES_LIST_REQUEST, request)["payload"]["messages"]
        assert [msg["message_id"] for msg in rows] == [pending["message_id"]]
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                           {"attachment_id": retained["attachment_id"]})["payload"]["content_b64"] == "YQ=="
        remove_request = {**request, "remove_conversation": True}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("injected removal failure")):
            assert alice.request(operation, remove_request)["payload"]["code"] == "unknown"
        assert snapshot(alice, saved) is not None
        removed = alice.request(operation, remove_request)
        assert removed["payload"]["removed"] and snapshot(alice, saved) is None
        assert app.state.attachments[retained["attachment_id"]].conversation_id == private_chat
        assert not app.chat_service.release_due_scheduled(now_ms=pending["scheduled_at_ms"])

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert snapshot(alice, saved) is None
        reopened = open_chat(alice, alice.actor)
        assert reopened["conversation_id"] != saved and not reopened["messages"]
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                           {"attachment_id": retained["attachment_id"]})["payload"]["content_b64"] == "YQ=="


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-saved-history-") as directory:
        check_saved_history(db_file=str(Path(directory) / "runtime.sqlite3"))
        print("[ok ] SQLite Saved Messages clear, removal, authorization, rollback and restart")
        check_saved_history(state_file=str(Path(directory) / "runtime.json"))
        print("[ok ] JSON Saved Messages clear, removal, authorization, rollback and restart")
