"""Validate account-owned rich shortcut templates over the real TCP service."""
from __future__ import annotations

import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify_durable_batches(**storage: str) -> None:
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    send = MessageType.QUICK_REPLY_SEND_REQUEST
    update = MessageType.QUICK_REPLY_UPDATE_REQUEST
    shortcut = "local:00000000-0000-4000-a000-000000000003"
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        saved = open_chat(alice, alice.actor)["conversation_id"]
        reply = alice.request(update, {
            "id": shortcut, "operation": "create", "revision": 1,
            "name": "durable_batch", "text": "First durable message",
        })["payload"]
        reply = alice.request(update, {
            "id": shortcut, "operation": "append", "revision": reply["revision"],
            "text": "Second durable message",
        })["payload"]
        request = {
            "conversation_id": saved, "id": shortcut,
            "revision": reply["revision"], "send_key": "c" * 32,
        }
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            assert alice.request(send, request)["type"] == "error"
        assert (alice.actor, request["send_key"]) not in app.state.message_send_receipts
        assert not app.state.conversations[saved].messages
        sent = alice.request(send, request)["payload"]
        assert not sent["replayed"] and len(sent["messages"]) == 2
        receipt = app.state.message_send_receipts[(alice.actor, request["send_key"])]
        assert receipt.message_id == sent["messages"][0]["message_id"]
        assert alice.request(send, {**request, "conversation_id": "conv_alice_bob"})[
            "payload"]["code"] == "quick_reply_conflict"
        assert alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": saved, "text": "Different operation",
            "request_id": request["send_key"],
        })["payload"]["code"] == "invalid_input_payload"
        other_key = "d" * 32
        assert alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": saved, "text": "Text owns this key", "request_id": other_key,
        })["type"] == "message_deliver"
        assert alice.request(send, {**request, "send_key": other_key})[
            "payload"]["code"] == "quick_reply_conflict"
        cleared = alice.request(MessageType.SAVED_MESSAGES_HISTORY_UPDATE_REQUEST, {
            "conversation_id": saved,
        })
        assert cleared["type"] == "saved_messages_history_updated"
        assert not app.state.conversations[saved].messages
        assert alice.request(send, request)["payload"] == {"messages": [], "replayed": True}
        assert not app.state.conversations[saved].messages

    restored = ServerApplication(**storage)
    with (local_server(restored) as endpoint, Peer(endpoint) as alice,
          Peer(endpoint) as second, Peer(endpoint) as bob):
        alice.login("alice")
        second.login("alice")
        bob.login("bob")
        assert alice.request(send, request)["payload"] == {"messages": [], "replayed": True}, (
            "Retry recreated a cleared shortcut batch after service reload"
        )
        assert not restored.state.conversations[saved].messages
        assert restored.state.message_send_receipts[(alice.actor, request["send_key"])] == receipt
        alice.request(MessageType.QUICK_REPLIES_LIST_REQUEST, {})
        second.request(MessageType.QUICK_REPLIES_LIST_REQUEST, {})
        assert not any(frame["type"] == "message_deliver" for frame in alice.pending + second.pending)

        # A receipt never substitutes for the current entitlement or target permission.
        restored.state.account_features[alice.actor]["premium"] = False
        assert alice.request(send, request)["payload"]["code"] == "conversation_permission_denied"
        restored.state.account_features[alice.actor]["premium"] = True
        restored.state.account_features[bob.actor] = {"premium": True}
        bob_reply = bob.request(update, {
            "id": shortcut, "operation": "create", "revision": 1,
            "name": "bob_batch", "text": "Bob owns his operation",
        })["payload"]
        bob_request = {**request, "revision": bob_reply["revision"]}
        assert bob.request(send, bob_request)["payload"]["code"] == "conversation_access_denied"
        bob_saved = open_chat(bob, bob.actor)["conversation_id"]
        bob_sent = bob.request(send, {**bob_request, "conversation_id": bob_saved})["payload"]
        assert not bob_sent["replayed"] and len(bob_sent["messages"]) == 1
        assert (bob.actor, request["send_key"]) in restored.state.message_send_receipts
        assert not restored.state.conversations[saved].messages

        concurrent = {**request, "send_key": "e" * 32}
        barrier = threading.Barrier(2)

        def send_concurrently(peer: Peer) -> dict:
            barrier.wait(timeout=5)
            return peer.request(send, concurrent)

        with ThreadPoolExecutor(max_workers=2) as executor:
            responses = list(executor.map(send_concurrently, (alice, second)))
        assert all(response["type"] == "quick_reply_send_response" for response in responses)
        assert sorted(response["payload"]["replayed"] for response in responses) == [False, True]
        batch = restored.state.conversations[saved].messages
        assert [item["text"] for item in batch] == ["First durable message", "Second durable message"]
        assert (alice.actor, concurrent["send_key"]) in restored.state.message_send_receipts
        alice.request(MessageType.QUICK_REPLIES_LIST_REQUEST, {})
        second.request(MessageType.QUICK_REPLIES_LIST_REQUEST, {})
        deliveries = [frame["payload"]["message_id"] for frame in alice.pending + second.pending
                      if frame["type"] == "message_deliver"]
        assert sorted(deliveries) == sorted(item["message_id"] for item in batch)

        changed = alice.request(update, {
            "id": shortcut, "operation": "rename", "revision": request["revision"],
            "name": "changed_batch",
        })["payload"]
        assert alice.request(send, {**concurrent, "revision": changed["revision"]})[
            "payload"]["code"] == "quick_reply_conflict"
        legacy_request = {**request, "send_key": "f" * 32, "revision": changed["revision"]}
        assert not alice.request(send, legacy_request)["payload"]["replayed"]
        # Explicit legacy fixture: old versions persisted batch rows without receipts.
        restored.state.message_send_receipts.pop((alice.actor, legacy_request["send_key"]))
        restored.state.save_runtime_state()

    legacy = ServerApplication(**storage)
    with local_server(legacy) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert (alice.actor, legacy_request["send_key"]) not in legacy.state.message_send_receipts
        assert alice.request(send, legacy_request)["payload"] == {"messages": [], "replayed": True}
        assert len(legacy.state.conversations[saved].messages) == 4

    print("[ok ] durable batch clear/reload, actor/target/kind/revision isolation, rollback and concurrency")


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
        verify_durable_batches(db_file=str(Path(directory) / "durable.sqlite"))
        verify_durable_batches(state_file=str(Path(directory) / "durable.json"))
        verify(db_file=str(Path(directory) / "replies.sqlite"))
        print("[ok ] SQLite shortcut authorization, rich content, revision, rollback, rename and deletion")
        verify(state_file=str(Path(directory) / "replies.json"))
        print("[ok ] JSON shortcut authorization, rich content, revision, rollback, rename and deletion")
