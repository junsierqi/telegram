"""Validate account-owned rich shortcut templates over the real TCP service."""
from __future__ import annotations

import base64
import json
import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server, process_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_gif_library import GIF, action as gif_action, query as gif_query
from scripts.validate_recurring_schedule import VIDEO_BASE64
from scripts.validate_sticker_library import WEBP, upload_sticker
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType


def sticker_query(peer: Peer) -> dict:
    response = peer.request(MessageType.STICKER_CATALOG_REQUEST, {"actor": peer.actor})
    assert response["type"] == "sticker_catalog_response", response["payload"]
    return response["payload"]


def sticker_favorite_request(peer: Peer, page: dict, identifier: str, enabled: bool) -> dict:
    return {"actor": peer.actor, "scope": page["scope"], "revision": page["revision"],
            "id": identifier, "operation": "favorite", "enabled": enabled}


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


def verify_gif_templates(*, attachment_dir: str | None = None, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    identifier = "local:26800000-0000-4000-8000-000000000001"
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        source = upload_document(bob, conversation_id="conv_alice_bob", filename="template-source.gif",
            mime_type="image/gif", contents=GIF,
            document={"kind": "animation", "width": 1, "height": 1, "duration_ms": 0})
        saved = alice.request(MessageType.GIF_LIBRARY_UPDATE_REQUEST,
            gif_action(alice, gif_query(alice), source["attachment_id"], True))
        assert saved["type"] == "gif_library_update_response", saved["payload"]
        source_item, = gif_query(alice)["items"]
        before = {key: len(chat.messages) for key, chat in app.state.conversations.items()}
        create = {
            "id": identifier, "operation": "create", "revision": 1,
            "name": "gif_template", "text": "", "gif_id": source_item["id"],
            "gif": {"filename": "Caller metadata is not canonical"},
            "gif_content_b64": "Caller bytes are not authoritative",
        }
        denied = bob.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, create)
        assert denied["payload"]["code"] == "conversation_permission_denied"
        assert not app.state.account_features.get(bob.actor, {}).get("quick_reply_media")
        app.state.account_features[bob.actor] = {"premium": True}
        foreign = bob.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, create)
        assert foreign["payload"]["code"] == "unknown_attachment"
        assert not app.state.account_features[bob.actor].get("quick_replies")
        assert not app.state.account_features[bob.actor].get("quick_reply_media")
        before_files = set(Path(attachment_dir).glob("*.bin")) if attachment_dir else set()

        def unchanged_after_failure() -> None:
            assert not app.state.account_features[alice.actor].get("quick_replies")
            assert not app.state.account_features[alice.actor].get("quick_reply_media")
            assert {key: len(chat.messages) for key, chat in app.state.conversations.items()} == before
            assert not attachment_dir or set(Path(attachment_dir).glob("*.bin")) == before_files

        for invalid, code in (({"gif_id": None}, "invalid_input_payload"),
                              ({"gif_id": "saved_gif_missing"}, "unknown_attachment"),
                              ({"sticker_id": "sticker_asset_missing"}, "invalid_input_payload"),
                              ({"text": "x" * 1025}, "invalid_input_payload"),
                              ({"text": None}, "invalid_input_payload")):
            rejected = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {**create, **invalid})
            assert rejected["type"] == "error" and rejected["payload"]["code"] == code
            unchanged_after_failure()
        with patch("server.server.services.gif_library.MAX_GIF_BYTES", 1):
            rejected = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, create)
            assert rejected["type"] == "error" and rejected["payload"]["code"] == "invalid_attachment_payload"
        unchanged_after_failure()
        reject_staged_feature_save(app, alice, MessageType.QUICK_REPLY_UPDATE_REQUEST, create, "quick_reply_media")
        unchanged_after_failure()
        durable = ServerApplication(attachment_dir=attachment_dir, **storage)
        assert not durable.state.account_features[alice.actor].get("quick_replies")
        assert not durable.state.account_features[alice.actor].get("quick_reply_media")
        original_put = app.quick_reply_media._blobs.put
        written = []

        def write_then_fail(attachment_id: str, contents: bytes) -> str:
            original_put(attachment_id, contents)
            written.append(attachment_id)
            if attachment_dir:
                assert (Path(attachment_dir) / (attachment_id + ".bin")).is_file()
            raise OSError("Template media publication failed after the actual write")

        with patch.object(app.quick_reply_media._blobs, "put", side_effect=write_then_fail):
            rejected = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, create)
            assert rejected["type"] == "error" and rejected["payload"]["code"] == "unknown"
        assert len(written) == 1
        unchanged_after_failure()
        created = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, create)
        assert created["type"] == "quick_reply_response", (
            "A real canonical GIF must be saveable as a template", created["payload"],
        )
        reply = created["payload"]
        first, = reply["messages"]
        assert first["text"] == "" and first["gif"]["id"] == first["gif"]["attachment_id"]
        asset_id = first["gif"]["attachment_id"]
        assert asset_id not in (source_item["id"], source["attachment_id"])
        assert first["gif"]["document_media"] == source_item["document_media"]
        assert first["gif"]["filename"] == "template-source.gif"
        assert not {"content_b64", "storage_key", "gif_content_b64"} & first.keys()
        assert all(key not in json.dumps(reply) for key in ("content_b64", "storage_key"))
        assert gif_query(alice)["items"] == [source_item], "Saving a template changed Saved GIF membership"
        formatting = {"spans": [{"offset": 0, "length": 3, "tags": "**"}], "blocks": []}
        appended = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": identifier, "operation": "append", "revision": reply["revision"],
            "gif_id": asset_id, "text": "GIF caption", "formatting": formatting,
        })
        assert appended["type"] == "quick_reply_response", appended["payload"]
        reply = appended["payload"]
        assert len(reply["messages"]) == 2 and reply["messages"][1]["formatting"] == formatting
        assert reply["messages"][1]["gif"] == first["gif"]
        stale = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": identifier, "operation": "edit", "revision": reply["revision"] - 1,
            "message_id": first["id"], "gif_id": asset_id, "text": "Stale caption",
        })
        assert stale["payload"]["code"] == "quick_reply_conflict"
        assert alice.request(MessageType.QUICK_REPLY_GET_REQUEST, {"id": identifier})["payload"] == reply
        assert {key: len(chat.messages) for key, chat in app.state.conversations.items()} == before
        exported = alice.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})["payload"]["quick_reply_media"]
        exported_asset, = exported
        assert exported_asset["id"] == asset_id and exported_asset["document_media"] == first["gif"]["document_media"]
        assert exported_asset["sha256"] and not {"content_b64", "storage_key"} & exported_asset.keys()
        assert "quick_reply_media" not in bob.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})["payload"]
        archive = alice.request(MessageType.ACCOUNT_ARCHIVE_INDEX_REQUEST, {
            "after_chat_id": "", "include_chats": False, "sections": ["other"],
        })
        assert archive["type"] == "account_archive_index_response", archive["payload"]
        assert json.loads(archive["payload"]["metadata_json"])["quick_reply_media"] == exported
        removed = alice.request(MessageType.GIF_LIBRARY_UPDATE_REQUEST,
            gif_action(alice, gif_query(alice), source_item["id"], False))
        assert removed["type"] == "gif_library_update_response"
        assert bob.request(MessageType.MESSAGE_DELETE, {
            "conversation_id": "conv_alice_bob", "message_id": source["message_id"],
        })["type"] == "message_deleted"
        assert not gif_query(alice)["items"]
        fetched = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": asset_id})
        assert fetched["type"] == "attachment_fetch_response", fetched["payload"]
        assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == GIF
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": asset_id})["payload"]["code"] == "unknown_attachment"

    restored = ServerApplication(attachment_dir=attachment_dir, **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(MessageType.QUICK_REPLY_GET_REQUEST, {"id": identifier})["payload"] == reply
        before_send = len(restored.state.conversations["conv_alice_bob"].messages)
        request = {"conversation_id": "conv_alice_bob", "id": identifier,
                   "revision": reply["revision"], "send_key": "268" + "0" * 29}
        sent = alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, request)
        assert sent["type"] == "quick_reply_send_response", sent["payload"]
        rows = restored.state.conversations["conv_alice_bob"].messages[before_send:]
        assert [row["text"] for row in rows] == ["", "GIF caption"]
        assert rows[1]["formatting"] == formatting
        assert len({row["attachment_id"] for row in rows}) == 2
        for row in rows:
            assert row["document_media"] == first["gif"]["document_media"] and row["attachment_id"] != asset_id
            delivery = bob.expect_delivery(row["message_id"])
            assert delivery["attachment_id"] == row["attachment_id"] and delivery["document_media"] == row["document_media"]
        replayed = alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, request)
        assert replayed["type"] == "quick_reply_send_response" and replayed["payload"]["replayed"]
        assert len(restored.state.conversations["conv_alice_bob"].messages) == before_send + 2
        delete = {
            "id": identifier, "operation": "delete", "revision": reply["revision"],
        }
        reject_staged_feature_save(restored, alice, MessageType.QUICK_REPLY_UPDATE_REQUEST, delete, "quick_reply_media")
        assert alice.request(MessageType.QUICK_REPLY_GET_REQUEST, {"id": identifier})["payload"] == reply
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": asset_id})["type"] == "attachment_fetch_response"
        deleted = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, delete)
        assert deleted["type"] == "quick_reply_response" and deleted["payload"]["deleted"]
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": asset_id})["payload"]["code"] == "unknown_attachment"
        assert not restored.state.account_features[alice.actor].get("quick_reply_media")
        if attachment_dir:
            assert not (Path(attachment_dir) / (asset_id + ".bin")).exists()
        for row in rows:
            fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": row["attachment_id"]})
            assert fetched["type"] == "attachment_fetch_response", fetched["payload"]
            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == GIF
    print("[ok ] real GIF templates/captions, private source lifetime, reload, replay and recipient copies")


