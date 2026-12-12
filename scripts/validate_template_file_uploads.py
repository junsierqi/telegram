"""Real private file-template API paths; native UI is validated separately."""
from __future__ import annotations

import base64
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import threading
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_attachment_send_once import send_upload_chunks
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_gif_library import GIF
from scripts.validate_quick_replies import reject_staged_feature_save
from scripts.validate_template_media_ranges import expect_error, verify_bytes
from scripts.validate_template_photo_uploads import PHOTO, prepare_photo, upload_photo
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.attachment_uploads import MAX_CHUNKED_UPLOAD_BYTES
from server.server.services import attachment_uploads as upload_policy


CONTENTS = bytes((index * 37 + 11) % 256 for index in range(192 * 1024 + 19))
CAPTION = "File caption"
FORMATTING = {"spans": [{"offset": 0, "length": 4, "tags": "**"}], "blocks": []}
FILE_DOCUMENT = {"kind": "file", "width": 0, "height": 0, "duration_ms": 0}


def file_payload(mutation: dict, key: str, contents: bytes = CONTENTS,
                 filename: str = "original.bin", mime_type: str = "application/octet-stream") -> dict:
    return {**mutation, "filename": filename, "mime_type": mime_type,
            "total_size_bytes": len(contents), "request_id": key}


def prepare_file(peer: Peer, mutation: dict, key: str, contents: bytes = CONTENTS,
                 filename: str = "original.bin", mime_type: str = "application/octet-stream") -> str:
    response = peer.request(MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST,
                            file_payload(mutation, key, contents, filename, mime_type))
    assert response["type"] == "attachment_upload_init_response", response.get("payload")
    payload = response["payload"]
    assert payload["request_id"] == key and payload["upload_id"]
    send_upload_chunks(peer, payload["upload_id"], key, contents, min(64 * 1024, payload["chunk_size"]))
    return payload["upload_id"]


def complete_file(peer: Peer, upload_id: str, key: str) -> dict:
    return peer.request(MessageType.QUICK_REPLY_FILE_UPLOAD_COMPLETE_REQUEST,
                        {"upload_id": upload_id, "request_id": key})


def upload_file(peer: Peer, mutation: dict, key: str, contents: bytes = CONTENTS,
                filename: str = "original.bin", mime_type: str = "application/octet-stream") -> dict:
    response = complete_file(peer, prepare_file(peer, mutation, key, contents, filename, mime_type), key)
    assert response["type"] == "quick_reply_response", response.get("payload")
    assert response["payload"]["upload_request_id"] == key
    return response["payload"]


def verify_quota() -> None:
    app = ServerApplication()
    app.state.account_features.update({"u_alice": {"premium": True}, "u_bob": {"premium": True}})
    mutation = {"id": "local:27100000-0000-4000-8000-000000000004", "operation": "create",
                "revision": 1, "name": "file_quota", "text": ""}
    now = [100.0]
    with (local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob,
          patch.object(app.attachment_uploads, "now_seconds", side_effect=lambda: now[0])):
        alice.login("alice")
        bob.login("bob")
        limit = alice.request(MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST,
            {**file_payload(mutation, "file.exact.limit"), "total_size_bytes": MAX_CHUNKED_UPLOAD_BYTES})
        assert limit["type"] == "attachment_upload_init_response", limit.get("payload")
        expect_error(complete_file(alice, limit["payload"]["upload_id"], "file.exact.limit"), "upload_size_mismatch")
        assert not app.attachment_uploads.sessions
        for index in range(upload_policy.MAX_ACTIVE_UPLOADS_PER_USER):
            if index % 2:
                prepare_photo(alice, mutation, f"quota.photo.{index}")
            else:
                prepare_file(alice, mutation, f"quota.file.{index}")
        expect_error(alice.request(MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST,
            file_payload(mutation, "file.ninth")), "upload_limit_reached")
        assert len(app.attachment_uploads.sessions) == upload_policy.MAX_ACTIVE_UPLOADS_PER_USER
        session = next(iter(app.attachment_uploads.sessions.values()))
        now[0] += upload_policy.UPLOAD_IDLE_TIMEOUT_SECONDS
        expect_error(complete_file(bob, session.upload_id, session.request_id), "unknown_upload")
        assert session.upload_id in app.attachment_uploads.sessions
        expect_error(complete_file(alice, session.upload_id, session.request_id), "unknown_upload")
        assert session.upload_id not in app.attachment_uploads.sessions
        fresh = prepare_file(alice, mutation, "file.fresh")
        assert set(app.attachment_uploads.sessions) == {fresh}
        with patch.object(upload_policy, "MAX_ACTIVE_UPLOADS_TOTAL", 1):
            expect_error(bob.request(MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST,
                file_payload(mutation, "file.global")), "upload_limit_reached")
        assert complete_file(alice, fresh, "file.fresh")["type"] == "quick_reply_response"
    print("[ok] file/photo shared per-account/global quota, idle expiry, foreign nonconsumption and exact-limit declaration")


