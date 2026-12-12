"""Validate account-owned rich shortcut templates over the real TCP service."""
from __future__ import annotations

import base64
import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_sticker_library import WEBP, upload_sticker
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType


def reject_staged_feature_save(app: ServerApplication, peer: Peer, operation: MessageType,
                               request: dict, feature: str) -> None:
    """Reject an actual feature save while another real whole-state save waits."""
    staged = threading.Event()
    release = threading.Event()
    attempted = threading.Event()
    previous = deepcopy(app.state.account_features.get(peer.actor, {}).get(feature))
    original_save = app.state.save_runtime_state

    def reject() -> None:
        assert app.state.account_features.get(peer.actor, {}).get(feature) != previous
        staged.set()
        assert release.wait(5), "The owned feature save barrier timed out"
        raise OSError("feature save")

    def save_other_state() -> None:
        attempted.set()
        original_save()

    with (patch.object(app.state, "save_runtime_state", side_effect=reject),
          ThreadPoolExecutor(max_workers=2) as executor):
        failed = executor.submit(peer.request, operation, request)
        try:
            assert staged.wait(5), "The actual mutation did not stage its feature"
            saving = executor.submit(save_other_state)
            assert attempted.wait(5), "The concurrent state save did not start"
            try:
                saving.result(timeout=0.15)
            except TimeoutError:
                pass
            else:
                raise AssertionError("A concurrent whole-state save published an uncommitted feature")
        finally:
            release.set()
        assert failed.result(timeout=5)["payload"]["code"] == "unknown"
        saving.result(timeout=5)


