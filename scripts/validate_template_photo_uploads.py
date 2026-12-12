"""Exercise private shortcut-photo uploads against real TCP/persistence paths."""
from __future__ import annotations

import base64
from copy import deepcopy
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import struct
import threading
from unittest.mock import patch
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_attachment_send_once import (
    complete as complete_chat_upload, prepare as prepare_chat_upload, send_upload_chunks,
)
from scripts.validate_quick_replies import reject_staged_feature_save
from scripts.validate_stories import png
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.quick_reply_media import MAX_PHOTO_BYTES
from server.server.services import attachment_uploads as upload_policy


PHOTO = png()
CAPTION = "Photo caption"
FORMATTING = {"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []}


def photo_upload_payload(mutation: dict, request_id: str, contents: bytes = PHOTO,
                         filename: str = "template-photo.png", **overrides) -> dict:
    return {
        **mutation, "filename": filename, "mime_type": "image/png",
        "total_size_bytes": len(contents), "request_id": request_id, **overrides,
    }


def prepare_photo(peer: Peer, mutation: dict, request_id: str, contents: bytes = PHOTO,
                  filename: str = "template-photo.png") -> str:
    initialized = peer.request(MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST,
                               photo_upload_payload(mutation, request_id, contents, filename))
    assert initialized["type"] == "attachment_upload_init_response", initialized["payload"]
    upload_id = initialized["payload"]["upload_id"]
    assert initialized["payload"]["request_id"] == request_id
    send_upload_chunks(peer, upload_id, request_id, contents,
                       min(64 * 1024, initialized["payload"]["chunk_size"]))
    return upload_id


def complete_photo(peer: Peer, upload_id: str, request_id: str) -> dict:
    return peer.request(MessageType.QUICK_REPLY_PHOTO_UPLOAD_COMPLETE_REQUEST, {
        "upload_id": upload_id, "request_id": request_id,
    })


def upload_photo(peer: Peer, mutation: dict, request_id: str, contents: bytes = PHOTO,
                 filename: str = "template-photo.png") -> dict:
    upload_id = prepare_photo(peer, mutation, request_id, contents, filename)
    completed = complete_photo(peer, upload_id, request_id)
    assert completed["type"] == "quick_reply_response", completed["payload"]
    assert completed["payload"]["upload_request_id"] == request_id
    return completed["payload"]


def verify_rejections_and_rollback(app: ServerApplication, alice: Peer, bob: Peer,
                                   mutation: dict, key: str, attachment_dir: str | None) -> None:
    features = deepcopy(app.state.account_features[alice.actor])
    rows = {chat_id: len(chat.messages) for chat_id, chat in app.state.conversations.items()}
    attachments = set(app.state.attachments)
    files = set(Path(attachment_dir).glob("*.bin")) if attachment_dir else set()

    def unchanged() -> None:
        assert app.state.account_features[alice.actor] == features
        assert {chat_id: len(chat.messages) for chat_id, chat in app.state.conversations.items()} == rows
        assert set(app.state.attachments) == attachments
        assert not app.attachment_uploads.sessions
        assert not attachment_dir or set(Path(attachment_dir).glob("*.bin")) == files

    for invalid, code in (
        ({"filename": None}, "invalid_attachment_payload"),
        ({"filename": ""}, "invalid_attachment_payload"),
        ({"filename": "../photo.png"}, "invalid_attachment_payload"),
        ({"filename": "bad\0photo.png"}, "invalid_attachment_payload"),
        ({"mime_type": "image/jpeg"}, "invalid_attachment_payload"),
        ({"total_size_bytes": True}, "invalid_attachment_payload"),
        ({"total_size_bytes": 0}, "invalid_attachment_payload"),
        ({"total_size_bytes": MAX_PHOTO_BYTES + 1}, "upload_too_large"),
        ({"request_id": ""}, "invalid_input_payload"),
        ({"request_id": "invalid/key"}, "invalid_input_payload"),
        ({"request_id": None}, "invalid_input_payload"),
        ({"operation": "edit"}, "invalid_input_payload"),
        ({"photo_id": "untrusted"}, "invalid_input_payload"),
        ({"gif_id": "untrusted"}, "invalid_input_payload"),
        ({"text": None}, "invalid_input_payload"),
        ({"text": "x" * 1025}, "invalid_input_payload"),
        ({"formatting": {"spans": [{"offset": 0, "length": 99, "tags": "**"}]}}, "invalid_input_payload"),
        ({"revision": True}, "invalid_input_payload"),
        ({"revision": 0}, "quick_reply_conflict"),
    ):
        response = alice.request(MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST,
            {**photo_upload_payload(mutation, key), **invalid})
        assert response["type"] == "error" and response["payload"]["code"] == code, response
        unchanged()
    denied = bob.request(MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST, photo_upload_payload(mutation, key))
    assert denied["payload"]["code"] == "conversation_permission_denied"
    unchanged()
    for contents in (b"not an image", PHOTO[:16], PHOTO[:-12]):
        upload_id = prepare_photo(alice, mutation, key, contents)
        rejected = complete_photo(alice, upload_id, key)
        assert rejected["payload"]["code"] == "invalid_attachment_payload", rejected
        unchanged()
    upload_id = prepare_photo(alice, mutation, key)
    reject_staged_feature_save(app, alice, MessageType.QUICK_REPLY_PHOTO_UPLOAD_COMPLETE_REQUEST,
        {"upload_id": upload_id, "request_id": key}, "quick_reply_media")
    unchanged()
    original_put = app.quick_reply_media._blobs.put
    written = []

    def fail_after_write(identifier: str, contents: bytes) -> str:
        original_put(identifier, contents)
        written.append(identifier)
        if attachment_dir:
            assert (Path(attachment_dir) / (identifier + ".bin")).is_file()
        raise OSError("Photo publication failed after actual blob write")

    upload_id = prepare_photo(alice, mutation, key)
    with patch.object(app.quick_reply_media._blobs, "put", side_effect=fail_after_write):
        failed = complete_photo(alice, upload_id, key)
    assert failed["payload"]["code"] == "unknown" and len(written) == 1
    unchanged()


def verify_shared_sessions(**storage: str) -> None:
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    app.state.account_features["u_bob"] = {"premium": True}
    mutation = {"id": "local:26900000-0000-4000-8000-000000000002", "operation": "create",
                "revision": 1, "name": "shared_photo_pool", "text": ""}
    clock = [100.0]
    with (local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob,
          patch.object(app.attachment_uploads, "now_seconds", side_effect=lambda: clock[0])):
        alice.login("alice")
        bob.login("bob")
        durable_mutation = {**mutation, "id": "local:26900000-0000-4000-8000-000000000008",
                            "name": "photo_account_cleanup"}
        alice_asset = upload_photo(alice, durable_mutation, "alice-durable-delete")["messages"][0]["photo"]
        bob_asset = upload_photo(bob, durable_mutation, "bob-durable-keep")["messages"][0]["photo"]
        before = {identifier: len(chat.messages) for identifier, chat in app.state.conversations.items()}
        pending = []
        for index in range(upload_policy.MAX_ACTIVE_UPLOADS_PER_USER):
            key = f"photo-pool-{index}"
            identifier = (prepare_photo(alice, mutation, key) if index % 2 == 0
                          else prepare_chat_upload(alice, key))
            pending.append((identifier, key))
        assert len(app.attachment_uploads.sessions) == upload_policy.MAX_ACTIVE_UPLOADS_PER_USER
        full = alice.request(MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST,
                              photo_upload_payload(mutation, "photo-pool-full"))
        assert full["payload"]["code"] == "upload_limit_reached"
        photo_id, photo_key = pending[0]
        chat_id, chat_key = pending[1]
        last_activity = app.attachment_uploads.sessions[photo_id].last_activity_seconds
        for response in (
            complete_chat_upload(alice, photo_id, photo_key),
            complete_photo(alice, chat_id, chat_key),
            complete_photo(bob, photo_id, photo_key),
            complete_photo(alice, photo_id, "another-key"),
        ):
            assert response["type"] == "error" and response["payload"]["code"] == "unknown_upload"
        assert len(app.attachment_uploads.sessions) == len(pending)
        assert app.attachment_uploads.sessions[photo_id].last_activity_seconds == last_activity
        clock[0] += upload_policy.UPLOAD_IDLE_TIMEOUT_SECONDS
        assert complete_photo(bob, photo_id, photo_key)["payload"]["code"] == "unknown_upload"
        assert photo_id in app.attachment_uploads.sessions, "A foreign caller retired an expired owner buffer"
        assert complete_photo(alice, photo_id, photo_key)["payload"]["code"] == "unknown_upload"
        assert photo_id not in app.attachment_uploads.sessions
        current = prepare_chat_upload(alice, "normal-after-expiry")
        assert set(app.attachment_uploads.sessions) == {current}
        with patch.object(upload_policy, "MAX_ACTIVE_UPLOADS_TOTAL", 1):
            full = bob.request(MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST,
                                photo_upload_payload(mutation, "other-owner-global-limit"))
            assert full["payload"]["code"] == "upload_limit_reached"
        assert complete_chat_upload(alice, current, "normal-after-expiry")["type"] == "message_deliver"
        assert len(app.state.conversations["conv_alice_bob"].messages) == before["conv_alice_bob"] + 1
        alice_photo = prepare_photo(alice, mutation, "alice-delete-photo")
        alice_chat = prepare_chat_upload(alice, "alice-delete-chat")
        bob_photo = prepare_photo(bob, mutation, "bob-keep-photo")
        identifiers = {alice_photo, alice_chat, bob_photo}
        assert set(app.attachment_uploads.sessions) == identifiers
        with patch("server.server.state.InMemoryState.save_runtime_state", side_effect=OSError("account save")):
            failed = alice.request(MessageType.ACCOUNT_DELETE_REQUEST,
                                   {"password": "alice_pw", "two_fa_code": ""})
        assert failed["payload"]["code"] == "unknown"
        assert set(app.attachment_uploads.sessions) == identifiers
        retained = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": alice_asset["id"]})
        assert retained["type"] == "attachment_fetch_response"
        assert base64.b64decode(retained["payload"]["content_b64"], validate=True) == PHOTO
        if storage.get("attachment_dir"):
            assert (Path(storage["attachment_dir"]) / (alice_asset["id"] + ".bin")).is_file()
        removed = alice.request(MessageType.ACCOUNT_DELETE_REQUEST,
                                {"password": "alice_pw", "two_fa_code": ""})
        assert removed["type"] == "account_delete_response", removed["payload"]
        assert set(app.attachment_uploads.sessions) == {bob_photo}
        assert alice.actor not in app.state.account_features
        if storage.get("attachment_dir"):
            assert not (Path(storage["attachment_dir"]) / (alice_asset["id"] + ".bin")).exists()
        retained = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": bob_asset["id"]})
        assert retained["type"] == "attachment_fetch_response"
        assert base64.b64decode(retained["payload"]["content_b64"], validate=True) == PHOTO
        assert complete_photo(bob, bob_photo, "bob-keep-photo")["type"] == "quick_reply_response"
        assert not app.attachment_uploads.sessions
    print("[ok ] shared photo/chat quota, purpose/key ownership, real expiry and atomic account buffer cleanup")


def verify_completing_quota(**storage: str) -> None:
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    app.state.account_features["u_bob"] = {"premium": True}
    mutation = {"id": "local:26900000-0000-4000-8000-000000000004", "operation": "create",
                "revision": 1, "name": "completing_photo", "text": ""}
    entered = threading.Event()
    release = threading.Event()
    original_complete = app.quick_replies.complete_photo_upload

    def held_complete(*args, **kwargs):
        entered.set()
        assert release.wait(5), "The held actual photo commit was not released"
        return original_complete(*args, **kwargs)

    clock = [100.0]
    with (local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as companion,
          Peer(endpoint) as bob, ThreadPoolExecutor(max_workers=1) as executor,
          patch.object(app.attachment_uploads, "now_seconds", side_effect=lambda: clock[0])):
        alice.login("alice")
        companion.login("alice")
        bob.login("bob")
        key = "photo.held.commit"
        identifier = prepare_photo(alice, mutation, key)
        with (patch.object(app.quick_replies, "complete_photo_upload", side_effect=held_complete),
              patch.object(upload_policy, "MAX_ACTIVE_UPLOADS_TOTAL", 1)):
            future = executor.submit(complete_photo, alice, identifier, key)
            try:
                assert entered.wait(5), "The actual photo completion did not claim its buffer"
                assert app.attachment_uploads.sessions[identifier].completing
                clock[0] += upload_policy.UPLOAD_IDLE_TIMEOUT_SECONDS + 1
                denied = bob.request(MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST,
                    photo_upload_payload(mutation, "photo.while.completing"))
                assert denied["payload"]["code"] == "upload_limit_reached"
                assert complete_photo(companion, identifier, key)["payload"]["code"] == "unknown_upload"
                assert identifier in app.attachment_uploads.sessions
            finally:
                release.set()
            completed = future.result(timeout=5)
            assert completed["type"] == "quick_reply_response", completed
            assert not app.attachment_uploads.sessions
    print("[ok ] actual completing photo retains shared quota across expiry and crossed completion")


def verify(*, attachment_dir: str | None = None, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    identifier = "local:26900000-0000-4000-8000-000000000001"
    key = "269" + "1" * 29
    mutation = {"id": identifier, "operation": "create", "revision": 1,
                "name": "photo_template", "text": CAPTION, "formatting": FORMATTING}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        verify_rejections_and_rollback(app, alice, bob, mutation, key, attachment_dir)
        before_rows = {chat_id: len(chat.messages) for chat_id, chat in app.state.conversations.items()}
        before_attachments = set(app.state.attachments)
        before_libraries = dict(app.state.gif_libraries)
        reply = upload_photo(alice, mutation, key)
        assert reply["revision"] == 2 and not reply["replayed"] and len(reply["messages"]) == 1
        message, = reply["messages"]
        photo = message["photo"]
        asset_id = photo["attachment_id"]
        assert photo == {"id": asset_id, "attachment_id": asset_id, "filename": "template-photo.png",
                         "mime_type": "image/png", "size_bytes": len(PHOTO), "width": 1, "height": 1,
                         "sha256": hashlib.sha256(PHOTO).hexdigest()}
        assert message["text"] == CAPTION and message["formatting"] == FORMATTING
        assert reply["uploaded_photo_id"] == asset_id
        assert not any(name in json.dumps(reply) for name in ("content_b64", "storage_key", "fingerprint"))
        assert {chat_id: len(chat.messages) for chat_id, chat in app.state.conversations.items()} == before_rows
        assert set(app.state.attachments) == before_attachments and app.state.gif_libraries == before_libraries
        fetched = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": asset_id})
        assert fetched["type"] == "attachment_fetch_response", fetched["payload"]
        assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == PHOTO
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                           {"attachment_id": asset_id})["payload"]["code"] == "unknown_attachment"
        replayed = upload_photo(alice, mutation, key)
        assert replayed == {**reply, "replayed": True}
        assert len(app.state.account_features[alice.actor]["quick_reply_media"]) == 1
        unchanged_features = deepcopy(app.state.account_features[alice.actor])
        mismatched = prepare_photo(alice, {**mutation, "text": "Other caption"}, key)
        conflict = complete_photo(alice, mismatched, key)
        assert conflict["payload"]["code"] == "quick_reply_conflict"
        assert app.state.account_features[alice.actor] == unchanged_features
        wrong_kind = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": identifier, "operation": "append", "revision": reply["revision"],
            "text": "", "gif_id": asset_id,
        })
        assert wrong_kind["payload"]["code"] == "unknown_attachment"
        assert app.state.account_features[alice.actor] == unchanged_features
        appended = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": identifier, "operation": "append", "revision": reply["revision"],
            "text": "Second photo", "photo_id": asset_id,
        })
        assert appended["type"] == "quick_reply_response", appended["payload"]
        reply = appended["payload"]
        assert len(reply["messages"]) == 2 and reply["messages"][1]["photo"] == photo
        export = alice.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})["payload"]
        assert "quick_reply_upload_receipts" not in json.dumps(export)
        exported = export["quick_reply_media"]
        exported_photo, = exported
        assert exported_photo["kind"] == "photo" and exported_photo["sha256"] == photo["sha256"]
        assert not {"content_b64", "storage_key"} & exported_photo.keys()
        assert "quick_reply_upload_receipts" not in json.dumps(exported)

    restored = ServerApplication(attachment_dir=attachment_dir, **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        replayed = upload_photo(alice, mutation, key)
        assert replayed["replayed"] and replayed["revision"] == reply["revision"]
        assert replayed["messages"] == reply["messages"] and replayed["uploaded_photo_id"] == asset_id
        before_send = len(restored.state.conversations["conv_alice_bob"].messages)
        sent = alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, {
            "conversation_id": "conv_alice_bob", "id": identifier,
            "revision": reply["revision"], "send_key": "269" + "2" * 29,
        })
        assert sent["type"] == "quick_reply_send_response", sent["payload"]
        rows = restored.state.conversations["conv_alice_bob"].messages[before_send:]
        assert [row["text"] for row in rows] == [CAPTION, "Second photo"]
        assert rows[0]["formatting"] == FORMATTING
        assert len({row["attachment_id"] for row in rows}) == 2
        deleted = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": identifier, "operation": "delete", "revision": reply["revision"],
        })
        assert deleted["type"] == "quick_reply_response" and deleted["payload"]["deleted"]
        assert not restored.state.account_features[alice.actor].get("quick_reply_media")
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                             {"attachment_id": asset_id})["payload"]["code"] == "unknown_attachment"
        if attachment_dir:
            assert not (Path(attachment_dir) / (asset_id + ".bin")).exists()
        features_after_delete = deepcopy(restored.state.account_features[alice.actor])
        repeated = prepare_photo(alice, mutation, key)
        missing = complete_photo(alice, repeated, key)
        assert missing["payload"]["code"] == "quick_reply_not_found"
        assert restored.state.account_features[alice.actor] == features_after_delete
        assert not restored.attachment_uploads.sessions
        for row in rows:
            assert row["attachment_id"] != asset_id and not row.get("document_media")
            fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": row["attachment_id"]})
            assert fetched["type"] == "attachment_fetch_response", fetched["payload"]
            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == PHOTO
    print("[ok ] private photo upload/replay/caption/ACL/export and durable independent recipient copies")


