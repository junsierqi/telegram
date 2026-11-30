"""Exercise forward attribution, delivery and stored history with real accounts."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server, send
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    app = ServerApplication(**storage)
    app.auth_service.register(username="forward_recipient", password="forward_recipient_pw",
                              display_name="Recipient", device_id="forward-fixture")
    get = MessageType.FORWARD_PRIVACY_GET_REQUEST
    update = MessageType.FORWARD_PRIVACY_UPDATE_REQUEST
    original_chat = "conv_alice_bob"

    def open_chat(peer, target):
        response = peer.request(MessageType.CONVERSATION_OPEN_DIRECT_REQUEST, {"target_user_id": target})
        assert response["type"] != "error", response
        return response["payload"]["conversation_id"]

    def forward(peer, source_chat, source_message, target):
        response = peer.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": source_chat, "source_message_id": source_message, "target_conversation_id": target,
        })
        assert response["type"] == "message_deliver", response
        return response["payload"]

    def check_hidden(message):
        assert message["forwarded_from_name"] == "Alice"
        assert all(not message[key] for key in ("forwarded_from_sender_user_id", "forwarded_from_conversation_id",
                                                "forwarded_from_message_id"))

    def history(peer, conversation):
        result = peer.request(MessageType.CONVERSATION_SYNC, {})
        return next(row["messages"] for row in result["payload"]["conversations"] if row["conversation_id"] == conversation)

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as recipient:
        alice.login("alice")
        bob.login("bob")
        recipient.login("forward_recipient")
        target = open_chat(bob, recipient.actor)
        onward = open_chat(recipient, alice.actor)
        original = send(alice, "A forwarded message with private attribution")
        origin_id = original["message_id"]
        public = forward(bob, original_chat, origin_id, target)
        assert public["forwarded_from_sender_user_id"] == alice.actor
        assert public["forwarded_from_message_id"] == origin_id
        repeated = forward(recipient, target, public["message_id"], onward)
        assert repeated["forwarded_from_sender_user_id"] == alice.actor and repeated["forwarded_from_message_id"] == origin_id

        draft = {"revision": 0, "audience": "contacts"}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            error(alice, update, draft, "unknown")
        assert alice.request(get, {})["payload"]["audience"] == "everybody"
        alice.request(update, draft)
        error(alice, update, draft, "forward_privacy_conflict")
        hidden = forward(bob, original_chat, origin_id, target)
        check_hidden(hidden)
        recipient.request(get, {})
        delivery = next(frame["payload"] for frame in reversed(recipient.pending)
                        if frame["type"] == "message_deliver" and frame["payload"]["message_id"] == hidden["message_id"])
        check_hidden(delivery)
        check_hidden(next(row for row in history(recipient, target) if row["message_id"] == hidden["message_id"]))
        # Restricting future forwards leaves previously delivered attribution intact.
        assert next(row for row in history(recipient, target)
                    if row["message_id"] == public["message_id"])["forwarded_from_sender_user_id"] == alice.actor

        allowed = alice.request(update, {"revision": 1, "audience": "nobody", "always": [bob.actor]})["payload"]
        assert forward(bob, original_chat, origin_id, target)["forwarded_from_sender_user_id"] == alice.actor
        check_hidden(forward(recipient, target, hidden["message_id"], onward))
        assert recipient.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": original_chat, "source_message_id": origin_id, "target_conversation_id": onward,
        })["type"] == "error"

    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as recipient:
        alice.login("alice")
        recipient.login("forward_recipient")
        assert alice.request(get, {})["payload"] == allowed
        check_hidden(next(row for row in history(recipient, target) if row["message_id"] == hidden["message_id"]))


if __name__ == "__main__":
    with TemporaryDirectory(prefix="forward-privacy-") as tmp:
        verify(db_file=str(Path(tmp) / "forward.sqlite"))
        verify(state_file=str(Path(tmp) / "forward.json"))
    print("[ok] forward privacy, no private source identifiers, reforwarding, rollback and restart")
