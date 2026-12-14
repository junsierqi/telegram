"""REQ-58 project-native-test: atomic independent template photos over real TCP."""
from __future__ import annotations

import base64
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import struct
import sys
import tempfile
import threading
import time
from unittest.mock import patch
from uuid import uuid4
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_attachment_send_once import send_upload_chunks
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_quick_replies import reject_staged_feature_save
from scripts.validate_template_photo_uploads import prepare_photo, complete_photo, upload_photo
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services import attachment_uploads as upload_policy


INIT = MessageType.QUICK_REPLY_PHOTO_BATCH_UPLOAD_INIT_REQUEST
COMPLETE = MessageType.QUICK_REPLY_PHOTO_BATCH_UPLOAD_COMPLETE_REQUEST
EMPTY = {"spans": [], "blocks": []}
BOLD = {"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []}


def png(width: int, height: int, color: bytes) -> bytes:
    def chunk(kind: bytes, body: bytes) -> bytes:
        return (struct.pack(">I", len(body)) + kind + body
                + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF))
    rows = (b"\0" + color * width) * height
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


PHOTOS = [
    ("first.png", png(2, 2, bytes((220, 40, 60, 255))), "First", BOLD),
    ("second.png", png(3, 2, bytes((20, 100, 210, 255))), "Second", EMPTY),
]


def mutation(name: str = "batch") -> dict:
    return {"id": "local:" + str(uuid4()), "operation": "create", "revision": 1,
            "name": name + "_" + uuid4().hex[:12]}


def batch_upload_payload(update: dict, key: str, photos: list = PHOTOS) -> dict:
    return {**update, "request_id": key, "files": [
        {"filename": name, "mime_type": "image/png", "size_bytes": len(body),
         "text": text, "formatting": formatting}
        for name, body, text, formatting in photos
    ]}


def prepare_batch(peer: Peer, update: dict, key: str, photos: list = PHOTOS) -> str:
    response = peer.request(INIT, batch_upload_payload(update, key, photos))
    assert response["type"] == "attachment_upload_init_response", response
    assert response["payload"]["request_id"] == key
    identifier = response["payload"]["upload_id"]
    send_upload_chunks(peer, identifier, key, b"".join(part[1] for part in photos), 64 * 1024)
    return identifier


def complete_batch(peer: Peer, upload: str, key: str) -> dict:
    return peer.request(COMPLETE, {"upload_id": upload, "request_id": key})


def upload_batch(peer: Peer, update: dict, key: str, photos: list = PHOTOS) -> dict:
    response = complete_batch(peer, prepare_batch(peer, update, key, photos), key)
    assert response["type"] == "quick_reply_response", response
    result = response["payload"]
    assert result["upload_request_id"] == key
    assert len(result["uploaded_photo_ids"]) == len(photos)
    assert len(set(result["uploaded_photo_ids"])) == len(photos)
    assert type(result["replayed"]) is bool
    return result


def features(app: ServerApplication, actor: str) -> dict:
    return deepcopy(app.state.account_features.get(actor, {}))


def blob_names(directory: str | None) -> set[str]:
    return {path.name for path in Path(directory).glob("*.bin")} if directory else set()


def rejection(response: dict, code: str) -> None:
    assert response["type"] == "error" and response["payload"]["code"] == code, response