def verify_gif_capacity_and_lifecycle(*, attachment_dir: str | None = None, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    identifier = "local:26800000-0000-4000-8000-000000000002"
    update = MessageType.QUICK_REPLY_UPDATE_REQUEST
    video = base64.b64decode(VIDEO_BASE64, validate=True)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        source = upload_document(alice, conversation_id="conv_alice_bob", filename="template-gifv.mp4",
            mime_type="video/mp4", contents=video,
            document={"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000})
        created = alice.request(update, {
            "id": identifier, "operation": "create", "revision": 1,
            "name": "gif_capacity", "gif_id": source["attachment_id"], "text": "GIFV caption",
        })
        assert created["type"] == "quick_reply_response", created["payload"]
        reply = created["payload"]
        asset = reply["messages"][0]["gif"]
        message_id = reply["messages"][0]["id"]
        for caption in ("", "Edited GIFV caption"):
            edited = alice.request(update, {
                "id": identifier, "operation": "edit", "revision": reply["revision"],
                "message_id": message_id, "gif_id": asset["id"], "text": caption,
            })
            assert edited["type"] == "quick_reply_response", edited["payload"]
            reply = edited["payload"]
            assert reply["messages"][0]["gif"] == asset and reply["messages"][0]["text"] == caption
        for count in range(1, 20):
            request = {"id": identifier, "operation": "append", "revision": reply["revision"],
                       "text": "" if count % 2 else f"Mixed text {count}"}
            if count % 2:
                request["gif_id"] = asset["id"]
            appended = alice.request(update, request)
            assert appended["type"] == "quick_reply_response", appended["payload"]
            reply = appended["payload"]
        before = deepcopy(app.state.account_features[alice.actor])
        before_files = set(Path(attachment_dir).glob("*.bin")) if attachment_dir else set()
        rejected = alice.request(update, {
            "id": identifier, "operation": "append", "revision": reply["revision"],
            "gif_id": source["attachment_id"], "text": "",
        })
        assert rejected["payload"]["code"] == "invalid_input_payload"
        assert app.state.account_features[alice.actor] == before
        assert not attachment_dir or set(Path(attachment_dir).glob("*.bin")) == before_files
        assert alice.request(MessageType.MESSAGE_DELETE, {
            "conversation_id": "conv_alice_bob", "message_id": source["message_id"],
        })["type"] == "message_deleted"
        assert not gif_query(alice)["items"]
        before_count = len(app.state.conversations["conv_alice_bob"].messages)
        sent = alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, {
            "conversation_id": "conv_alice_bob", "id": identifier,
            "revision": reply["revision"], "send_key": "268" + "2" * 29,
        })
        assert sent["type"] == "quick_reply_send_response", sent["payload"]
        rows = app.state.conversations["conv_alice_bob"].messages[before_count:]
        assert len(rows) == 20 and [row["text"] for row in rows] == [item["text"] for item in reply["messages"]]
        for item, row in zip(reply["messages"], rows, strict=True):
            if "gif" not in item:
                assert not row.get("attachment_id")
                continue
            fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": row["attachment_id"]})
            assert fetched["type"] == "attachment_fetch_response", fetched["payload"]
            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == video
            assert row["document_media"] == asset["document_media"] and row["attachment_id"] != asset["id"]

        # Account removal stages a separate state object. Fail its real save before publication.
        private = deepcopy(app.state.account_features[alice.actor]["quick_reply_media"])
        files_before_delete = set(Path(attachment_dir).glob("*.bin")) if attachment_dir else set()
        delete = {"password": "alice_pw", "two_fa_code": ""}
        with patch("server.server.state.InMemoryState.save_runtime_state", side_effect=OSError("account save")):
            failed = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, delete)
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert app.state.account_features[alice.actor]["quick_reply_media"] == private
        assert alice.request(MessageType.QUICK_REPLY_GET_REQUEST, {"id": identifier})["payload"] == reply
        assert not attachment_dir or set(Path(attachment_dir).glob("*.bin")) == files_before_delete
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                             {"attachment_id": asset["id"]})["type"] == "attachment_fetch_response"
        deleted = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, delete)
        assert deleted["type"] == "account_delete_response", deleted["payload"]
        assert alice.actor not in app.state.account_features
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                           {"attachment_id": asset["id"]})["payload"]["code"] == "unknown_attachment"
        if attachment_dir:
            assert all(not (Path(attachment_dir) / record["storage_key"]).exists()
                       for record in private.values())
    restored = ServerApplication(attachment_dir=attachment_dir, **storage)
    assert "u_alice" not in restored.state.account_features
    print("[ok ] real GIFV captions, twenty-message mixed batch, source deletion and account rollback/cleanup")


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
        favorite_page = sticker_query(alice)
        favorite_request = sticker_favorite_request(alice, favorite_page, sticker["id"], True)
        error(bob, MessageType.STICKER_LIBRARY_UPDATE_REQUEST,
              sticker_favorite_request(bob, sticker_query(bob), sticker["id"], True), "unknown_attachment")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("declared favorite write fault")):
            error(alice, MessageType.STICKER_LIBRARY_UPDATE_REQUEST, favorite_request, "unknown")
        assert sticker_query(alice) == favorite_page
        favored = alice.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST, favorite_request)
        assert favored["type"] == "sticker_library_update_response" and favored["payload"]["changed"]
        current_favorites = sticker_query(alice)
        repeated = alice.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST,
            sticker_favorite_request(alice, current_favorites, sticker["id"], True))
        assert repeated["type"] == "sticker_library_update_response" and not repeated["payload"]["changed"]
        assert sticker_query(alice) == current_favorites
        error(alice, MessageType.STICKER_LIBRARY_UPDATE_REQUEST, favorite_request, "sticker_library_conflict")
        assert alice.request(MessageType.QUICK_REPLY_GET_REQUEST, {"id": identifier})["payload"] == reply
        unfavored = alice.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST,
            sticker_favorite_request(alice, current_favorites, sticker["id"], False))
        assert unfavored["type"] == "sticker_library_update_response" and unfavored["payload"]["changed"]
        assert sticker_query(alice)["groups"] == favorite_page["groups"]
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