def verify_completing_quota() -> None:
    app = ServerApplication()
    app.state.account_features.update({"u_alice": {"premium": True}, "u_bob": {"premium": True}})
    mutation = {"id": "local:27100000-0000-4000-8000-000000000005", "operation": "create",
                "revision": 1, "name": "file_completing", "text": ""}
    entered, release = threading.Event(), threading.Event()
    original = app.quick_replies.complete_media_upload

    def held(*args, **kwargs) -> dict:
        entered.set()
        assert release.wait(3), "The held file completion was not released"
        return original(*args, **kwargs)

    with (local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob,
          ThreadPoolExecutor(max_workers=1) as executor,
          patch.object(upload_policy, "MAX_ACTIVE_UPLOADS_TOTAL", 1)):
        alice.login("alice")
        bob.login("bob")
        pending = prepare_file(alice, mutation, "file.held")
        with patch.object(app.quick_replies, "complete_media_upload", side_effect=held):
            future = executor.submit(complete_file, alice, pending, "file.held")
            try:
                assert entered.wait(2)
                assert app.attachment_uploads.sessions[pending].completing
                expect_error(bob.request(MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST,
                    file_payload(mutation, "bob.held")), "upload_limit_reached")
            finally:
                release.set()
            assert future.result(timeout=3)["type"] == "quick_reply_response"
        assert not app.attachment_uploads.sessions
        assert upload_file(bob, mutation, "bob.after.held")["messages"][0]["file"]
    print("[ok] completing file retains global quota without holding the registry lock across its domain commit")


