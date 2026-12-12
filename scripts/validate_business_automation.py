"""Exercise stored Business automation and real deliveries over TCP."""
import base64
from collections.abc import Sequence
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import time
import threading
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_gif_library import GIF, action as gif_action, query as gif_query
from scripts.validate_recurring_schedule import VIDEO_BASE64
from scripts.validate_sticker_library import DOCUMENT, WEBP
from scripts.validate_quick_replies import reject_staged_feature_save
from scripts.validate_template_photo_uploads import PHOTO, upload_photo
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.services.business_automation import DAY_MS


def verify(**storage):
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    get = MessageType.BUSINESS_AUTOMATION_GET_REQUEST
    update = MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST
    shortcut = MessageType.QUICK_REPLY_UPDATE_REQUEST
    send = MessageType.MESSAGE_SEND
    target = {"conversation_id": "conv_alice_bob"}
    hello_id = "local:00000000-0000-4000-a000-000000000071"
    away_id = "local:00000000-0000-4000-a000-000000000072"
    formatting = {"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []}
    now = int(time.time() * 1000)
    app.state.conversations[target["conversation_id"]].messages.clear()
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as companion:
        alice.login("alice")
        bob.login("bob")
        companion.login("alice")
        greeting = {"kind": "greeting"}
        away = {"kind": "away"}
        initial = alice.request(get, greeting)["payload"]
        rule = {**initial["rule"], "enabled": True, "template_id": hello_id, "all_except": False,
                "include_users": ["u_bob"]}
        request = {**greeting, "revision": 0, "rule": rule}
        error(bob, update, request, "conversation_permission_denied")
        error(alice, update, request, "quick_reply_not_found")
        for identifier, name, content in ((hello_id, "hello", "Hello customer"), (away_id, "away", "Away today")):
            alice.request(shortcut, {"operation": "create", "id": identifier, "revision": 1, "name": name, "text": content,
                                     "formatting": formatting})
        error(alice, update, {**request, "rule": {**rule, "days": 2}}, "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("test disk failure")):
            error(alice, update, request, "unknown")
        assert alice.request(get, greeting)["payload"] == initial
        saved = alice.request(update, request)["payload"]
        assert saved["revision"] == 1 and saved["template_available"]
        assert companion.request(get, greeting)["payload"] == saved
        assert any(frame["type"] == "business_automation_changed" and frame["payload"] == saved for frame in companion.pending)
        error(companion, update, request, "business_automation_conflict")
        assert bob.request(get, greeting)["payload"]["rule"]["template_id"] == ""

        def transcripts():
            return list(app.state.conversations[target["conversation_id"]].messages)

        with patch.object(app.chat_service, "_now_ms", return_value=now):
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("test disk failure")):
                error(bob, send, {**target, "text": "Failed before commit"}, "unknown")
            assert transcripts() == []
            sent = bob.request(send, {**target, "text": "First question"})["payload"]
        rows = transcripts()
        assert [item["text"] for item in rows] == ["First question", "Hello customer"]
        assert rows[-1]["business_reply"] == "greeting"
        assert not any(frame["type"] == "message_deliver" for frame in bob.pending)
        assert alice.expect_delivery(sent["message_id"])["text"] == "First question"
        assert alice.expect_delivery(rows[-1]["message_id"])["text"] == "Hello customer"
        delivered = bob.expect_delivery(rows[-1]["message_id"])
        assert delivered["sender_user_id"] == "u_alice" and delivered["formatting"] == formatting

        with patch.object(app.chat_service, "_now_ms", return_value=now + 60_000):
            bob.request(send, {**target, "text": "Follow-up"})
        assert len(transcripts()) == 3
        away_initial = alice.request(get, away)["payload"]
        away_rule = {**away_initial["rule"], "enabled": True, "template_id": away_id,
                     "offline_only": True, "schedule": "custom", "from_ms": now + 120_000,
                     "until_ms": now + 3 * DAY_MS}
        away_request = {**away, "revision": 0, "rule": away_rule}
        error(alice, update, {**away_request, "rule": {**away_rule, "schedule": "outside_hours"}}, "invalid_input_payload")
        assert alice.request(update, away_request)["payload"]["revision"] == 1
        with patch.object(app.chat_service, "_now_ms", return_value=now + 180_000):
            bob.request(send, {**target, "text": "While the business is online"})
        assert len(transcripts()) == 4
        with patch.object(app.chat_service, "_is_online", return_value=False):
            with patch.object(app.chat_service, "_now_ms", return_value=now + 240_000):
                scheduled = bob.request(send, {**target, "text": "Scheduled question",
                                                "scheduled_at_ms": now + 300_000})["payload"]
                assert scheduled["scheduled"] and len(transcripts()) == 5
                bob.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
                            {**target, "message_id": scheduled["message_id"]})
                away_message = transcripts()[-1]
                assert away_message["business_reply"] == "away" and away_message["text"] == "Away today"
                assert alice.expect_delivery(away_message["message_id"])["text"] == "Away today"
                bob.request(send, {**target, "text": "Do not send a second away reply today"})
        assert len(transcripts()) == 7

    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, greeting)["payload"] == saved
        with patch.object(app.chat_service, "_is_online", return_value=False):
            with patch.object(app.chat_service, "_now_ms", return_value=now + 600_000):
                bob.request(send, {**target, "text": "Restart retains the away cooldown"})
                assert len(app.state.conversations[target["conversation_id"]].messages) == 8
            with patch.object(app.chat_service, "_now_ms", return_value=now + 2 * DAY_MS):
                bob.request(send, {**target, "text": "Allowed again tomorrow"})
                assert app.state.conversations[target["conversation_id"]].messages[-1]["business_reply"] == "away"
        alice.request(shortcut, {"operation": "delete", "id": away_id, "revision": 2})
        assert not alice.request(get, away)["payload"]["template_available"]
        assert app.account_lifecycle_service.delete("u_bob", password="bob_pw")
        after = alice.request(get, greeting)["payload"]
        assert after["revision"] == 2 and after["rule"]["include_users"] == []


