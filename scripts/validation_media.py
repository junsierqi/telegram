"""Positive configured-upload fixtures shared by real service validators."""
from __future__ import annotations

import base64
from typing import TYPE_CHECKING

from server.server.protocol import MessageType

if TYPE_CHECKING:
    from scripts.validate_connection_resume import Peer


def upload_document(
    peer: Peer, *, conversation_id: str, filename: str, mime_type: str,
    contents: bytes, document: dict | None = None, caption: str = "",
    options: dict | None = None, request_id: str = "",
) -> dict:
    configured = dict(options or {})
    if document is not None:
        configured["document_media"] = document
    identity = {"request_id": request_id} if request_id else {}
    initialized = peer.request(
        MessageType.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST if request_id
        else MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST, {
        "conversation_id": conversation_id, "filename": filename,
        "mime_type": mime_type, "total_size_bytes": len(contents),
        "options": configured, **identity,
    })
    assert initialized["type"] == "attachment_upload_init_response", initialized["payload"]
    upload_id = initialized["payload"]["upload_id"]
    chunk_size = 64 * 1024
    for sequence, offset in enumerate(range(0, len(contents), chunk_size)):
        chunk = peer.request(
            MessageType.ATTACHMENT_UPLOAD_CHUNK_ONCE_REQUEST if request_id
            else MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST, {
            "upload_id": upload_id, "sequence": sequence, **identity,
            "content_b64": base64.b64encode(contents[offset:offset + chunk_size]).decode("ascii"),
        })
        assert chunk["type"] == "attachment_upload_chunk_ack", chunk["payload"]
    completed = peer.request(
        MessageType.ATTACHMENT_UPLOAD_COMPLETE_ONCE_REQUEST if request_id
        else MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST, {
        "upload_id": upload_id, "caption": caption, **identity,
    })
    assert completed["type"] == "message_deliver", completed["payload"]
    return completed["payload"]