def verify_photo_limits_and_references(*, attachment_dir: str | None = None, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    app.state.account_features["u_bob"] = {"premium": True}
    mutation = {"id": "local:26900000-0000-4000-8000-000000000005", "operation": "create",
                "revision": 1, "name": "photo_capacity", "text": ""}

    def dimensions_png(width: int, height: int) -> bytes:
        def chunk(name: bytes, body: bytes) -> bytes:
            return struct.pack(">I", len(body)) + name + body + struct.pack(">I", zlib.crc32(name + body))

        pixels = (b"\0" + b"\x15\x20\xad" * width) * height
        return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b""))

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        for index, dimensions in enumerate(((4097, 205), (21, 1), (1, 21))):
            key = f"photo.bad.dimensions.{index}"
            identifier = prepare_photo(alice, mutation, key, dimensions_png(*dimensions))
            denied = complete_photo(alice, identifier, key)
            assert denied["payload"]["code"] == "invalid_attachment_payload", denied
            assert not app.state.account_features[alice.actor].get("quick_replies")
            assert not app.attachment_uploads.sessions
        for index, dimensions in enumerate(((4096, 205), (20, 1))):
            local = {**mutation, "id": f"local:26900000-0000-4000-8000-{index + 20:012d}",
                     "name": f"photo_boundary_{index}"}
            reply = upload_photo(alice, local, f"photo.valid.dimensions.{index}", dimensions_png(*dimensions))
            assert (reply["messages"][0]["photo"]["width"], reply["messages"][0]["photo"]["height"]) == dimensions
            deleted = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
                "id": local["id"], "operation": "delete", "revision": reply["revision"],
            })
            assert deleted["type"] == "quick_reply_response"
        key = "photo.capacity.create"
        reply = upload_photo(alice, mutation, key)
        photo = reply["messages"][0]["photo"]
        foreign = bob.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            **mutation, "id": "local:26900000-0000-4000-8000-000000000006", "photo_id": photo["id"],
        })
        assert foreign["payload"]["code"] == "unknown_attachment"
        for index in range(19):
            appended = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
                "id": mutation["id"], "operation": "append", "revision": reply["revision"],
                "text": f"Photo {index}", "photo_id": photo["id"],
            })
            assert appended["type"] == "quick_reply_response", appended
            reply = appended["payload"]
        assert len(reply["messages"]) == 20 and len(app.state.account_features[alice.actor]["quick_reply_media"]) == 1
        before = deepcopy(app.state.account_features[alice.actor])
        full = alice.request(MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST, photo_upload_payload({
            "id": mutation["id"], "operation": "append", "revision": reply["revision"], "text": "",
        }, "photo.capacity.extra"))
        assert full["payload"]["code"] == "invalid_input_payload"
        assert app.state.account_features[alice.actor] == before and not app.attachment_uploads.sessions
        edited = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": mutation["id"], "operation": "edit", "revision": reply["revision"],
            "message_id": reply["messages"][0]["id"], "photo_id": photo["id"],
            "text": CAPTION, "formatting": FORMATTING,
        })
        assert edited["type"] == "quick_reply_response" and edited["payload"]["messages"][0]["formatting"] == FORMATTING
        replaced = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": mutation["id"], "operation": "edit", "revision": edited["payload"]["revision"],
            "message_id": reply["messages"][0]["id"], "text": "Replaced photo",
        })
        assert replaced["type"] == "quick_reply_response"
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": photo["id"]})["type"] == "attachment_fetch_response"
        removed = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": mutation["id"], "operation": "remove_many", "revision": replaced["payload"]["revision"],
            "message_ids": [message["id"] for message in reply["messages"][1:]],
        })
        assert removed["type"] == "quick_reply_response" and len(removed["payload"]["messages"]) == 1
        assert not app.state.account_features[alice.actor].get("quick_reply_media")
        assert not attachment_dir or not (Path(attachment_dir) / (photo["id"] + ".bin")).exists()
        replay = upload_photo(alice, mutation, key)
        assert replay["replayed"] and replay["messages"] == removed["payload"]["messages"]
        assert not app.state.account_features[alice.actor].get("quick_reply_media")
    print("[ok ] actual photo dimensions/aspect, twenty-message capacity, rich edits and last-reference retry cleanup")


