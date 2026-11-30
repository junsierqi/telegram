"""Check restrictions on new private messages at receipt and scheduled delivery."""
from base64 import b64decode
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import time
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import AVATAR_FIXTURE, error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    app = ServerApplication(**storage)
    app.auth_service.register(username="customer", password="customer_pw",
                              display_name="Customer", device_id="message-privacy-fixture")
    get, update = MessageType.MESSAGE_PRIVACY_GET_REQUEST, MessageType.MESSAGE_PRIVACY_UPDATE_REQUEST
    send = MessageType.MESSAGE_SEND
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as customer, Peer(endpoint) as companion:
        alice.login("alice")
        customer.login("customer")
        companion.login("alice")
        assert alice.request(get, {})["payload"] == {"audience": "everybody", "revision": 0, "premium": False}
        restrict = {"revision": 0, "audience": "contacts_or_premium"}
        error(alice, update, restrict, "message_privacy_premium_required")
        app.state.account_features[alice.actor] = {"premium": True}
        chat = customer.request(MessageType.CONVERSATION_OPEN_DIRECT_REQUEST, {"target_user_id": alice.actor})
        cid = chat["payload"]["conversation_id"]
        message = {"conversation_id": cid, "text": "Message from a new customer"}
        due = int(time.time() * 1000) + 60_000
        scheduled = customer.request(send, {**message, "scheduled_at_ms": due})
        assert scheduled["payload"]["scheduled"]
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            error(alice, update, restrict, "unknown")
        assert alice.request(get, {})["payload"]["revision"] == 0
        restricted = alice.request(update, restrict)["payload"]
        assert restricted == {**restrict, "revision": 1, "premium": True}
        assert companion.request(get, {})["payload"] == restricted
        assert any(frame["type"] == "message_privacy_changed" and frame["payload"] == restricted for frame in companion.pending)
        error(companion, update, restrict, "message_privacy_conflict")
        error(customer, send, message, "messages_restricted")
        error(customer, send, {**message, "scheduled_at_ms": due}, "messages_restricted")
        error(customer, MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": cid, "caption": "", "filename": "photo.png", "mime_type": "image/png",
            "content_b64": AVATAR_FIXTURE, "size_bytes": len(b64decode(AVATAR_FIXTURE)),
        }, "messages_restricted")
        assert not app.chat_service.release_due_scheduled(now_ms=due)
        assert app.state.conversations[cid].messages[0]["scheduled"]

        app.state.account_features[customer.actor] = {"premium": True}
        assert customer.request(send, message)["type"] == "message_deliver"
        app.state.account_features[customer.actor] = {}
        alice.request(MessageType.CONTACT_ADD, {"target_user_id": customer.actor})
        assert customer.request(send, message)["type"] == "message_deliver"
        alice.request(MessageType.CONTACT_REMOVE, {"target_user_id": customer.actor})
        error(customer, send, message, "messages_restricted")
        assert alice.request(send, {**message, "text": "I have invited this person to chat."})["type"] == "message_deliver"
        assert customer.request(send, message)["type"] == "message_deliver"
        released, = app.chat_service.release_due_scheduled(now_ms=due)
        assert released.message_id == scheduled["payload"]["message_id"]
        alice.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": customer.actor})
        error(customer, send, message, "blocked_by_recipient")
        alice.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": customer.actor})

    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as customer:
        alice.login("alice")
        customer.login("customer")
        assert alice.request(get, {})["payload"] == restricted
        assert customer.request(send, message)["type"] == "message_deliver"
        assert alice.request(update, {"audience": "everybody", "revision": 1})["payload"]["revision"] == 2


if __name__ == "__main__":
    with TemporaryDirectory(prefix="message-privacy-") as tmp:
        verify(db_file=str(Path(tmp) / "messages.sqlite"))
        verify(state_file=str(Path(tmp) / "messages.json"))
    print("[ok] new private message privacy, Premium/contact/initiation gates, scheduling and restart")