def verify(*, attachment_dir: str | None = None, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    app.state.account_features["u_bob"] = {"premium": True}
    saved_update = mutation("ordered")
    saved_key = uuid4().hex
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        before_rows = {key: len(chat.messages) for key, chat in app.state.conversations.items()}
        before_attachments = set(app.state.attachments)
        original = upload_batch(alice, saved_update, saved_key)
        assert original["revision"] == 2 and len(original["messages"]) == 2
        assert not original["replayed"]
        assert [row["text"] for row in original["messages"]] == ["First", "Second"]
        assert [row["formatting"] for row in original["messages"]] == [BOLD, EMPTY]
        assert original["uploaded_photo_ids"] == [row["photo"]["id"] for row in original["messages"]]
        assert before_rows == {key: len(chat.messages) for key, chat in app.state.conversations.items()}
        assert before_attachments == set(app.state.attachments)
        for row, (_, body, _, _) in zip(original["messages"], PHOTOS):
            photo = row["photo"]
            assert photo["sha256"] == hashlib.sha256(body).hexdigest()
            assert photo["size_bytes"] == len(body)
            fetched = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                    {"attachment_id": photo["attachment_id"]})
            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == body
            rejection(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                  {"attachment_id": photo["attachment_id"]}), "unknown_attachment")
        serialized = json.dumps(original)
        assert not any(key in serialized for key in ("content_b64", "storage_key", "fingerprint"))
        replay = upload_batch(alice, saved_update, saved_key)
        assert replay["replayed"] and replay["messages"] == original["messages"]
        assert replay["revision"] == 2
        print("[ok] batch create/order/captions/private bytes/ACL/one receipt/replay", flush=True)

        append_target = upload_batch(alice, mutation("append_target"), uuid4().hex)
        append_update = {"id": append_target["id"], "operation": "append", "revision": 2}
        append_key = uuid4().hex
        appended = upload_batch(alice, append_update, append_key)
        assert appended["revision"] == 3 and len(appended["messages"]) == 4
        assert appended["messages"][:2] == append_target["messages"]
        assert appended["uploaded_photo_ids"] == [
            row["photo"]["id"] for row in appended["messages"][2:]
        ]
        appended_replay = upload_batch(alice, append_update, append_key)
        assert appended_replay["replayed"] and appended_replay["messages"] == appended["messages"]
        print("[ok] batch append changes revision once and preserves existing ordered photos",
              flush=True)

        stable = features(app, alice.actor)
        stable_blobs = blob_names(attachment_dir)
        template = batch_upload_payload(mutation("invalid"), uuid4().hex)
        invalids = []
        for value in (None, {}, [], [template["files"][0]], template["files"] * 11):
            invalids.append(({**template, "files": value}, "invalid_input_payload"))
        for field, value, code in (
            ("filename", "../bad.png", "invalid_attachment_payload"),
            ("filename", None, "invalid_attachment_payload"),
            ("mime_type", "image/jpeg", "invalid_attachment_payload"),
            ("size_bytes", True, "invalid_attachment_payload"),
            ("size_bytes", 0, "invalid_attachment_payload"),
            ("size_bytes", 8 * 1024 * 1024 + 1, "upload_too_large"),
            ("text", None, "invalid_input_payload"),
            ("text", "x" * 1025, "invalid_input_payload"),
            ("formatting", {"spans": [{"offset": 0, "length": 9999, "tags": "**"}]},
             "invalid_input_payload"),
            ("photo_id", "untrusted", "invalid_input_payload"),
        ):
            request = deepcopy(template)
            request["files"][1][field] = value
            invalids.append((request, code))
        too_large = deepcopy(template)
        too_large["files"] = [dict(template["files"][0], size_bytes=8 * 1024 * 1024)] * 9
        invalids.append((too_large, "upload_too_large"))
        for override in ({"text": "unassigned caption"}, {"revision": True},
                         {"photo_id": "untrusted"}, {"operation": "edit"},
                         {"request_id": "invalid/key"}):
            invalids.append(({**template, **override}, "invalid_input_payload"))
        for request, code in invalids:
            rejection(alice.request(INIT, request), code)
            assert features(app, alice.actor) == stable
            assert blob_names(attachment_dir) == stable_blobs
            assert not app.attachment_uploads.sessions
        print(f"[ok] batch metadata/manifest validation {len(invalids)} cases/no side effects", flush=True)

        for bad_photos in (
            [PHOTOS[0], ("invalid.png", b"not PNG", "Bad", EMPTY)],
            [("invalid.png", b"not PNG", "Bad", EMPTY), PHOTOS[1]],
        ):
            update, key = mutation("bad_body"), uuid4().hex
            upload = prepare_batch(alice, update, key, bad_photos)
            rejection(complete_batch(alice, upload, key), "invalid_attachment_payload")
            assert features(app, alice.actor) == stable
            assert blob_names(attachment_dir) == stable_blobs
            assert not app.attachment_uploads.sessions
        update, key = mutation("partial"), uuid4().hex
        initialized = alice.request(INIT, batch_upload_payload(update, key))["payload"]["upload_id"]
        rejection(complete_batch(alice, initialized, key), "upload_size_mismatch")
        assert features(app, alice.actor) == stable and not app.attachment_uploads.sessions
        print("[ok] batch first/second malformed PNG and partial body are atomic", flush=True)

        update, key = mutation("owned"), uuid4().hex
        upload = prepare_batch(alice, update, key)
        rejection(complete_batch(bob, upload, key), "unknown_upload")
        rejection(complete_photo(alice, upload, key), "unknown_upload")
        rejection(alice.request(MessageType.QUICK_REPLY_FILE_UPLOAD_COMPLETE_REQUEST,
                                {"upload_id": upload, "request_id": key}), "unknown_upload")
        assert upload in app.attachment_uploads.sessions
        owned = complete_batch(alice, upload, key)
        assert owned["type"] == "quick_reply_response" and not app.attachment_uploads.sessions
        single_key = uuid4().hex
        single = prepare_photo(alice, mutation("scalar"), single_key)
        rejection(complete_batch(alice, single, single_key), "unknown_upload")
        assert complete_photo(alice, single, single_key)["type"] == "quick_reply_response"
        print("[ok] batch actor and crossed scalar/file purposes preserve owner session", flush=True)

        for values in (list(reversed(PHOTOS)),
                       [(PHOTOS[0][0], PHOTOS[0][1], "Changed", EMPTY), PHOTOS[1]]):
            before = features(app, alice.actor)
            upload = prepare_batch(alice, saved_update, saved_key, values)
            rejection(complete_batch(alice, upload, saved_key), "quick_reply_conflict")
            assert features(app, alice.actor) == before and not app.attachment_uploads.sessions
        scalar_key = uuid4().hex
        scalar_update = mutation("receipt_kind")
        upload_photo(alice, scalar_update, scalar_key)
        rejection(alice.request(INIT, batch_upload_payload(scalar_update, scalar_key)),
                  "quick_reply_conflict")
        print("[ok] batch immutable ordering/caption and scalar receipt conflict", flush=True)

        for after_write in (False, True):
            before = features(app, alice.actor)
            before_blobs = blob_names(attachment_dir)
            update, key = mutation("publish_fault"), uuid4().hex
            upload = prepare_batch(alice, update, key)
            original_put = app.quick_reply_media._blobs.put
            calls = []

            def fail_second(*arguments, **keywords):
                calls.append(arguments[0])
                if len(calls) == 2:
                    if after_write:
                        original_put(*arguments, **keywords)
                    raise OSError("owned second photo publication failure")
                return original_put(*arguments, **keywords)

            with patch.object(app.quick_reply_media._blobs, "put", side_effect=fail_second):
                rejection(complete_batch(alice, upload, key), "unknown")
            assert len(calls) == 2
            assert features(app, alice.actor) == before
            assert blob_names(attachment_dir) == before_blobs
            assert not app.attachment_uploads.sessions
        update, key = mutation("save_fault"), uuid4().hex
        before = features(app, alice.actor)
        before_blobs = blob_names(attachment_dir)
        upload = prepare_batch(alice, update, key)
        reject_staged_feature_save(app, alice, COMPLETE,
                                  {"upload_id": upload, "request_id": key}, "quick_replies")
        assert features(app, alice.actor) == before
        assert blob_names(attachment_dir) == before_blobs
        assert not app.attachment_uploads.sessions
        print("[ok] batch second publish before/after-write and staged durable rollback", flush=True)

        update, key = mutation("concurrent"), uuid4().hex

        def concurrent_save() -> dict:
            with Peer(endpoint) as peer:
                peer.login("alice")
                return upload_batch(peer, update, key)

        with ThreadPoolExecutor(max_workers=4) as executor:
            answers = list(executor.map(lambda _: concurrent_save(), range(4)))
        assert sum(not item["replayed"] for item in answers) == 1
        assert all(item["messages"] == answers[0]["messages"] for item in answers)
        assert all(item["revision"] == 2 for item in answers)
        print("[ok] concurrent batch saves commit one revision and exact receipt", flush=True)

        limit_update, limit_key = mutation("capacity"), uuid4().hex
        twenty = [PHOTOS[index % 2] for index in range(20)]
        full = upload_batch(alice, limit_update, limit_key, twenty)
        assert len(full["messages"]) == 20 and full["revision"] == 2
        before = features(app, alice.actor)
        rejection(alice.request(INIT, batch_upload_payload({
            "id": full["id"], "operation": "append", "revision": 2,
        }, uuid4().hex)), "invalid_input_payload")
        assert features(app, alice.actor) == before and not app.attachment_uploads.sessions
        stale_upload = prepare_batch(alice, {"id": original["id"], "operation": "append",
                                            "revision": 2}, uuid4().hex)
        stale_key = app.attachment_uploads.sessions[stale_upload].request_id
        renamed = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": original["id"], "operation": "rename", "revision": 2,
            "name": "renamed_" + uuid4().hex[:12],
        })
        assert renamed["type"] == "quick_reply_response"
        before = features(app, alice.actor)
        rejection(complete_batch(alice, stale_upload, stale_key), "quick_reply_conflict")
        assert features(app, alice.actor) == before
        print("[ok] batch twenty-message capacity and completion revision recheck", flush=True)

        quota_update = mutation("quota")
        for _ in range(upload_policy.MAX_ACTIVE_UPLOADS_PER_USER):
            response = alice.request(INIT, batch_upload_payload(quota_update, uuid4().hex))
            assert response["type"] == "attachment_upload_init_response"
        rejection(alice.request(INIT, batch_upload_payload(quota_update, uuid4().hex)),
                  "upload_limit_reached")
        app.attachment_uploads.discard_user(alice.actor)
        with patch.object(upload_policy, "MAX_ACTIVE_UPLOADS_TOTAL", 2):
            assert alice.request(INIT, batch_upload_payload(quota_update, uuid4().hex))[
                "type"] == "attachment_upload_init_response"
            assert bob.request(INIT, batch_upload_payload(quota_update, uuid4().hex))[
                "type"] == "attachment_upload_init_response"
            rejection(alice.request(INIT, batch_upload_payload(quota_update, uuid4().hex)),
                      "upload_limit_reached")
        app.attachment_uploads.discard_user(alice.actor)
        app.attachment_uploads.discard_user(bob.actor)
        update, key = mutation("expiry"), uuid4().hex
        upload = prepare_batch(alice, update, key)
        now = app.attachment_uploads.now_seconds()
        with patch.object(app.attachment_uploads, "now_seconds",
                          return_value=now + upload_policy.UPLOAD_IDLE_TIMEOUT_SECONDS + 1):
            rejection(complete_batch(bob, upload, key), "unknown_upload")
            assert upload in app.attachment_uploads.sessions
            rejection(complete_batch(alice, upload, key), "unknown_upload")
        assert not app.attachment_uploads.sessions
        previous = app.state.account_features[alice.actor]
        app.state.account_features[alice.actor] = {**previous, "premium": False}
        rejection(alice.request(INIT, batch_upload_payload(mutation("premium"), uuid4().hex)),
                  "conversation_permission_denied")
        app.state.account_features[alice.actor] = previous
        print("[ok] batch shared quota/expiry/foreign expiry/Premium authority", flush=True)

        exported = alice.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})["payload"]
        assert "quick_reply_upload_receipts" not in json.dumps(exported)
        assert all(not {"content_b64", "storage_key"} & item.keys()
                   for item in exported["quick_reply_media"])
        current = alice.request(MessageType.QUICK_REPLY_GET_REQUEST,
                                {"id": saved_update["id"]})["payload"]
        removed = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": current["id"], "operation": "remove", "revision": current["revision"],
            "message_id": current["messages"][0]["id"],
        })["payload"]
        replay = upload_batch(alice, saved_update, saved_key)
        assert replay["replayed"] and replay["messages"] == removed["messages"]
        assert replay["uploaded_photo_ids"] == original["uploaded_photo_ids"]
        rejection(alice.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                {"attachment_id": original["uploaded_photo_ids"][0]}),
                  "unknown_attachment")
        print("[ok] batch export privacy and replay after partial removal never resurrects", flush=True)

    # Persistent stores reconstruct a different service; memory retains its own instance.
    restored = ServerApplication(attachment_dir=attachment_dir, **storage) if storage else app
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        replay = upload_batch(alice, saved_update, saved_key)
        assert replay["replayed"] and replay["messages"] == removed["messages"]
        update, key = mutation("delivery"), uuid4().hex
        reply = upload_batch(alice, update, key)
        before = len(restored.state.conversations["conv_alice_bob"].messages)
        send_key = uuid4().hex
        sent = alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, {
            "conversation_id": "conv_alice_bob", "id": reply["id"],
            "revision": reply["revision"], "send_key": send_key,
        })
        assert sent["type"] == "quick_reply_send_response", sent
        rows = restored.state.conversations["conv_alice_bob"].messages[before:]
        assert len(rows) == 2 and [row["text"] for row in rows] == ["First", "Second"]
        assert len({row["attachment_id"] for row in rows}) == 2
        duplicate = alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, {
            "conversation_id": "conv_alice_bob", "id": reply["id"],
            "revision": reply["revision"], "send_key": send_key,
        })
        assert duplicate["payload"]["replayed"]
        assert len(restored.state.conversations["conv_alice_bob"].messages) == before + 2

        away = alice.request(MessageType.BUSINESS_AUTOMATION_GET_REQUEST,
                             {"kind": "away"})["payload"]
        rule = {**away["rule"], "enabled": True, "template_id": reply["id"],
                "all_except": False, "include_users": [bob.actor],
                "offline_only": False, "schedule": "always"}
        configured = alice.request(MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST, {
            "kind": "away", "revision": away["revision"], "rule": rule,
        })
        assert configured["type"] == "business_automation_response", configured
        conversation = restored.state.conversations["conv_alice_bob"]
        before_auto = len(conversation.messages)
        before_auto_attachments = set(restored.state.attachments)
        before_auto_blobs = blob_names(attachment_dir)
        with patch.object(restored.state, "save_runtime_state", side_effect=OSError("owned auto save")):
            rejection(bob.request(MessageType.MESSAGE_SEND, {
                "conversation_id": "conv_alice_bob", "text": "Automatic batch rollback",
            }), "unknown")
        assert len(conversation.messages) == before_auto
        assert set(restored.state.attachments) == before_auto_attachments
        assert blob_names(attachment_dir) == before_auto_blobs
        question = bob.request(MessageType.MESSAGE_SEND, {
            "conversation_id": "conv_alice_bob", "text": "Automatic batch question",
        })
        assert question["type"] == "message_deliver", question
        automatic = conversation.messages[before_auto + 1:]
        assert len(automatic) == 2
        for row, (_, body, text, formatting) in zip(automatic, PHOTOS):
            assert row["business_reply"] == "away" and row["text"] == text
            assert row["formatting"] == formatting
            assert row["attachment_id"] not in {item["attachment_id"] for item in rows}
            fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                  {"attachment_id": row["attachment_id"]})
            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == body
        bob.request(MessageType.MESSAGE_SEND, {
            "conversation_id": "conv_alice_bob", "text": "Automatic batch cooldown",
        })
        assert len(conversation.messages) == before_auto + 4
        print("[ok] batch automatic copies/formatting/cooldown and incoming transaction rollback",
              flush=True)
        deleted = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": reply["id"], "operation": "delete", "revision": reply["revision"],
        })
        assert deleted["payload"]["deleted"]
        upload = prepare_batch(alice, update, key)
        rejection(complete_batch(alice, upload, key), "quick_reply_not_found")
        for row, (_, body, _, _) in zip(rows, PHOTOS):
            assert row["attachment_id"] not in reply["uploaded_photo_ids"]
            fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                  {"attachment_id": row["attachment_id"]})
            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == body
        for row, (_, body, _, _) in zip(automatic, PHOTOS):
            fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                  {"attachment_id": row["attachment_id"]})
            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == body
        print("[ok] batch reload/manual recipient copies/send replay/source deletion independence",
              flush=True)

        private_ids = set(restored.state.account_features[alice.actor]["quick_reply_media"])
        pending_key = uuid4().hex
        pending = prepare_batch(alice, mutation("retirement"), pending_key)
        before_retire = features(restored, alice.actor)
        before_retire_blobs = blob_names(attachment_dir)
        with patch.object(restored.state, "save_runtime_state", side_effect=OSError("owned deletion")):
            rejection(alice.request(MessageType.ACCOUNT_DELETE_REQUEST,
                                    {"password": "alice_pw"}), "unknown")
        assert features(restored, alice.actor) == before_retire
        assert blob_names(attachment_dir) == before_retire_blobs
        assert pending in restored.attachment_uploads.sessions
        deleted = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
        assert deleted["type"] == "account_delete_response", deleted
        assert not restored.state.account_features.get(alice.actor)
        assert pending not in restored.attachment_uploads.sessions
        if attachment_dir:
            assert not any((Path(attachment_dir) / (identifier + ".bin")).exists()
                           for identifier in private_ids)
        print("[ok] batch account deletion rollback/private assets/receipts/pending upload cleanup",
              flush=True)