def verify_sticker_favorite_process_restart() -> None:
    with tempfile.TemporaryDirectory(prefix="template-sticker-favorite-process-") as temporary:
        directory = Path(temporary)
        with process_server(directory, premium_users=("u_alice",)) as (endpoint, old_pid):
            with Peer(endpoint) as alice, Peer(endpoint) as bob:
                alice.login("alice")
                bob.login("bob")
                source = upload_sticker(bob, filename="favorite-process.webp")
                published = bob.request(MessageType.STICKER_SET_PUBLISH_REQUEST, {
                    "actor": bob.actor, "title": "Favorite process pack", "short_name": "favorite_process_pack",
                    "attachment_ids": [source["attachment_id"]],
                })
                assert published["type"] == "sticker_set_publish_response", published["payload"]
                page = alice.request(MessageType.STICKER_CATALOG_REQUEST, {
                    "actor": alice.actor, "set_id": published["payload"]["set_id"],
                })["payload"]
                item, = page["groups"][0]["items"]
                created = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
                    "id": "local:27800000-0000-4000-8000-000000000001", "operation": "create",
                    "revision": 1, "name": "favorite_process", "text": "", "sticker_id": item["id"],
                })
                assert created["type"] == "quick_reply_response", created["payload"]
                reply = created["payload"]
                withdrawn = bob.request(MessageType.STICKER_SET_WITHDRAW_REQUEST, {
                    "actor": bob.actor, "set_id": published["payload"]["set_id"], "revision": 1,
                })
                assert withdrawn["type"] == "sticker_set_withdraw_response", withdrawn["payload"]
                saved = alice.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST,
                    sticker_favorite_request(alice, sticker_query(alice), item["id"], True))
                assert saved["type"] == "sticker_library_update_response" and saved["payload"]["changed"]
                removed = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
                    "id": reply["id"], "operation": "delete", "revision": reply["revision"],
                })
                assert removed["type"] == "quick_reply_response" and removed["payload"]["deleted"]
                retained = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": item["id"]})
                assert retained["type"] == "attachment_fetch_response"
                assert base64.b64decode(retained["payload"]["content_b64"], validate=True) == WEBP
                error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": item["id"]}, "unknown_attachment")
        assert (directory / "blobs" / f"{item['id']}.bin").is_file()
        with process_server(directory) as (endpoint, new_pid):
            assert new_pid != old_pid
            with Peer(endpoint) as alice, Peer(endpoint) as bob:
                alice.login("alice")
                bob.login("bob")
                page = sticker_query(alice)
                favorites, = [group for group in page["groups"] if group["kind"] == "favorites"]
                kept, = favorites["items"]
                assert kept["id"] == item["id"] and kept["favorite"]
                retained = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": item["id"]})
                assert retained["type"] == "attachment_fetch_response"
                assert base64.b64decode(retained["payload"]["content_b64"], validate=True) == WEBP
                error(bob, MessageType.STICKER_LIBRARY_UPDATE_REQUEST,
                      sticker_favorite_request(bob, sticker_query(bob), item["id"], True), "unknown_attachment")
                removed = alice.request(MessageType.STICKER_LIBRARY_UPDATE_REQUEST,
                    sticker_favorite_request(alice, page, item["id"], False))
                assert removed["type"] == "sticker_library_update_response" and removed["payload"]["changed"]
                error(alice, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": item["id"]}, "unknown_attachment")
                error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": item["id"]}, "unknown_attachment")
                assert not (directory / "blobs" / f"{item['id']}.bin").exists()
        print(f"[ok ] template-owned sticker favorite retained bytes after template deletion and actual service PID {old_pid}->{new_pid}; last reference removed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-quick-replies-") as directory:
        verify_gif_templates(state_file=str(Path(directory) / "gifs.json"))
        verify_gif_templates(db_file=str(Path(directory) / "gifs.sqlite"))
        verify_gif_templates(attachment_dir=str(Path(directory) / "gif-blobs"),
                             db_file=str(Path(directory) / "gif-blobs.sqlite"))
        verify_gif_capacity_and_lifecycle(state_file=str(Path(directory) / "gif-capacity.json"))
        verify_gif_capacity_and_lifecycle(db_file=str(Path(directory) / "gif-capacity.sqlite"))
        verify_gif_capacity_and_lifecycle(attachment_dir=str(Path(directory) / "gif-capacity-blobs"),
                                         db_file=str(Path(directory) / "gif-capacity-blobs.sqlite"))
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
    verify_sticker_favorite_process_restart()