def verify_full_size(root: Path) -> None:
    app = ServerApplication(db_file=str(root / "maximum.sqlite"), attachment_dir=str(root / "maximum-blobs"))
    app.state.account_features["u_alice"] = {"premium": True}
    mutation = {"id": "local:27100000-0000-4000-8000-000000000006", "operation": "create",
                "revision": 1, "name": "file_maximum", "text": ""}
    contents = (bytes(range(256)) * (MAX_CHUNKED_UPLOAD_BYTES // 256))
    assert len(contents) == MAX_CHUNKED_UPLOAD_BYTES
    before = {identifier: len(peer.messages) for identifier, peer in app.state.conversations.items()}
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        reply = upload_file(alice, mutation, "file.maximum.body", contents, "maximum.bin")
        asset = reply["messages"][0]["file"]
        assert asset["size_bytes"] == MAX_CHUNKED_UPLOAD_BYTES
        verify_bytes(alice, asset, contents)
        stored = app.state.account_features[alice.actor]["quick_reply_media"][asset["id"]]
        assert stored["content_b64"] == "" and stored["storage_key"]
        with (root / "maximum-blobs" / stored["storage_key"]).open("rb") as stream:
            assert hashlib.file_digest(stream, "sha256").hexdigest() == hashlib.sha256(contents).hexdigest() == asset["sha256"]
        assert {identifier: len(peer.messages) for identifier, peer in app.state.conversations.items()} == before
    print("[ok] actual full 64MiB file body uploaded and stored with exact SHA and bounded edge ranges; no full-fetch frame claim")


def verify(**storage: str) -> None:
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    mutation = {"id": "local:27100000-0000-4000-8000-000000000001", "operation": "create",
                "revision": 1, "name": "files", "text": CAPTION, "formatting": FORMATTING}
    dropped: list[list[str]] = []

    def configure(server) -> None:
        dropped.append(drop_first_reply(server, lambda frame: frame.get("type") == "quick_reply_response"
            and frame["payload"].get("upload_request_id") == "file.lost.ack"
            and frame["payload"].get("replayed") is False, "uploaded_file_id"))

    with local_server(app, configure) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        before = deepcopy(app.state.account_features)
        for invalid, code in (
            ({"filename": "../bad.bin"}, "invalid_attachment_payload"),
            ({"filename": "bad\0.bin"}, "invalid_attachment_payload"),
            ({"filename": ""}, "invalid_attachment_payload"),
            ({"mime_type": None}, "invalid_attachment_payload"),
            ({"mime_type": "text/plain\r\n"}, "invalid_attachment_payload"),
            ({"total_size_bytes": True}, "invalid_attachment_payload"),
            ({"total_size_bytes": 0}, "invalid_attachment_payload"),
            ({"total_size_bytes": MAX_CHUNKED_UPLOAD_BYTES + 1}, "upload_too_large"),
            ({"file_id": "untrusted"}, "invalid_input_payload"),
            ({"photo_id": "untrusted"}, "invalid_input_payload"),
            ({"text": "x" * 1025}, "invalid_input_payload"),
            ({"request_id": "bad/key"}, "invalid_input_payload"),
            ({"revision": 0}, "quick_reply_conflict"),
        ):
            expect_error(alice.request(MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST,
                {**file_payload(mutation, "file.invalid"), **invalid}), code)
            assert app.state.account_features == before and not app.attachment_uploads.sessions
        expect_error(bob.request(MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST,
            file_payload(mutation, "file.denied")), "conversation_permission_denied")
        rows = {identifier: len(peer.messages) for identifier, peer in app.state.conversations.items()}
        ordinary = set(app.state.attachments)
        pending = prepare_file(alice, mutation, "file.purpose")
        for response in (
            complete_file(bob, pending, "file.purpose"),
            complete_file(alice, pending, "wrong.key"),
            alice.request(MessageType.QUICK_REPLY_PHOTO_UPLOAD_COMPLETE_REQUEST,
                          {"upload_id": pending, "request_id": "file.purpose"}),
            alice.request(MessageType.ATTACHMENT_UPLOAD_COMPLETE_ONCE_REQUEST,
                          {"upload_id": pending, "request_id": "file.purpose"}),
        ):
            expect_error(response, "unknown_upload")
            assert pending in app.attachment_uploads.sessions
        reject_staged_feature_save(app, alice, MessageType.QUICK_REPLY_FILE_UPLOAD_COMPLETE_REQUEST,
            {"upload_id": pending, "request_id": "file.purpose"}, "quick_reply_media")
        assert app.state.account_features == before and not app.attachment_uploads.sessions
        reply = upload_file(alice, mutation, "file.complete")
        asset = reply["messages"][0]["file"]
        assert asset == {"id": asset["id"], "attachment_id": asset["id"], "filename": "original.bin",
                         "mime_type": "application/octet-stream", "size_bytes": len(CONTENTS),
                         "sha256": hashlib.sha256(CONTENTS).hexdigest(), "document_media": FILE_DOCUMENT}
        assert reply["messages"][0]["formatting"] == FORMATTING
        assert not any(field in json.dumps(reply) for field in ("content_b64", "storage_key", "fingerprint"))
        assert {identifier: len(peer.messages) for identifier, peer in app.state.conversations.items()} == rows
        assert set(app.state.attachments) == ordinary
        verify_bytes(alice, asset, CONTENTS)
        expect_error(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                {"attachment_id": asset["id"]}), "unknown_attachment")
        retry = upload_file(alice, mutation, "file.complete")
        assert retry == {**reply, "replayed": True}
        conflict = prepare_file(alice, mutation, "file.complete", CONTENTS[:-1] + b"x")
        expect_error(complete_file(alice, conflict, "file.complete"), "quick_reply_conflict")
        for index, (contents, filename, mime_type) in enumerate(
                ((PHOTO, "opaque.png", "image/png"), (GIF, "opaque.gif", "image/gif"))):
            reply = upload_file(alice, {**mutation, "operation": "append", "revision": reply["revision"],
                                       "text": filename, "formatting": {}}, f"file.mime.{index}",
                                contents, filename, mime_type)
            assert reply["messages"][-1]["file"]["document_media"] == FILE_DOCUMENT
        # Prove old photo receipts retain their exact pre-file canonical fingerprint.
        photo_mutation = {**mutation, "id": "local:27100000-0000-4000-8000-000000000002", "name": "legacy_photo"}
        photo = upload_photo(alice, photo_mutation, "legacy.photo")
        legacy_identity = {"id": photo_mutation["id"], "operation": "create", "revision": 1,
            "name": "legacy_photo", "text": CAPTION, "formatting": FORMATTING,
            "filename": "template-photo.png", "mime_type": "image/png", "size_bytes": len(PHOTO),
            "sha256": hashlib.sha256(PHOTO).hexdigest()}
        fingerprint = hashlib.sha256(json.dumps(legacy_identity, ensure_ascii=False, sort_keys=True,
                                                separators=(",", ":")).encode()).hexdigest()
        assert app.state.account_features[alice.actor]["quick_reply_upload_receipts"]["legacy.photo"]["fingerprint"] == fingerprint
        crossed = prepare_file(alice, photo_mutation, "legacy.photo", PHOTO, "template-photo.png", "image/png")
        expect_error(complete_file(alice, crossed, "legacy.photo"), "quick_reply_conflict")
        assert upload_photo(alice, photo_mutation, "legacy.photo") == {**photo, "replayed": True}
        expect_error(alice.request(MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST,
            file_payload({**mutation, "operation": "append", "revision": 1}, "file.stale")), "quick_reply_conflict")
        expect_error(alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": reply["id"], "revision": reply["revision"], "operation": "append",
            "file_id": photo["messages"][0]["photo"]["id"], "text": "Wrong media kind",
        }), "unknown_attachment")
        exported = alice.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})["payload"]
        assert "quick_reply_upload_receipts" not in json.dumps(exported)
        exported_files = {item["id"]: item for item in exported["quick_reply_media"] if item.get("kind") == "file"}
        assert set(exported_files) == {item["file"]["id"] for item in reply["messages"]}
        for message in reply["messages"]:
            item = exported_files[message["file"]["id"]]
            assert item["document_media"] == FILE_DOCUMENT and item["sha256"] == message["file"]["sha256"]
            assert not {"content_b64", "storage_key", "fingerprint"} & item.keys()
        lost_mutation = {**mutation, "id": "local:27100000-0000-4000-8000-000000000003", "name": "lost_file"}
        with Peer(endpoint) as lost:
            lost.login("alice")
            upload_id = prepare_file(lost, lost_mutation, "file.lost.ack")
            lost.socket.settimeout(1)
            try:
                complete_file(lost, upload_id, "file.lost.ack")
            except TimeoutError:
                pass
            else:
                raise AssertionError("The actual committed file ACK was not lost")
        replayed = upload_file(alice, lost_mutation, "file.lost.ack")
        assert replayed["replayed"] and dropped == [[replayed["uploaded_file_id"]]]
        lost_asset = replayed["messages"][0]["file"]

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        current = alice.request(MessageType.QUICK_REPLY_GET_REQUEST, {"id": mutation["id"]})["payload"]
        assert current["messages"] == reply["messages"]
        verify_bytes(alice, asset, CONTENTS)
        replayed = upload_file(alice, mutation, "file.complete")
        assert replayed["replayed"] and replayed["messages"] == current["messages"]
        sent = alice.request(MessageType.QUICK_REPLY_SEND_REQUEST, {
            "conversation_id": "conv_alice_bob", "id": current["id"], "revision": current["revision"],
            "send_key": "27100000000000000000000000000001"})
        assert sent["type"] == "quick_reply_send_response", sent
        delivered = sent["payload"]["messages"]
        assert len(delivered) == 3 and len({entry["attachment_id"] for entry in delivered}) == 3
        for entry, expected in zip(delivered, (CONTENTS, PHOTO, GIF), strict=True):
            assert entry["document_media"] == FILE_DOCUMENT
            assert entry["attachment_id"] not in {item["file"]["id"] for item in current["messages"]}
            fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": entry["attachment_id"]})
            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == expected
        away = alice.request(MessageType.BUSINESS_AUTOMATION_GET_REQUEST, {"kind": "away"})["payload"]
        rule = {**away["rule"], "enabled": True, "template_id": current["id"], "all_except": False,
                "include_users": [bob.actor], "offline_only": False, "schedule": "always"}
        configured = alice.request(MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST,
            {"kind": "away", "revision": away["revision"], "rule": rule})
        assert configured["type"] == "business_automation_response", configured.get("payload")
        conversation = restored.state.conversations["conv_alice_bob"]
        before_auto = len(conversation.messages)
        attachments = set(restored.state.attachments)
        blobs = set(Path(storage["attachment_dir"]).glob("*.bin")) if storage.get("attachment_dir") else set()
        with patch.object(restored.state, "save_runtime_state", side_effect=OSError("automatic file transaction")):
            expect_error(bob.request(MessageType.MESSAGE_SEND,
                {"conversation_id": "conv_alice_bob", "text": "File question rollback"}), "unknown")
        assert len(conversation.messages) == before_auto and set(restored.state.attachments) == attachments
        if storage.get("attachment_dir"):
            assert set(Path(storage["attachment_dir"]).glob("*.bin")) == blobs
        question = bob.request(MessageType.MESSAGE_SEND,
            {"conversation_id": "conv_alice_bob", "text": "File question"})
        assert question["type"] == "message_deliver", question.get("payload")
        automatic = conversation.messages[before_auto:]
        assert len(automatic) == 4 and automatic[0]["text"] == "File question"
        for entry, expected in zip(automatic[1:], (CONTENTS, PHOTO, GIF), strict=True):
            assert entry["document_media"] == FILE_DOCUMENT and entry["business_reply"] == "away"
            assert entry["attachment_id"] not in {item["attachment_id"] for item in delivered}
            fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": entry["attachment_id"]})
            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == expected
        bob.request(MessageType.MESSAGE_SEND,
                    {"conversation_id": "conv_alice_bob", "text": "File cooldown question"})
        assert len(conversation.messages) == before_auto + 5
        removed = alice.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
            "id": current["id"], "revision": current["revision"], "operation": "delete"})
        assert removed["type"] == "quick_reply_response" and removed["payload"]["deleted"]
        expect_error(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                {"attachment_id": asset["id"]}), "unknown_attachment")
        expect_error(alice.request(MessageType.ATTACHMENT_FETCH_CHUNK_REQUEST, {
            "attachment_id": asset["id"], "offset_bytes": len(CONTENTS), "limit_bytes": 17,
        }), "unknown_attachment")
        if storage.get("attachment_dir"):
            assert not (Path(storage["attachment_dir"]) / (asset["id"] + ".bin")).exists()
        for entry, expected in zip(delivered, (CONTENTS, PHOTO, GIF), strict=True):
            fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": entry["attachment_id"]})
            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == expected
        pending = prepare_file(alice, mutation, "file.complete")
        expect_error(complete_file(alice, pending, "file.complete"), "quick_reply_not_found")
        # Account deletion must also remove owned file assets, retaining another actor.
        restored.state.account_features[bob.actor] = {"premium": True}
        bob_file = upload_file(bob, mutation, "bob.keep.file")
        alice_pending = prepare_file(alice, {**lost_mutation, "operation": "append", "revision": 2},
                                     "alice.pending.file")
        bob_pending = prepare_file(bob, {**mutation, "operation": "append", "revision": 2}, "bob.pending.file")
        sessions = set(restored.attachment_uploads.sessions)
        with patch("server.server.state.InMemoryState.save_runtime_state", side_effect=OSError("account save")):
            expect_error(alice.request(MessageType.ACCOUNT_DELETE_REQUEST,
                {"password": "alice_pw", "two_fa_code": ""}), "unknown")
        assert set(restored.attachment_uploads.sessions) == sessions
        verify_bytes(alice, lost_asset, CONTENTS)
        deleted = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw", "two_fa_code": ""})
        assert deleted["type"] == "account_delete_response", deleted
        assert not restored.state.account_features.get(alice.actor)
        assert alice_pending not in restored.attachment_uploads.sessions
        assert bob_pending in restored.attachment_uploads.sessions
        verify_bytes(bob, bob_file["messages"][0]["file"], CONTENTS)
        assert complete_file(bob, bob_pending, "bob.pending.file")["type"] == "quick_reply_response"
    print("[ok] original/PNG-GIF files, private/manual/automatic bytes, rollback/cooldown, old photo receipt, lost ACK and cleanup")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="template-files-") as directory:
        root = Path(directory)
        verify(state_file=str(root / "files.json"))
        verify(db_file=str(root / "files.sqlite"))
        verify(db_file=str(root / "blobs.sqlite"), attachment_dir=str(root / "blobs"))
        verify_quota()
        verify_completing_quota()
        verify_full_size(root)
    print("passed 3/3 storage modes; real TCP and declared bytes/Premium/fault fixtures; native acceptance separate")
