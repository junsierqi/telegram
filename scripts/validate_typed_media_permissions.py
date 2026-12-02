"""Check media send rights from normalized document types over the real socket."""
from __future__ import annotations

import base64
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_sticker_library import DOCUMENT, WEBP
from scripts.validate_stories import png
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.group_policy import GroupPermission


def verify(**storage: str) -> None:
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        created = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Typed media permissions", "participant_user_ids": ["u_bob"],
        })
        assert created["type"] == "conversation_updated", created
        group = created["payload"]["conversation_id"]

        def allow(permission: GroupPermission) -> None:
            current = alice.request(MessageType.GROUP_POLICY_REQUEST, {"conversation_id": group})["payload"]
            changed = alice.request(MessageType.GROUP_POLICY_REQUEST, {
                "conversation_id": group, "allowed": int(permission), "slowmode_seconds": 0,
                "revision": current["revision"],
            })
            assert changed["type"] == "group_policy_response", changed

        def upload(filename: str, mime: str, content: bytes, document: dict,
                   *, conversation: str = group, scheduled: bool = False) -> dict:
            options = {"document_media": document}
            if scheduled:
                options["scheduled_at_ms"] = int(time.time() * 1000) + 60000
            initialized = bob.request(MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST, {
                "conversation_id": conversation, "filename": filename, "mime_type": mime,
                "total_size_bytes": len(content), "options": options,
            })
            assert initialized["type"] == "attachment_upload_init_response", initialized
            upload_id = initialized["payload"]["upload_id"]
            chunked = bob.request(MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST, {
                "upload_id": upload_id, "sequence": 0,
                "content_b64": base64.b64encode(content).decode("ascii"),
            })
            assert chunked["type"] == "attachment_upload_chunk_ack", chunked
            return bob.request(MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST, {
                "upload_id": upload_id, "caption": "",
            })

        fixtures = Path(__file__).resolve().parent.parent / "client/src/animation/tests/fixtures"
        cases = [
            ("image.png", "image/png", png(), {"kind": "file"}, GroupPermission.FILE, GroupPermission.PHOTO),
            ("voice-message.wav", "audio/wav", b"opaque audio permission fixture", {"kind": "file"},
             GroupPermission.FILE, GroupPermission.VOICE),
            ("animation.mp4", "video/mp4", b"opaque animation permission fixture", {"kind": "animation"},
             GroupPermission.GIF, GroupPermission.VIDEO),
            ("smile.webp", "image/webp", WEBP, DOCUMENT, GroupPermission.GIF, GroupPermission.PHOTO),
        ]
        for filename, mime, sticker_format in (
            ("moving_square.tgs", "application/x-tgsticker", "tgs"),
            ("transparent.webm", "video/webm", "webm"),
        ):
            document = {**DOCUMENT, "sticker": {**DOCUMENT["sticker"], "format": sticker_format}}
            cases.append((filename, mime, (fixtures / filename).read_bytes(), document,
                          GroupPermission.GIF, GroupPermission.VIDEO))
        for filename, mime, content, document, allowed, denied in cases:
            allow(allowed)
            sent = upload(filename, mime, content, document)
            assert sent["type"] == "message_deliver", (filename, sent)
            forward = {"source_conversation_id": group,
                       "source_message_id": sent["payload"]["message_id"],
                       "target_conversation_id": group}
            forwarded = bob.request(MessageType.MESSAGE_FORWARD, forward)
            assert forwarded["type"] == "message_deliver", forwarded
            assert forwarded["payload"]["document_media"] == sent["payload"]["document_media"]
            allow(denied)
            before = set(app.state.attachments)
            messages_before = len(app.state.conversations[group].messages)
            rejected = upload(filename, mime, content, document)
            assert rejected["type"] == "error" and rejected["payload"]["code"] == "group_send_forbidden", rejected
            assert set(app.state.attachments) == before
            assert len(app.state.conversations[group].messages) == messages_before
            rejected_forward = bob.request(MessageType.MESSAGE_FORWARD, forward)
            assert rejected_forward["type"] == "error"
            assert rejected_forward["payload"]["code"] == "group_send_forbidden"
            assert len(app.state.conversations[group].messages) == messages_before

        allow(GroupPermission.GIF)
        queued = upload("smile.webp", "image/webp", WEBP, DOCUMENT, scheduled=True)
        assert queued["type"] == "message_deliver" and queued["payload"]["scheduled"], queued
        target = {"conversation_id": group, "message_id": queued["payload"]["message_id"]}
        allow(GroupPermission.PHOTO)
        rejected = bob.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST, target)
        assert rejected["type"] == "error" and rejected["payload"]["code"] == "group_send_forbidden", rejected
        allow(GroupPermission.GIF)
        delivered = bob.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST, target)
        assert delivered["type"] == "message_deliver" and not delivered["payload"]["scheduled"], delivered

        privacy = alice.request(MessageType.VOICE_PRIVACY_SET_REQUEST, {
            "revision": 0, "audience": "nobody", "always": [], "never": [],
        })
        assert privacy["type"] == "voice_privacy_response", privacy
        plain_file = upload("voice-message.wav", "audio/wav", b"opaque file permission fixture",
                            {"kind": "file"}, conversation="conv_alice_bob")
        assert plain_file["type"] == "message_deliver", plain_file
        voice = bob.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": "conv_alice_bob", "filename": "voice-message.wav",
            "mime_type": "audio/wav", "content_b64": "ZmlsZQ==", "size_bytes": 4,
        })
        assert voice["type"] == "error" and voice["payload"]["code"] == "voice_messages_restricted", voice
    restored = ServerApplication(**storage)
    row = next(message for message in restored.state.conversations[group].messages
               if message["message_id"] == queued["payload"]["message_id"])
    assert row["document_media"]["kind"] == "sticker" and not row.get("scheduled")


if __name__ == "__main__":
    for mode in ("sqlite", "json"):
        with tempfile.TemporaryDirectory(prefix="typed-media-permissions-") as temporary:
            root = Path(temporary)
            storage = {"db_file": str(root / "state.sqlite")} if mode == "sqlite" else {"state_file": str(root / "state.json")}
            verify(attachment_dir=str(root / "blobs"), **storage)
            print(f"[ok] {mode}: typed files/stickers/animations, denied-write rollback, delivery recheck and restart")
