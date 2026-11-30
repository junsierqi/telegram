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


def verify(attachment_dir, **storage):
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
        moved = alice.request(MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST, {**address, "scheduled_at_ms": due + 60_000})["payload"]
        assert moved["attachment_id"] == attachment["attachment_id"] and moved["filename"] == form["filename"]
        sent = alice.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST, address)["payload"]
        assert not sent["scheduled"] and sent["silent"] and sent["attachment_id"] == attachment["attachment_id"]
        pushed = bob.expect_delivery(address["message_id"])
        assert pushed["formatting"] == formatting and pushed["reply_to_message_id"] == anchor
        assert pushed["attachment_id"] == attachment["attachment_id"] and pushed["mime_type"] == "text/plain"
        assert bob.request(fetch, attachment)["payload"]["content_b64"] == body
        assert not alice.request(scheduled, {"conversation_id": chat})["payload"]["messages"]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-scheduled-attachments-") as directory:
        root = Path(directory)
        verify(root / "sqlite-blobs", db_file=str(root / "attachments.sqlite"))
        print("[ok ] SQLite scheduled attachment visibility, caption, reschedule, rollback and delivery")
        verify(root / "json-blobs", state_file=str(root / "attachments.json"))
        print("[ok ] JSON scheduled attachment visibility, caption, reschedule, rollback and delivery")