def verify_configuration_snapshot(**storage: str) -> None:
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        identifier = "local:00000000-0000-4000-a000-000000000268"
        assert alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "operation": "create", "id": identifier, "revision": 1,
            "name": "snapshot_barrier", "text": "A durable configuration fixture",
        })["type"] == "quick_reply_response"
        initial = alice.request(MessageType.BUSINESS_AUTOMATION_GET_REQUEST, {"kind": "greeting"})["payload"]
        reject_staged_feature_save(app, alice, MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST, {
            "kind": "greeting", "revision": initial["revision"],
            "rule": {**initial["rule"], "enabled": True, "template_id": identifier},
        }, "business_automation")
        assert alice.request(MessageType.BUSINESS_AUTOMATION_GET_REQUEST, {"kind": "greeting"})["payload"] == initial
    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(MessageType.BUSINESS_AUTOMATION_GET_REQUEST, {"kind": "greeting"})["payload"] == initial


def assert_template_copy_bytes(app: ServerApplication, recipient: Peer, row: dict,
                               source: dict, expected: bytes) -> None:
    attachment = app.state.attachments[row["attachment_id"]]
    fetched = recipient.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": attachment.attachment_id})
    assert fetched["type"] == "attachment_fetch_response", fetched["payload"]
    assert attachment.attachment_id != source["id"] and attachment.conversation_id == row["conversation_id"]
    assert attachment.uploader_user_id == row["sender_user_id"] and row.get("document_media") == source.get("document_media")
    assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == expected


def assert_sticker_automatic_batch(app: ServerApplication, recipients: tuple[Peer, ...],
                                  incoming: dict, rows: list[dict], kind: str,
                                  sources: list[tuple[dict, bytes]],
                                  *, text: str = "Hello automatic stickers",
                                  media_templates: Sequence[tuple[dict, bytes]] = ()) -> None:
    owner = recipients[0]
    assert len(sources) == 3
    assert [row["text"] for row in rows] == [incoming["text"], text, "", "", "",
                                           *(message["text"] for message, _ in media_templates)]
    assert rows[0]["message_id"] == incoming["message_id"]
    assert all(row["business_reply"] == kind and row["sender_user_id"] == owner.actor for row in rows[1:])
    for recipient in recipients:
        if recipient.actor == owner.actor:
            assert recipient.expect_delivery(incoming["message_id"])["text"] == rows[0]["text"]
    for row in rows[1:]:
        for recipient in recipients:
            delivered = recipient.expect_delivery(row["message_id"])
            assert delivered["text"] == row["text"] and delivered["sender_user_id"] == owner.actor
            assert delivered["formatting"] == row["formatting"]
            if row.get("attachment_id"):
                assert delivered["attachment_id"] == row["attachment_id"]
                assert delivered.get("document_media") == row.get("document_media")
    for row, (sticker, expected) in zip(rows[2:5], sources, strict=True):
        assert_template_copy_bytes(app, recipients[-1], {**row, "conversation_id": incoming["conversation_id"]}, sticker, expected)
    for row, (message, expected) in zip(rows[5:], media_templates, strict=True):
        assert row["formatting"] == message["formatting"]
        assert_template_copy_bytes(app, recipients[-1], {**row, "conversation_id": incoming["conversation_id"]}, (message.get("gif") or message["photo"]), expected)