def verify_sticker_templates(*, attachment_dir: str | None = None, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    drop_armed = threading.Event()
    dropped = []

    def configure(server: ThreadedControlPlaneServer) -> None:
        nonlocal dropped
        dropped = drop_first_reply(server, lambda frame: (
            drop_armed.is_set() and frame.get("type") == "quick_reply_send_response"
            and not frame.get("correlation_id", "").startswith("push_")
            and not frame["payload"]["replayed"]
        ), "messages")

    with local_server(app, configure) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        source = upload_sticker(bob)
        published = app.sticker_library.publish_set(
            bob.actor, "Template sticker", "template_sticker", [source["attachment_id"]],
        )
        pack, = app.sticker_library.query(alice.actor, set_id=published["set_id"])["groups"]
        sticker, = pack["items"]
        before = {key: len(chat.messages) for key, chat in app.state.conversations.items()}
        update = MessageType.QUICK_REPLY_UPDATE_REQUEST
        identifier = "local:00000000-0000-4000-a000-000000000004"
        create = {
            "id": identifier, "operation": "create",
            "revision": 1, "name": "sticker_template", "sticker_id": sticker["id"],
            "sticker": {"filename": "Untrusted caller metadata"},
        }
        for invalid, code in ((None, "invalid_input_payload"), ([], "invalid_input_payload"),
                              ("missing_sticker", "unknown_attachment")):
            assert alice.request(update, {**create, "sticker_id": invalid})["payload"]["code"] == code
        assert alice.request(update, {**create, "text": "Invalid caption"})[
            "payload"]["code"] == "invalid_input_payload"
        reject_staged_feature_save(app, alice, update, create, "quick_replies")
        assert not ServerApplication(attachment_dir=attachment_dir, **storage).state.account_features[
            "u_alice"].get("quick_replies")
        assert alice.request(MessageType.QUICK_REPLIES_LIST_REQUEST, {})["payload"]["shortcuts"] == []
        created = alice.request(update, create)
        assert created["type"] == "quick_reply_response", created["payload"]
        assert created["payload"]["messages"][0]["sticker"] == sticker
        assert {key: len(chat.messages) for key, chat in app.state.conversations.items()} == before
        formatted = {"spans": [{"offset": 0, "length": 7, "tags": "**"}], "blocks": []}
        reply = alice.request(update, {
            "id": identifier, "operation": "append", "revision": 2,
            "text": "Between stickers", "formatting": formatted,
        })["payload"]
        reply = alice.request(update, {
            "id": identifier, "operation": "append", "revision": 3, "sticker_id": sticker["id"],
        })["payload"]
        assert len(reply["messages"]) == 3
        initial = alice.request(MessageType.BUSINESS_AUTOMATION_GET_REQUEST, {"kind": "greeting"})["payload"]
        enabled_rule = {**initial["rule"], "enabled": True, "template_id": identifier}
        enabled = alice.request(MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST, {
            "kind": "greeting", "revision": 0, "rule": enabled_rule,
        })
        assert enabled["type"] == MessageType.BUSINESS_AUTOMATION_RESPONSE.value
        assert enabled["payload"]["revision"] == 1 and enabled["payload"]["template_available"]
        text_id = "local:00000000-0000-4000-a000-000000000005"
        assert alice.request(update, {
            "id": text_id, "operation": "create", "revision": 1, "name": "active_text", "text": "Hello",
        })["type"] == "quick_reply_response"
        enabled_rule["template_id"] = text_id
        assert alice.request(MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST, {
            "kind": "greeting", "revision": 1, "rule": enabled_rule,
        })["payload"]["revision"] == 2
        appended = alice.request(update, {
            "id": text_id, "operation": "append", "revision": 2, "sticker_id": sticker["id"],
        })
        assert appended["type"] == "quick_reply_response"
        assert appended["payload"]["revision"] == 3 and len(appended["payload"]["messages"]) == 2
        assert appended["payload"]["messages"][1]["sticker"] == sticker
        assert alice.request(MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST, {
            "kind": "greeting", "revision": 2, "rule": {**enabled_rule, "enabled": False},
        })["payload"]["revision"] == 3
        # Remove the extra reference through the real API before the last-owner ACL checks below.
        removed = alice.request(update, {
            "id": text_id, "operation": "remove", "revision": 3,
            "message_id": appended["payload"]["messages"][1]["id"],
        })
        assert removed["type"] == "quick_reply_response" and removed["payload"]["revision"] == 4
        assert [message["text"] for message in removed["payload"]["messages"]] == ["Hello"]
        request = {"conversation_id": "conv_alice_bob", "id": identifier, "revision": 4, "send_key": "1" * 32}
        attachment_ids = set(app.state.attachments)
        disk_files = set(Path(attachment_dir).glob("*.bin")) if attachment_dir else set()
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("batch save")):
            assert alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, request)["payload"]["code"] == "unknown"
        assert set(app.state.attachments) == attachment_ids
        assert (alice.actor, request["send_key"]) not in app.state.message_send_receipts
        assert {key: len(chat.messages) for key, chat in app.state.conversations.items()} == before
        assert not attachment_dir or set(Path(attachment_dir).glob("*.bin")) == disk_files
        real_put = app.chat_service._attachment_store.put
        prepared = 0

        def fail_second_copy(attachment_id: str, contents: bytes) -> str:
            nonlocal prepared
            prepared += 1
            key = real_put(attachment_id, contents)
            if prepared == 2:
                raise OSError("second template attachment after write")
            return key

        with patch.object(app.chat_service._attachment_store, "put", side_effect=fail_second_copy):
            assert alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, request)["payload"]["code"] == "unknown"
        assert set(app.state.attachments) == attachment_ids
        assert (alice.actor, request["send_key"]) not in app.state.message_send_receipts
        assert not attachment_dir or set(Path(attachment_dir).glob("*.bin")) == disk_files
        sent = alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, request)["payload"]
        assert not sent["replayed"] and [item["text"] for item in sent["messages"]] == ["", "Between stickers", ""]
        assert sent["messages"][1]["formatting"] == formatted
        copies = [item for item in sent["messages"] if item["attachment_id"]]
        assert len(copies) == 2 and len({item["attachment_id"] for item in copies}) == 2
        for copied in copies:
            assert copied["attachment_id"] != sticker["id"]
            assert copied["document_media"] == sticker["document_media"]
            body = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": copied["attachment_id"]})["payload"]
            assert base64.b64decode(body["content_b64"], validate=True) == WEBP
        # Fill a second template to the existing shared twenty-message limit.
        limit_id = "local:00000000-0000-4000-a000-000000000006"
        limited = alice.request(update, {**create, "id": limit_id, "name": "sticker_limit"})["payload"]
        for _ in range(19):
            limited = alice.request(update, {
                "id": limit_id, "operation": "append", "revision": limited["revision"], "sticker_id": sticker["id"],
            })["payload"]
        assert len(limited["messages"]) == 20
        assert alice.request(update, {
            "id": limit_id, "operation": "append", "revision": limited["revision"], "sticker_id": sticker["id"],
        })["payload"]["code"] == "invalid_input_payload"
        assert alice.request(update, {"id": limit_id, "operation": "delete", "revision": limited["revision"]})[
            "payload"]["deleted"]
        assert alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, request)["payload"] == {"messages": [], "replayed": True}
        own = open_chat(alice, alice.actor)["conversation_id"]
        concurrent_request = {**request, "conversation_id": own, "send_key": "2" * 32}
        barrier = threading.Barrier(2)

        def send_media_batch(peer: Peer) -> dict:
            barrier.wait(timeout=5)
            return peer.request(MessageType.QUICK_REPLY_SEND_REQUEST, concurrent_request)

        attachments_before_race = set(app.state.attachments)
        with Peer(endpoint) as companion:
            companion.login("alice")
            with ThreadPoolExecutor(max_workers=2) as executor:
                responses = list(executor.map(send_media_batch, (alice, companion)))
        assert all(response["type"] == "quick_reply_send_response" for response in responses)
        assert sorted(response["payload"]["replayed"] for response in responses) == [False, True]
        assert len(app.state.conversations[own].messages) == 3
        assert len(set(app.state.attachments) - attachments_before_race) == 2
        uncertain_request = {**concurrent_request, "send_key": "3" * 32}
        attachments_before_loss = set(app.state.attachments)
        with Peer(endpoint) as uncertain:
            uncertain.login("alice")
            drop_armed.set()
            try:
                uncertain.request(MessageType.QUICK_REPLY_SEND_REQUEST, uncertain_request)
            except TimeoutError:
                pass
            else:
                raise AssertionError("The committed batch acknowledgement was not dropped")
        assert len(dropped) == 1 and len(dropped[0]) == 3
        lost_ids = [message["message_id"] for message in dropped[0]]
        assert [message["message_id"] for message in app.state.conversations[own].messages[-3:]] == lost_ids
        assert alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, uncertain_request)["payload"] == {
            "messages": [], "replayed": True,
        }
        assert len(app.state.conversations[own].messages) == 6
        assert len(set(app.state.attachments) - attachments_before_loss) == 2
        alice.request(MessageType.QUICK_REPLIES_LIST_REQUEST, {})
        assert [frame["payload"]["message_id"] for frame in alice.pending
                if frame["type"] == "message_deliver" and frame["payload"]["message_id"] in lost_ids] == lost_ids
        withdrawn = bob.request(MessageType.STICKER_SET_WITHDRAW_REQUEST, {
            "actor": bob.actor, "set_id": published["set_id"], "revision": 1,
        })
        assert withdrawn["type"] == "sticker_set_withdraw_response", withdrawn["payload"]
        assert sticker["id"] in app.state.sticker_catalog.assets
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": sticker["id"]})[
            "type"] == "attachment_fetch_response"
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": sticker["id"]})[
            "payload"]["code"] == "unknown_attachment"
        assert sticker["id"] in {item["id"] for item in app.account_lifecycle_service.archive_metadata(alice.actor)[
            "sticker_library"]["assets"]}

    restored = ServerApplication(attachment_dir=attachment_dir, **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        reopened = alice.request(MessageType.QUICK_REPLY_GET_REQUEST, {"id": identifier})["payload"]
        assert reopened == reply
        assert alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, request)["payload"] == {"messages": [], "replayed": True}
        assert alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": identifier, "operation": "delete", "revision": 4,
        })["payload"]["deleted"]
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": sticker["id"]})[
            "payload"]["code"] == "unknown_attachment"
        # Catalogue mutation prunes the now-unreferenced template asset.
        restored.sticker_library.publish_set(bob.actor, "Cleanup pack", "cleanup_pack", [source["attachment_id"]])
        assert sticker["id"] not in restored.state.sticker_catalog.assets
        assert not attachment_dir or not (Path(attachment_dir) / f"{sticker['id']}.bin").exists()
        for copied in copies:
            body = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": copied["attachment_id"]})["payload"]
            assert base64.b64decode(body["content_b64"], validate=True) == WEBP
        # Account deletion must not retain an asset solely for the removed template owner.
        pack, = restored.sticker_library.query(alice.actor, set_id="cleanup_pack")["groups"]
        retained, = pack["items"]
        assert alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            **create, "id": "local:00000000-0000-4000-a000-000000000007", "sticker_id": retained["id"],
        })["type"] == "quick_reply_response"
        assert bob.request(MessageType.STICKER_SET_WITHDRAW_REQUEST, {
            "actor": bob.actor, "set_id": pack["id"], "revision": 1,
        })["type"] == "sticker_set_withdraw_response"
        assert retained["id"] in restored.state.sticker_catalog.assets
        deleted = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
        assert deleted["type"] == "account_delete_response", deleted["payload"]
        assert retained["id"] not in restored.state.sticker_catalog.assets
        assert not attachment_dir or not (Path(attachment_dir) / f"{retained['id']}.bin").exists()
    print("[ok ] canonical sticker templates, no hidden sends, batch bytes/rollback/replay, asset ACL/retention/reload and active automatic media templates")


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
        verify_sticker_templates(db_file=str(Path(directory) / "stickers.sqlite"))
        verify_sticker_templates(state_file=str(Path(directory) / "stickers.json"))
        verify_sticker_templates(
            attachment_dir=str(Path(directory) / "sticker-blobs"),
            db_file=str(Path(directory) / "sticker-blobs.sqlite"),
        )
        verify_durable_batches(db_file=str(Path(directory) / "durable.sqlite"))
        verify_durable_batches(state_file=str(Path(directory) / "durable.json"))
        verify(db_file=str(Path(directory) / "replies.sqlite"))
        print("[ok ] SQLite shortcut authorization, rich content, revision, rollback, rename and deletion")
        verify(state_file=str(Path(directory) / "replies.json"))
        print("[ok ] JSON shortcut authorization, rich content, revision, rollback, rename and deletion")