def verify_lost_ack(*, attachment_dir: str | None = None, **storage: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    update, key = mutation("lost_ack"), uuid4().hex
    comment = b"Comment\0" + b"p" * (192 * 1024)
    ancillary = struct.pack(">I", len(comment)) + b"tEXt" + comment
    ancillary += struct.pack(">I", zlib.crc32(b"tEXt" + comment))
    body = PHOTOS[0][1]
    photos = [("large.png", body[:-12] + ancillary + body[-12:], "First", BOLD), PHOTOS[1]]
    committed = threading.Event()
    observed = []

    def configure(server) -> None:
        def matches(frame: dict) -> bool:
            match = (frame.get("type") == "quick_reply_response"
                     and frame["payload"].get("upload_request_id") == key
                     and frame["payload"].get("replayed") is False)
            if match:
                committed.set()
            return match
        observed.append(drop_first_reply(server, matches, "upload_request_id"))

    with (local_server(app, configure) as endpoint, Peer(endpoint) as lost,
          Peer(endpoint) as retry, ThreadPoolExecutor(max_workers=1) as executor):
        lost.login("alice")
        retry.login("alice")
        before_rows = {identifier: len(chat.messages) for identifier, chat in app.state.conversations.items()}
        upload = prepare_batch(lost, update, key, photos)
        lost.socket.settimeout(1)
        pending = executor.submit(complete_batch, lost, upload, key)
        assert committed.wait(5), "Actual committed batch reply was not dropped"
        reply = upload_batch(retry, update, key, photos)
        assert reply["replayed"] and len(reply["messages"]) == 2
        assert reply["revision"] == 2 and observed == [[key]]
        try:
            pending.result(timeout=3)
        except TimeoutError:
            assert pending.done() and isinstance(pending.exception(), TimeoutError)
        else:
            raise AssertionError("Actual first batch completion ACK was not lost")
        assert len(app.state.account_features[retry.actor]["quick_reply_media"]) == 2
        assert before_rows == {identifier: len(chat.messages) for identifier, chat in app.state.conversations.items()}
        assert not app.attachment_uploads.sessions
    restored = ServerApplication(attachment_dir=attachment_dir, **storage) if storage else app
    with local_server(restored) as endpoint, Peer(endpoint) as retry:
        retry.login("alice")
        replay = upload_batch(retry, update, key, photos)
        assert replay["replayed"] and replay["messages"] == reply["messages"]
    print("[ok] actual multichunk batch ACK loss/immutable retry/one receipt and reconstruction",
          flush=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="template-photo-batch-") as directory:
        verify()
        verify(state_file=str(Path(directory) / "batch.json"))
        verify(db_file=str(Path(directory) / "batch.sqlite3"),
               attachment_dir=str(Path(directory) / "blobs"))
        verify_lost_ack()
        verify_lost_ack(state_file=str(Path(directory) / "lost.json"))
        verify_lost_ack(db_file=str(Path(directory) / "lost.sqlite3"),
                        attachment_dir=str(Path(directory) / "lost-blobs"))