def verify_sticker_automation(*, attachment_dir: str | None = None,
                              include_gifs: bool = False, include_photos: bool = False, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    app.state.account_features["u_bob"] = {"premium": True}
    # A fresh customer conversation; publication uses the publisher's own Saved.
    target = "conv_alice_bob"
    app.state.conversations[target].messages.clear()
    identifier = "local:00000000-0000-4000-a000-000000000267"
    lost_text = "Customer request whose committed ACK is lost"
    drop_armed = threading.Event()
    committed_reply = threading.Event()
    dropped = []

    def configure(server: ThreadedControlPlaneServer) -> None:
        nonlocal dropped

        def matches(frame: dict) -> bool:
            match = (drop_armed.is_set() and frame.get("type") == "message_deliver"
                     and not frame.get("correlation_id", "").startswith("push_")
                     and frame["payload"]["text"] == lost_text)
            if match:
                committed_reply.set()
            return match

        dropped = drop_first_reply(server, matches, "message_id")
    fixtures = Path(__file__).resolve().parents[1] / "client/src/animation/tests/fixtures"
    bodies = [WEBP, (fixtures / "moving_square.tgs").read_bytes(), (fixtures / "transparent.webm").read_bytes()]
    with local_server(app, configure) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as companion:
        alice.login("alice")
        bob.login("bob")
        companion.login("alice")
        publisher_saved = open_chat(bob, bob.actor)["conversation_id"]
        originals = []
        for content, filename, mime_type, sticker_format in zip(bodies,
                ("automatic.webp", "moving_square.tgs", "transparent.webm"),
                ("image/webp", "application/x-tgsticker", "video/webm"),
                ("webp", "tgs", "webm"), strict=True):
            source = upload_document(bob, conversation_id=publisher_saved, filename=filename,
                mime_type=mime_type, contents=content, document={
                    **DOCUMENT, "duration_ms": 0 if sticker_format == "webp" else 1000,
                    "sticker": {**DOCUMENT["sticker"], "format": sticker_format},
                })
            originals.append(source["attachment_id"])
        published = bob.request(MessageType.STICKER_SET_PUBLISH_REQUEST, {
            "actor": bob.actor, "title": "Automatic sticker fixture", "short_name": "automatic_stickers",
            "attachment_ids": originals,
        })
        assert published["type"] == "sticker_set_publish_response", published["payload"]
        pack, = app.sticker_library.query(alice.actor, set_id=published["payload"]["set_id"])["groups"]
        stickers = pack["items"]
        formatting = {"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []}
        reply = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "operation": "create", "id": identifier, "revision": 1,
            "name": "hello", "text": "Hello automatic stickers", "formatting": formatting,
        })["payload"]
        for sticker in stickers:
            reply = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
                "operation": "append", "id": identifier, "revision": reply["revision"],
                "sticker_id": sticker["id"],
            })["payload"]
        media_templates = []
        saved_gif_sources = []
        original_gif_messages = []
        if include_gifs:
            own = open_chat(alice, alice.actor)["conversation_id"]
            for index, (contents, mime_type, dimensions) in enumerate((
                    (GIF, "image/gif", (1, 1)),
                    (base64.b64decode(VIDEO_BASE64, validate=True), "video/mp4", (64, 32)))):
                source = upload_document(alice, conversation_id=own,
                    filename="automatic-template-" + str(index) + (".gif" if index == 0 else ".mp4"),
                    mime_type=mime_type, contents=contents, document={"kind": "animation",
                        "width": dimensions[0], "height": dimensions[1], "duration_ms": 1000})
                original_gif_messages.append((own, source["message_id"]))
                saved_source = alice.request(MessageType.GIF_LIBRARY_UPDATE_REQUEST,
                    gif_action(alice, gif_query(alice), source["attachment_id"], True))
                assert saved_source["type"] == "gif_library_update_response", saved_source["payload"]
                saved_item = next(item for item in gif_query(alice)["items"]
                                  if item["filename"] == "automatic-template-" + str(index) + (".gif" if index == 0 else ".mp4"))
                saved_gif_sources.append(saved_item["id"])
                caption = "GIF automatic reply " + str(index)
                gif_formatting = {"spans": [{"offset": 0, "length": 3, "tags": "__"}], "blocks": []}
                appended = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
                    "operation": "append", "id": identifier, "revision": reply["revision"],
                    "gif_id": saved_item["id"], "text": caption, "formatting": gif_formatting,
                })
                assert appended["type"] == "quick_reply_response", appended["payload"]
                reply = appended["payload"]
                message = reply["messages"][-1]
                assert (message.get("gif") or message["photo"])["id"] != saved_item["id"]
                assert message["text"] == caption and message["formatting"] == gif_formatting
                media_templates.append((message, contents))
        if include_photos:
            reply = upload_photo(alice, {
                "operation": "append", "id": identifier, "revision": reply["revision"],
                "text": "Photo automatic caption",
                "formatting": {"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []},
            }, "photo.automatic.append", PHOTO)
            assert reply["messages"][-1]["photo"]["mime_type"] == "image/png"
            media_templates.append((reply["messages"][-1], PHOTO))
        all_bodies = [*bodies, *(contents for _, contents in media_templates)]
        automatic_count = 4 + len(media_templates)
        batch_count = automatic_count + 1
        attachment_count = 3 + len(media_templates)
        assert len(reply["messages"]) == automatic_count and not app.state.conversations[target].messages
        initial = alice.request(MessageType.BUSINESS_AUTOMATION_GET_REQUEST, {"kind": "greeting"})["payload"]
        rule = {**initial["rule"], "enabled": True, "template_id": identifier}
        enabled = alice.request(MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST, {
            "kind": "greeting", "revision": initial["revision"], "rule": rule,
        })
        assert enabled["type"] == "business_automation_response", (
            "Regular sticker automatic templates must be supported", enabled["payload"]
        )
        # An opposite-side Away rule makes accidental recursive automatic sends observable.
        counter_id = "local:00000000-0000-4000-a000-000000000269"
        assert bob.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "operation": "create", "id": counter_id, "revision": 1,
            "name": "counter_away", "text": "Automatic replies must not recurse",
        })["type"] == "quick_reply_response"
        counter = bob.request(MessageType.BUSINESS_AUTOMATION_GET_REQUEST, {"kind": "away"})["payload"]
        assert bob.request(MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST, {
            "kind": "away", "revision": counter["revision"],
            "rule": {**counter["rule"], "enabled": True, "template_id": counter_id},
        })["type"] == "business_automation_response"
        customer_request = {
            "conversation_id": target, "text": "Customer requests mixed stickers", "request_id": "267" + "0" * 29,
        }
        before_attachments = set(app.state.attachments)
        before_files = set(Path(attachment_dir).glob("*.bin")) if attachment_dir else set()

        def unchanged_after_failure() -> None:
            assert not app.state.conversations[target].messages
            assert set(app.state.attachments) == before_attachments
            assert (bob.actor, customer_request["request_id"]) not in app.state.message_send_receipts
            assert not attachment_dir or set(Path(attachment_dir).glob("*.bin")) == before_files
            for recipient in (alice, companion, bob):
                recipient.request(MessageType.SESSION_INFO_REQUEST, {})
                assert not any(frame["type"] == "message_deliver"
                    and frame["payload"]["conversation_id"] == target for frame in recipient.pending)

        staged = []

        def reject_auto_save() -> None:
            assert len(app.state.conversations[target].messages) == batch_count
            assert len(set(app.state.attachments) - before_attachments) == attachment_count
            staged.append(True)
            raise OSError("automatic batch save")

        with patch.object(app.state, "save_runtime_state", side_effect=reject_auto_save):
            error(bob, MessageType.MESSAGE_SEND, customer_request, "unknown")
        assert staged == [True], "The failed save did not reach the staged incoming/automatic batch"
        unchanged_after_failure()

        original_put = app.chat_service._attachment_store.put
        prepared = 0
        fail_after = 4 if include_gifs else 2

        def write_then_fail(attachment_id: str, contents: bytes) -> str:
            nonlocal prepared
            key = original_put(attachment_id, contents)
            prepared += 1
            if prepared == fail_after:
                raise OSError("automatic second blob written before failure")
            return key

        with patch.object(app.chat_service._attachment_store, "put", side_effect=write_then_fail):
            error(bob, MessageType.MESSAGE_SEND, customer_request, "unknown")
        assert prepared == fail_after
        unchanged_after_failure()

        asset = app.state.sticker_catalog.assets[stickers[0]["id"]]
        original_inline = asset.content_b64
        original_contents = app.sticker_library._blobs.get(asset.storage_key) if asset.storage_key else b""
        try:
            if asset.storage_key:
                app.sticker_library._blobs.put(asset.sticker_id, b"corrupt automatic source")
            else:
                asset.content_b64 = base64.b64encode(b"corrupt automatic source").decode("ascii")
            error(bob, MessageType.MESSAGE_SEND, customer_request, "unknown_attachment")
            unchanged_after_failure()
        finally:
            if asset.storage_key:
                app.sticker_library._blobs.put(asset.sticker_id, original_contents)
            else:
                asset.content_b64 = original_inline

        for message, _ in media_templates:
            identifier_gif = (message.get("gif") or message["photo"])["id"]
            asset = app.state.account_features[alice.actor]["quick_reply_media"][identifier_gif]
            original_inline = asset["content_b64"]
            original_contents = app.quick_reply_media._blobs.get(asset["storage_key"]) if asset["storage_key"] else b""
            try:
                if asset["storage_key"]:
                    app.quick_reply_media._blobs.put(identifier_gif, b"corrupt template GIF")
                else:
                    asset["content_b64"] = base64.b64encode(b"corrupt template GIF").decode("ascii")
                error(bob, MessageType.MESSAGE_SEND, customer_request, "unknown_attachment")
                unchanged_after_failure()
            finally:
                if asset["storage_key"]:
                    app.quick_reply_media._blobs.put(identifier_gif, original_contents)
                else:
                    asset["content_b64"] = original_inline

        # A catalogue writer owns sticker before waiting for the chat's account lock.
        # A reverse acquisition in the real automatic read would fail this bounded probe.
        catalogue_held = threading.Event()
        content_requested = threading.Event()
        original_fetch = app.sticker_library.fetch_template

        def observe_content(actor: str, attachment_id: str):
            content_requested.set()
            return original_fetch(actor, attachment_id)

        def withdraw_during_read() -> dict:
            with app.state.gif_libraries_lock, app.state.sticker_libraries_lock:
                catalogue_held.set()
                assert content_requested.wait(5), "The automatic template never requested its source"
                assert app.state.account_settings_lock.acquire(timeout=2), "Reverse chat/catalogue lock order"
                try:
                    withdrawn = app.sticker_library.withdraw_set(
                        bob.actor, published["payload"]["set_id"], published["payload"]["revision"],
                    )
                    for gif_id in saved_gif_sources:
                        library = app.gif_library.query(alice.actor)
                        assert app.gif_library.set_saved(alice.actor, library.scope,
                            library.revision, gif_id, False).changed
                    return withdrawn
                finally:
                    app.state.account_settings_lock.release()

        with (patch.object(app.sticker_library, "fetch_template", side_effect=observe_content),
              ThreadPoolExecutor(max_workers=1) as executor):
            withdrawing = executor.submit(withdraw_during_read)
            assert catalogue_held.wait(5)
            try:
                incoming = bob.request(MessageType.MESSAGE_SEND, customer_request)
            finally:
                content_requested.set()
            assert withdrawing.result(timeout=5)["removed"]
        assert incoming["type"] == "message_deliver", incoming["payload"]
        rows = app.state.conversations[target].messages
        sources = list(zip(stickers, bodies, strict=True))
        assert_sticker_automatic_batch(app, (alice, companion, bob), incoming["payload"], rows, "greeting", sources, media_templates=media_templates)
        assert len({row["attachment_id"] for row in rows[2:]}) == attachment_count
        assert set(app.state.attachments) - before_attachments == {row["attachment_id"] for row in rows[2:]}
        assert bob.request(MessageType.MESSAGE_SEND, customer_request)["payload"]["message_id"] == rows[0]["message_id"]
        assert len(app.state.conversations[target].messages) == batch_count
        for recipient in (alice, companion, bob):
            recipient.request(MessageType.SESSION_INFO_REQUEST, {})
            assert not any(frame["type"] == "message_deliver" and frame["payload"]["conversation_id"] == target
                for frame in recipient.pending), "A committed retry sent an extra incoming or automatic push"
        for sticker, expected in zip(stickers, bodies, strict=True):
            error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": sticker["id"]}, "unknown_attachment")
            source = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": sticker["id"]})
            assert source["type"] == "attachment_fetch_response"
            assert base64.b64decode(source["payload"]["content_b64"], validate=True) == expected
        for message, expected in media_templates:
            asset_id = (message.get("gif") or message["photo"])["id"]
            source = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": asset_id})
            assert source["type"] == "attachment_fetch_response"
            assert base64.b64decode(source["payload"]["content_b64"], validate=True) == expected
            error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": asset_id}, "unknown_attachment")
        if include_gifs:
            assert not gif_query(alice)["items"], "The concurrent real unsave did not remove source membership"
        for source_peer, message_id in original_gif_messages:
            assert alice.request(MessageType.MESSAGE_DELETE, {
                "conversation_id": source_peer, "message_id": message_id,
            })["type"] == "message_deleted"

        away = alice.request(MessageType.BUSINESS_AUTOMATION_GET_REQUEST, {"kind": "away"})["payload"]
        away_rule = {**away["rule"], "enabled": True, "template_id": identifier}
        saved_away = alice.request(MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST, {
            "kind": "away", "revision": away["revision"], "rule": away_rule,
        })
        assert saved_away["type"] == "business_automation_response" and saved_away["payload"]["revision"] == 1
        before_away = len(app.state.conversations[target].messages)
        lost_request = {"conversation_id": target, "text": lost_text, "request_id": "267" + "0" * 28 + "1"}
        priority_time = int(time.time() * 1000) + 8 * DAY_MS
        with (patch.object(app.chat_service, "_now_ms", return_value=priority_time),
              Peer(endpoint) as lost_customer, ThreadPoolExecutor(max_workers=1) as executor):
            lost_customer.login("bob")
            drop_armed.set()
            pending = executor.submit(lost_customer.request, MessageType.MESSAGE_SEND, lost_request)
            assert committed_reply.wait(5), "The real committed response was not intercepted"
            drop_armed.clear()
            retried = bob.request(MessageType.MESSAGE_SEND, lost_request)
            assert retried["type"] == "message_deliver", retried["payload"]
            try:
                pending.result(timeout=6)
            except TimeoutError:
                assert pending.done() and isinstance(pending.exception(), TimeoutError)
            else:
                raise AssertionError("The committed automatic reply ACK was not actually lost")
            assert dropped == [retried["payload"]["message_id"]]
            away_rows = app.state.conversations[target].messages[before_away:]
            assert_sticker_automatic_batch(app, (alice, companion, bob), retried["payload"], away_rows, "away", sources, media_templates=media_templates)
            lost_deliveries = [frame["payload"]["message_id"] for frame in lost_customer.pending
                              if frame["type"] == "message_deliver" and frame["payload"]["sender_user_id"] == alice.actor]
            assert lost_deliveries == [row["message_id"] for row in away_rows[1:]]
        assert len(app.state.conversations[target].messages) == before_away + batch_count
        assert len(set(app.state.attachments) - before_attachments) == 2 * attachment_count
        for recipient in (alice, companion, bob):
            recipient.request(MessageType.SESSION_INFO_REQUEST, {})
            assert not any(frame["type"] == "message_deliver" and frame["payload"]["sender_user_id"] == alice.actor
                and frame["payload"]["conversation_id"] == target for frame in recipient.pending)

        before_publication_failure = len(app.state.conversations[target].messages)
        customer_file = b"Customer attachment survives notification failure"
        with (patch.object(app.chat_service, "_now_ms", return_value=priority_time + 2 * DAY_MS),
              patch.object(app.chat_service, "_on_business_reply",
                           side_effect=ServiceError(ErrorCode.UNKNOWN, "Fixture publication unavailable"))):
            committed = bob.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
                "conversation_id": target, "filename": "publication.txt", "mime_type": "text/plain",
                "size_bytes": len(customer_file), "content_b64": base64.b64encode(customer_file).decode("ascii"),
            })
        committed_rows = app.state.conversations[target].messages[before_publication_failure:]
        assert len(committed_rows) == batch_count
        assert all(row["attachment_id"] in app.state.attachments for row in committed_rows if row.get("attachment_id")), (
            "A post-commit notification error discarded a durably referenced attachment"
        )
        assert committed["type"] == "message_deliver", "Notification failure changed a committed send into an error"
        assert committed["payload"]["message_id"] == committed_rows[0]["message_id"]
        for recipient in (alice, companion):
            recipient.expect_delivery(committed_rows[0]["message_id"])
        received = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {
            "attachment_id": committed_rows[0]["attachment_id"],
        })
        assert base64.b64decode(received["payload"]["content_b64"], validate=True) == customer_file
        recovered = bob.request(MessageType.CONVERSATION_SYNC, {
            "conversation_ids": [target], "history_limits": {target: 60},
        })
        synced, = recovered["payload"]["conversations"]
        assert [row["message_id"] for row in synced["messages"][-batch_count:]] == [row["message_id"] for row in committed_rows]
        media_sources = [*sources, *(((message.get("gif") or message["photo"]), contents) for message, contents in media_templates)]
        for row, (descriptor, expected) in zip(committed_rows[2:], media_sources, strict=True):
            assert_template_copy_bytes(app, bob, {**row, "conversation_id": target}, descriptor, expected)

        release_time = priority_time + 4 * DAY_MS
        before_scheduled = len(app.state.conversations[target].messages)
        scheduled_attachments = set(app.state.attachments)
        scheduled_files = set(Path(attachment_dir).glob("*.bin")) if attachment_dir else set()
        with patch.object(app.chat_service, "_now_ms", return_value=release_time):
            scheduled = bob.request(MessageType.MESSAGE_SEND, {
                "conversation_id": target, "text": "Scheduled customer requests mixed stickers",
                "scheduled_at_ms": release_time + 60_000,
            })
            assert scheduled["type"] == "message_deliver" and scheduled["payload"]["scheduled"]
            assert len(app.state.conversations[target].messages) == before_scheduled + 1
            assert set(app.state.attachments) == scheduled_attachments
            address = {"conversation_id": target, "message_id": scheduled["payload"]["message_id"]}
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("scheduled automatic save")):
                error(bob, MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST, address, "unknown")
            assert len(app.state.conversations[target].messages) == before_scheduled + 1
            assert app.state.conversations[target].messages[-1]["scheduled"]
            assert set(app.state.attachments) == scheduled_attachments
            assert not attachment_dir or set(Path(attachment_dir).glob("*.bin")) == scheduled_files
            queued = bob.request(MessageType.SCHEDULED_MESSAGES_LIST_REQUEST, {"conversation_id": target})
            assert [row["message_id"] for row in queued["payload"]["messages"]] == [address["message_id"]]
            for recipient in (alice, companion):
                recipient.request(MessageType.SESSION_INFO_REQUEST, {})
                assert not any(frame["type"] == "message_deliver" and frame["payload"]["message_id"] == address["message_id"]
                               for frame in recipient.pending), "A queued or failed release reached the customer history"
            released = bob.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST, address)
            assert released["type"] == "message_deliver" and not released["payload"]["scheduled"]
            bob.expect_delivery(address["message_id"])
            scheduled_rows = app.state.conversations[target].messages[before_scheduled:]
            assert_sticker_automatic_batch(app, (alice, companion, bob), released["payload"], scheduled_rows, "away", sources, media_templates=media_templates)
            assert not bob.request(MessageType.SCHEDULED_MESSAGES_LIST_REQUEST, {"conversation_id": target})["payload"]["messages"]
        durable_auto_ids = [row["message_id"] for row in scheduled_rows[1:]]
        durable_copy_ids = [row["attachment_id"] for row in scheduled_rows[2:]]

    # Object reload is separate from the replaced-process Core integration proof.
    restored = ServerApplication(attachment_dir=attachment_dir, **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        loaded = alice.request(MessageType.BUSINESS_AUTOMATION_GET_REQUEST, {"kind": "away"})["payload"]
        assert loaded == saved_away["payload"]
        with patch.object(restored.chat_service, "_now_ms", return_value=release_time + 120_000):
            before_follow_up = len(restored.state.conversations[target].messages)
            follow_up = bob.request(MessageType.MESSAGE_SEND, {
                "conversation_id": target, "text": "Reload preserves the media reply cooldown",
            })
            assert follow_up["type"] == "message_deliver"
            assert len(restored.state.conversations[target].messages) == before_follow_up + 1
            alice.expect_delivery(follow_up["payload"]["message_id"])
        assert [row["message_id"] for row in restored.state.conversations[target].messages[-automatic_count - 1:-1]] == durable_auto_ids
        current_template = alice.request(MessageType.QUICK_REPLY_GET_REQUEST, {"id": identifier})["payload"]
        changed_text = "Updated automatic sticker greeting"
        edited = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "operation": "edit", "id": identifier, "revision": current_template["revision"],
            "message_id": current_template["messages"][0]["id"], "text": changed_text,
            "formatting": formatting,
        })
        assert edited["type"] == "quick_reply_response" and edited["payload"]["revision"] == reply["revision"] + 1
        error(alice, MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "operation": "edit", "id": identifier, "revision": current_template["revision"],
            "message_id": current_template["messages"][0]["id"], "text": "Stale edit must not win",
        }, "quick_reply_conflict")
        with patch.object(restored.chat_service, "_now_ms", return_value=release_time + 2 * DAY_MS):
            before_edit = len(restored.state.conversations[target].messages)
            incoming = bob.request(MessageType.MESSAGE_SEND, {
                "conversation_id": target, "text": "Use the latest active template revision",
            })
            assert incoming["type"] == "message_deliver"
            assert_sticker_automatic_batch(restored, (alice, bob), incoming["payload"],
                restored.state.conversations[target].messages[before_edit:], "away", sources, text=changed_text, media_templates=media_templates)
        deleted = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "operation": "delete", "id": identifier, "revision": edited["payload"]["revision"],
        })
        assert deleted["type"] == "quick_reply_response" and deleted["payload"]["deleted"]
        assert not alice.request(MessageType.BUSINESS_AUTOMATION_GET_REQUEST, {"kind": "away"})["payload"]["template_available"]
        assert not restored.state.account_features[alice.actor].get("quick_reply_media")
        for message, _ in media_templates:
            error(alice, MessageType.ATTACHMENT_FETCH_REQUEST,
                  {"attachment_id": (message.get("gif") or message["photo"])["id"]}, "unknown_attachment")
        for attachment_id, expected in zip(durable_copy_ids, all_bodies, strict=True):
            received = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": attachment_id})
            assert received["type"] == "attachment_fetch_response", received["payload"]
            assert base64.b64decode(received["payload"]["content_b64"], validate=True) == expected
        with patch.object(restored.chat_service, "_now_ms", return_value=release_time + 4 * DAY_MS):
            before_deleted = len(restored.state.conversations[target].messages)
            assert bob.request(MessageType.MESSAGE_SEND, {
                "conversation_id": target, "text": "Deleted templates cannot send retained source media",
            })["type"] == "message_deliver"
            assert len(restored.state.conversations[target].messages) == before_deleted + 1


