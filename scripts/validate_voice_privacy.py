"""Exercise the account's voice privacy from the real socket and upload routes."""
from __future__ import annotations

import base64
import io
import sys
import tempfile
import time
import wave
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    output = io.BytesIO()
    with wave.open(output, "wb") as audio:
        audio.setparams((1, 2, 8000, 0, "NONE", "not compressed"))
        audio.writeframes(bytes(96))
    content = output.getvalue()
    get, update = MessageType.VOICE_PRIVACY_GET_REQUEST, MessageType.VOICE_PRIVACY_SET_REQUEST
    send = MessageType.MESSAGE_SEND_ATTACHMENT
    app = ServerApplication(**storage)
    app.rate_limiter.configure("message_send_attachment", rate=5.0, burst=20)
    app.state.account_features["u_alice"] = {"premium": True}
    request = {"revision": 0, "audience": "nobody", "always": [], "never": []}
    attachment = {"conversation_id": "conv_alice_bob", "content_b64": base64.b64encode(content).decode("ascii"),
                  "filename": "voice-message.wav", "mime_type": "audio/wav", "size_bytes": len(content)}

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as companion:
        alice.login("alice")
        bob.login("bob")
        second = companion.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "voice-privacy-companion",
        })["payload"]
        companion.credential, companion.actor = second["session_id"], second["user_id"]
        assert alice.request(get, {})["payload"]["audience"] == "everybody"
        error(bob, update, request, "conversation_permission_denied")
        error(alice, update, {**request, "always": ["u_bob"], "never": ["u_bob"]}, "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            error(alice, update, request, "unknown")
        assert alice.request(get, {})["payload"]["revision"] == 0
        nobody = alice.request(update, request)["payload"]
        assert nobody["audience"] == "nobody" and nobody["revision"] == 1
        assert companion.request(get, {})["payload"] == nobody
        assert any(push["type"] == "voice_privacy_changed" and push["payload"] == nobody for push in companion.pending)
        error(companion, update, request, "voice_privacy_conflict")

        before = set(app.state.attachments)
        error(bob, send, attachment, "voice_messages_restricted")
        error(bob, send, {**attachment, "filename": "video-message.mp4", "mime_type": "video/mp4"}, "voice_messages_restricted")
        assert set(app.state.attachments) == before
        assert bob.request(send, {**attachment, "filename": "song.wav"})["type"] == "message_deliver"
        granted = alice.request(update, {**request, "revision": 1, "always": ["u_bob"]})["payload"]
        assert granted["revision"] == 2
        assert bob.request(send, attachment)["type"] == "message_deliver"
        contacts = alice.request(update, {**request, "revision": 2, "audience": "contacts"})["payload"]
        assert contacts["revision"] == 3
        error(bob, send, attachment, "voice_messages_restricted")
        app.contacts_service.add(owner_user_id="u_alice", target_user_id="u_bob")
        assert bob.request(send, attachment)["type"] == "message_deliver"
        upload = bob.request(MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST, {
            "conversation_id": attachment["conversation_id"], "filename": attachment["filename"],
            "mime_type": attachment["mime_type"], "total_size_bytes": len(content),
            "options": {"scheduled_at_ms": int(time.time() * 1000) + 120_000},
        })["payload"]["upload_id"]
        assert bob.request(MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST, {
            "upload_id": upload, "sequence": 0, "content_b64": attachment["content_b64"],
        })["type"] == "attachment_upload_chunk_ack"
        queued = bob.request(MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST, {"upload_id": upload, "caption": ""})["payload"]
        scheduled = {"conversation_id": attachment["conversation_id"], "message_id": queued["message_id"]}
        assert queued["scheduled"]
        denied = alice.request(update, {**request, "revision": 3, "audience": "everybody", "never": ["u_bob"]})["payload"]
        assert denied["revision"] == 4
        error(bob, send, attachment, "voice_messages_restricted")
        error(bob, MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST, scheduled, "voice_messages_restricted")

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"] == denied
        assert bob.request(get, {})["payload"]["never"] == []
        error(bob, send, attachment, "voice_messages_restricted")
        assert alice.request(update, {**request, "revision": 4, "audience": "everybody"})["payload"]["revision"] == 5
        assert bob.request(send, attachment)["type"] == "message_deliver"
        assert not bob.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST, scheduled)["payload"]["scheduled"]
        assert alice.expect_delivery(queued["message_id"])["attachment_id"] == queued["attachment_id"]
        assert alice.request(update, {**request, "revision": 5, "always": ["u_bob"]})["payload"]["revision"] == 6
        restored.account_lifecycle_service.delete("u_bob", password="bob_pw")
        after_deletion = alice.request(get, {})["payload"]
        assert after_deletion["revision"] == 7 and after_deletion["always"] == []


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-voice-privacy-") as directory:
        verify(db_file=str(Path(directory) / "voice_privacy.sqlite"))
        print("[ok ] SQLite voice privacy, live devices, document exception, contacts and restart")
        verify(state_file=str(Path(directory) / "voice_privacy.json"))
        print("[ok ] JSON voice privacy, live devices, document exception, contacts and restart")
