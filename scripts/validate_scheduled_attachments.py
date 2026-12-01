"""Exercise scheduled and silent attachment delivery against disposable TCP storage."""
from __future__ import annotations

import base64
import sys
import tempfile
import time
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(attachment_dir, *, document_media=None, **storage):
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    chat = "conv_alice_bob"
    body = base64.b64encode(b"configured attachment bytes\x00\x01").decode("ascii")
    caption = "Read before release"
    formatting = {"spans": [{"offset": 0, "length": 4, "tags": "**"}], "blocks": []}
    due = int(time.time() * 1000) + 180_000
    init = MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST
    chunk = MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST
    complete = MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST
    fetch = MessageType.ATTACHMENT_FETCH_REQUEST
    scheduled = MessageType.SCHEDULED_MESSAGES_LIST_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        anchor = alice.request(MessageType.MESSAGE_SEND, {"conversation_id": chat, "text": "Attachment reply target"})["payload"]["message_id"]
        form = {"conversation_id": chat, "filename": "release.txt", "mime_type": "text/plain",
                "total_size_bytes": len(base64.b64decode(body)),
                "options": {"silent": True, "scheduled_at_ms": due, "reply_to_message_id": anchor, "formatting": formatting}}
        assert alice.request(init, {**form, "options": {"silent": 1}})["payload"]["code"] == "invalid_attachment_payload"
        if document_media:
            if document_media["kind"] == "sticker":
                form.update(filename="release.webp", mime_type="image/webp")
            else:
                form.update(filename="release.mp4", mime_type="video/mp4")
            form["options"]["document_media"] = document_media
            invalid_attributes = [None, {**document_media, "width": True}, {**document_media, "height": 0}]
            if document_media["kind"] == "sticker":
                sticker = document_media["sticker"]
                for fields in ({"format": "webm"}, {"alt": "\u2605" * 1400}, {"set_id": "pack\x00extra"}):
                    invalid_attributes.append({**document_media, "sticker": {**sticker, **fields}})
            else:
                invalid_attributes.append({**document_media, "kind": "sticker",
                                           "sticker": {"format": "webp", "set_kind": "regular"}})
            for invalid in invalid_attributes:
                rejected = {**form, "options": {**form["options"], "document_media": invalid}}
                assert alice.request(init, rejected)["payload"]["code"] == "invalid_attachment_payload"

        def upload():
            reply = alice.request(init, form)
            assert reply["type"] == "attachment_upload_init_response", reply
            identity = reply["payload"]["upload_id"]
            assert alice.request(chunk, {"upload_id": identity, "content_b64": body, "sequence": 0})["type"] == "attachment_upload_chunk_ack"
            return identity

        rejected_id = upload()
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            assert alice.request(complete, {"upload_id": rejected_id, "caption": caption})["type"] == "error"
        assert not list(Path(attachment_dir).glob("att_*.bin"))
        assert alice.request(complete, {"upload_id": rejected_id, "caption": caption})["payload"]["code"] == "unknown_upload"
        delivery = alice.request(complete, {"upload_id": upload(), "caption": caption})["payload"]
        address = {"conversation_id": chat, "message_id": delivery["message_id"]}
        attachment = {"attachment_id": delivery["attachment_id"]}
        assert delivery["scheduled"] and delivery["silent"] and delivery["scheduled_at_ms"] == due
        assert delivery["formatting"] == formatting and delivery["reply_to_message_id"] == anchor
        assert delivery.get("document_media") == document_media
        assert alice.request(fetch, attachment)["payload"]["content_b64"] == body
        assert bob.request(fetch, attachment)["payload"]["code"] == "attachment_access_denied"
        assert not bob.request(scheduled, {"conversation_id": chat})["payload"]["messages"]
        assert not any(frame["type"] == "message_deliver" and frame["payload"]["message_id"] == address["message_id"]
                       for frame in bob.pending)

    restored = ServerApplication(attachment_dir=attachment_dir, **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        queue, = alice.request(scheduled, {"conversation_id": chat})["payload"]["messages"]
        assert queue["attachment_id"] == attachment["attachment_id"] and queue["formatting"] == formatting
        assert queue.get("document_media") == document_media
        moved = alice.request(MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST, {**address, "scheduled_at_ms": due + 60_000})["payload"]
        assert moved["attachment_id"] == attachment["attachment_id"] and moved["filename"] == form["filename"]
        assert moved.get("document_media") == document_media
        sent = alice.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST, address)["payload"]
        assert not sent["scheduled"] and sent["silent"] and sent["attachment_id"] == attachment["attachment_id"]
        pushed = bob.expect_delivery(address["message_id"])
        assert pushed["formatting"] == formatting and pushed["reply_to_message_id"] == anchor
        assert pushed["attachment_id"] == attachment["attachment_id"] and pushed["mime_type"] == form["mime_type"]
        assert pushed.get("document_media") == document_media
        assert bob.request(fetch, attachment)["payload"]["content_b64"] == body
        assert not alice.request(scheduled, {"conversation_id": chat})["payload"]["messages"]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-scheduled-attachments-") as directory:
        root = Path(directory)
        verify(root / "sqlite-blobs", db_file=str(root / "attachments.sqlite"))
        print("[ok ] SQLite scheduled attachment visibility, caption, reschedule, rollback and delivery")
        verify(root / "json-blobs", state_file=str(root / "attachments.json"))
        print("[ok ] JSON scheduled attachment visibility, caption, reschedule, rollback and delivery")
        animation = {"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000}
        verify(root / "sqlite-media-blobs", document_media=animation, db_file=str(root / "media.sqlite"))
        verify(root / "json-media-blobs", document_media=animation, state_file=str(root / "media.json"))
        print("[ok ] SQLite and JSON document media validation, rollback, reload and push")
        sticker = {
            "kind": "sticker", "width": 64, "height": 64, "duration_ms": 0,
            "sticker": {"format": "webp", "set_kind": "regular", "alt": "\u2605",
                        "set_id": "sample", "premium": False, "text_color": False},
        }
        verify(root / "sqlite-sticker-blobs", document_media=sticker, db_file=str(root / "sticker.sqlite"))
        print("[ok ] SQLite sticker metadata, MIME matching and UTF-8 validation")
        file = {**animation, "kind": "file"}
        verify(root / "sqlite-file-blobs", document_media=file, db_file=str(root / "file.sqlite"))
        verify(root / "json-file-blobs", document_media=file, state_file=str(root / "file.json"))
        print("[ok ] SQLite and JSON retain file presentation, original MIME type and bytes on scheduled delivery")