if __name__ == "__main__":
    with TemporaryDirectory(prefix="business-automation-") as tmp:
        verify(db_file=str(Path(tmp) / "automation.sqlite"))
        verify(state_file=str(Path(tmp) / "automation.json"))
        verify_configuration_snapshot(state_file=str(Path(tmp) / "automation-snapshot.json"))
        verify_configuration_snapshot(db_file=str(Path(tmp) / "automation-snapshot.sqlite"))
        verify_sticker_automation(state_file=str(Path(tmp) / "sticker-automation.json"))
        verify_sticker_automation(db_file=str(Path(tmp) / "sticker-automation.sqlite"))
        verify_sticker_automation(db_file=str(Path(tmp) / "sticker-automation-blobs.sqlite"),
                                  attachment_dir=str(Path(tmp) / "blobs"))
        verify_sticker_automation(state_file=str(Path(tmp) / "gif-automation.json"), include_gifs=True)
        verify_sticker_automation(db_file=str(Path(tmp) / "gif-automation.sqlite"), include_gifs=True)
        verify_sticker_automation(db_file=str(Path(tmp) / "gif-automation-blobs.sqlite"),
                                  attachment_dir=str(Path(tmp) / "gif-blobs"), include_gifs=True)
        verify_sticker_automation(state_file=str(Path(tmp) / "photo-automation.json"),
                                  include_gifs=True, include_photos=True)
        verify_sticker_automation(db_file=str(Path(tmp) / "photo-automation.sqlite"),
                                  include_gifs=True, include_photos=True)
        verify_sticker_automation(db_file=str(Path(tmp) / "photo-automation-blobs.sqlite"),
                                  attachment_dir=str(Path(tmp) / "photo-blobs"),
                                  include_gifs=True, include_photos=True)
    print("[ok] SQLite/JSON/blob Business text, sticker, GIF, GIFV and photo replies, atomic rollback, catalogue concurrency, lost ACK, notification failure, scheduled release and reload cooldown")
