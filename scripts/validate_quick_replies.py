"""Validate account-owned rich shortcut templates over the real TCP service."""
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
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    list_replies = MessageType.QUICK_REPLIES_LIST_REQUEST
    get_reply = MessageType.QUICK_REPLY_GET_REQUEST
    update = MessageType.QUICK_REPLY_UPDATE_REQUEST
    send = MessageType.QUICK_REPLY_SEND_REQUEST
    shortcut = "local:00000000-0000-4000-a000-000000000001"
    another = "local:00000000-0000-4000-a000-000000000002"
    formatting = {"spans": [{"offset": 3, "length": 5, "tags": "**"}], "blocks": []}
    create = {"id": shortcut, "operation": "create", "revision": 1, "name": "welcome",
              "text": "🌙 hello", "formatting": formatting}

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as second, Peer(endpoint) as bob:
        alice.login("alice")
        second.login("alice")
        bob.login("bob")
        assert alice.request(list_replies, {})["payload"] == {"premium": True, "shortcuts": []}
        assert bob.request(update, create)["payload"]["code"] == "conversation_permission_denied"
        assert alice.request(get_reply, {"id": []})["payload"]["code"] == "invalid_input_payload"
        assert alice.request(update, {**create, "name": "bad/name"})["payload"]["code"] == "invalid_input_payload"
        assert alice.request(update, {**create, "formatting": {"spans": [{"offset": 1, "length": 2, "tags": "**"}]}})[
            "payload"]["code"] == "invalid_input_payload"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            assert alice.request(update, create)["type"] == "error"
        assert alice.request(list_replies, {})["payload"]["shortcuts"] == []

        first = alice.request(update, create)["payload"]
        first_id = first["messages"][0]["id"]
        assert first["revision"] == 2 and first["messages"] == [
            {"id": first_id, "text": create["text"], "formatting": formatting}
        ]
        assert second.request(get_reply, {"id": shortcut})["payload"]["messages"] == first["messages"]
        assert bob.request(list_replies, {})["payload"]["shortcuts"] == []
        assert bob.request(get_reply, {"id": shortcut})["payload"]["code"] == "quick_reply_not_found"
        assert alice.request(update, {**create, "id": another})["payload"]["code"] == "quick_reply_conflict"
        second_reply = alice.request(update, {**create, "id": another, "name": "follow_up"})["payload"]
        assert second_reply["id"] == another
        assert alice.request(update, {"id": shortcut, "operation": "rename", "name": "follow_up", "revision": 2})[
            "payload"]["code"] == "quick_reply_conflict"
        appended = alice.request(update, {"id": shortcut, "operation": "append", "text": "Second message", "revision": 2})[
            "payload"]
        assert appended["revision"] == 3 and len(appended["messages"]) == 2
        assert second.request(update, {"id": shortcut, "operation": "delete", "revision": 2})[
            "payload"]["code"] == "quick_reply_conflict"
        edited = second.request(update, {"id": shortcut, "operation": "edit", "message_id": first_id,
                                         "revision": 3, "text": "Edited greeting"})["payload"]
        assert edited["revision"] == 4 and edited["messages"][0]["text"] == "Edited greeting"
        renamed = second.request(update, {"id": shortcut, "operation": "rename", "revision": 4, "name": "greeting"})[
            "payload"]
        assert renamed["id"] == shortcut and renamed["revision"] == 5 and renamed["name"] == "greeting"
        send_request = {"conversation_id": "conv_alice_bob", "id": shortcut, "revision": 5, "send_key": "a" * 32}
        assert bob.request(send, send_request)["payload"]["code"] == "quick_reply_not_found"
        assert alice.request(send, {**send_request, "revision": 4})["payload"]["code"] == "quick_reply_conflict"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            assert alice.request(send, send_request)["type"] == "error"
        history = app.state.conversations["conv_alice_bob"].messages
        assert not any(message.get("quick_reply_send_key") == "a" * 32 for message in history)
        sent = alice.request(send, send_request)["payload"]
        assert not sent["replayed"] and [item["text"] for item in sent["messages"]] == ["Edited greeting", "Second message"]
        assert [item["message_id"] for item in history if item.get("quick_reply_send_key") == "a" * 32] == [
            item["message_id"] for item in sent["messages"]
        ]
        assert alice.request(send, send_request)["payload"] == {"messages": [], "replayed": True}
        assert alice.request(send, {**send_request, "id": another, "revision": 2})["payload"]["code"] == "quick_reply_conflict"
        bob.request(list_replies, {})
        assert [frame["payload"]["text"] for frame in bob.pending if frame["type"] == "message_deliver"] == [
            "Edited greeting", "Second message",
        ]

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(send, send_request)["payload"] == {"messages": [], "replayed": True}
        assert alice.request(list_replies, {})["payload"]["shortcuts"] == [
            {"id": shortcut, "name": "greeting", "count": 2}, {"id": another, "name": "follow_up", "count": 1},
        ]
        assert alice.request(get_reply, {"id": shortcut})["payload"]["messages"] == edited["messages"]
        remove = {"id": shortcut, "operation": "remove_many", "revision": 5}
        assert alice.request(update, {**remove, "message_ids": [first_id, "missing"]})[
            "payload"]["code"] == "quick_reply_not_found"
        assert alice.request(get_reply, {"id": shortcut})["payload"]["revision"] == 5
        assert alice.request(update, {**remove, "message_ids": [first_id, edited["messages"][1]["id"]]})[
            "payload"]["deleted"]
        assert alice.request(update, {"id": another, "operation": "delete", "revision": 2})["payload"]["deleted"]
        assert alice.request(list_replies, {})["payload"]["shortcuts"] == []

    with local_server(ServerApplication(**storage)) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(get_reply, {"id": shortcut})["payload"]["code"] == "quick_reply_not_found"
        assert alice.request(list_replies, {})["payload"]["shortcuts"] == []


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-quick-replies-") as directory:
        verify(db_file=str(Path(directory) / "replies.sqlite"))
        print("[ok ] SQLite shortcut authorization, rich content, revision, rollback, rename and deletion")
        verify(state_file=str(Path(directory) / "replies.json"))
        print("[ok ] JSON shortcut authorization, rich content, revision, rollback, rename and deletion")