def verify_lost_ack(*, attachment_dir: str | None = None, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    mutation = {"id": "local:26900000-0000-4000-8000-000000000003", "operation": "create",
                "revision": 1, "name": "photo_lost_ack", "text": CAPTION, "formatting": FORMATTING}
    key = "photo.complete-lost-ack"
    # A valid ancillary PNG chunk makes the actual body span several chunks.
    comment = b"Comment\0" + b"p" * (192 * 1024)
    ancillary = struct.pack(">I", len(comment)) + b"tEXt" + comment
    ancillary += struct.pack(">I", zlib.crc32(b"tEXt" + comment))
    photo = PHOTO[:-12] + ancillary + PHOTO[-12:]
    committed = threading.Event()
    observed: list[list[str]] = []

    def configure(server) -> None:
        def matches(frame: dict) -> bool:
            match = (frame.get("type") == "quick_reply_response"
                     and frame["payload"].get("upload_request_id") == key
                     and frame["payload"].get("replayed") is False)
            if match:
                committed.set()
            return match

        removed = drop_first_reply(server, matches, "uploaded_photo_id")
        observed.append(removed)

    with (local_server(app, configure) as endpoint, Peer(endpoint) as lost,
          Peer(endpoint) as retry, ThreadPoolExecutor(max_workers=1) as executor):
        lost.login("alice")
        retry.login("alice")
        before_rows = {identifier: len(chat.messages) for identifier, chat in app.state.conversations.items()}
        before_attachments = set(app.state.attachments)
        upload_id = prepare_photo(lost, mutation, key, photo)
        pending = executor.submit(complete_photo, lost, upload_id, key)
        assert committed.wait(5), "The real committed photo reply did not reach the dropped-ACK fixture"
        reply = upload_photo(retry, mutation, key, photo)
        assert reply["replayed"] and len(reply["messages"]) == 1
        try:
            pending.result(timeout=6)
        except TimeoutError:
            assert pending.done() and isinstance(pending.exception(), TimeoutError)
        else:
            raise AssertionError("The original photo completion ACK was not actually lost")
        asset_id = reply["uploaded_photo_id"]
        assert observed == [[asset_id]]
        assert len(app.state.account_features[retry.actor]["quick_reply_media"]) == 1
        assert not app.attachment_uploads.sessions
        assert set(app.state.attachments) == before_attachments
        assert {identifier: len(chat.messages) for identifier, chat in app.state.conversations.items()} == before_rows
        fetched = retry.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": asset_id})
        assert fetched["type"] == "attachment_fetch_response", fetched["payload"]
        assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == photo
    restored = ServerApplication(attachment_dir=attachment_dir, **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        replayed = upload_photo(alice, mutation, key, photo)
        assert replayed["messages"] == reply["messages"] and replayed["replayed"]
    print("[ok ] multichunk real photo, actual committed ACK loss, same-key retry and durable reload")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="quick-reply-photo-") as directory:
        verify(state_file=str(Path(directory) / "photos.json"))
        verify(db_file=str(Path(directory) / "photos.sqlite"))
        verify(attachment_dir=str(Path(directory) / "photo-blobs"),
               db_file=str(Path(directory) / "photo-blobs.sqlite"))
        verify_shared_sessions(state_file=str(Path(directory) / "sessions.json"))
        verify_shared_sessions(db_file=str(Path(directory) / "sessions.sqlite"))
        verify_shared_sessions(db_file=str(Path(directory) / "sessions-blobs.sqlite"),
                               attachment_dir=str(Path(directory) / "sessions-blobs"))
        verify_completing_quota(state_file=str(Path(directory) / "completing.json"))
        verify_completing_quota(db_file=str(Path(directory) / "completing.sqlite"))
        verify_photo_limits_and_references(state_file=str(Path(directory) / "limits.json"))
        verify_photo_limits_and_references(db_file=str(Path(directory) / "limits.sqlite"))
        verify_photo_limits_and_references(attachment_dir=str(Path(directory) / "limits-blobs"),
                                          db_file=str(Path(directory) / "limits-blobs.sqlite"))
        verify_lost_ack(state_file=str(Path(directory) / "lost.json"))
        verify_lost_ack(db_file=str(Path(directory) / "lost.sqlite"))
        verify_lost_ack(attachment_dir=str(Path(directory) / "lost-blobs"),
                        db_file=str(Path(directory) / "lost-blobs.sqlite"))
