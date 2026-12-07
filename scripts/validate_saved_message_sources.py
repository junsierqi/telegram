"""Exercise private Saved source identity through real TCP and durable storage."""

from __future__ import annotations

import json
import sys
import tempfile
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import snapshot
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_contact_batch import seed_users
from scripts.validate_direct_conversations import open_chat
from server.server.app import ServerApplication
from server.server.protocol import MessageType

ORIGIN_FIELDS = ("saved_source_conversation_id", "saved_source_message_id")


def public_only(response: dict) -> None:
    assert isinstance(response, dict), "Expected real public snapshot/payload"
    encoded = json.dumps(response)
    assert not any(name in encoded for name in ORIGIN_FIELDS), "Private Saved origin escaped public payload"


def forward(peer: Peer, source: str, message_id: str, target: str) -> dict:
    result = peer.request(MessageType.MESSAGE_FORWARD, {
        "source_conversation_id": source,
        "source_message_id": message_id,
        "target_conversation_id": target,
        # An untrusted extra field must never become private server authority.
        "saved_source_conversation_id": "foreign_source_fixture",
    })
    assert result["type"] == "message_deliver", result.get("payload", {}).get("code")
    public_only(result)
    return result["payload"]


def verify(**storage) -> None:
    app = ServerApplication(**storage)
    ids = seed_users(app)
    expected = {}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as carol:
        alice.login("alice")
        bob.login("bob")
        carol.login("carol")
        bc = open_chat(bob, ids["carol"])["conversation_id"]
        own = open_chat(carol, ids["carol"])["conversation_id"]
        original = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": "conv_alice_bob", "text": "Original attribution stays Alice",
        })["payload"]
        onward = forward(bob, "conv_alice_bob", original["message_id"], bc)
        saved = forward(carol, bc, onward["message_id"], own)

        def stored(message_id: str, conversation_id: str = own) -> dict:
            return next(item for item in app.state.conversations[conversation_id].messages
                        if item["message_id"] == message_id)

        def origin(message_id: str, source: str, source_message: str) -> None:
            message = stored(message_id)
            assert tuple(message.get(name) for name in ORIGIN_FIELDS) == (source, source_message), (
                "Missing or incorrect immediate Saved source", source, source_message,
            )
            expected[message_id] = (source, source_message)

        origin(saved["message_id"], bc, onward["message_id"])
        assert saved["forwarded_from_conversation_id"] == "conv_alice_bob" != bc
        assert saved["forwarded_from_sender_user_id"] == ids["alice"]
        refused = carol.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": "conv_alice_bob",
            "source_message_id": original["message_id"], "target_conversation_id": own,
        })
        assert refused["type"] == "error" and refused["payload"]["code"] == "conversation_access_denied"
        assert snapshot(bob, own) is None, "Private Saved store became visible to another owner"

        hidden = alice.request(MessageType.FORWARD_PRIVACY_UPDATE_REQUEST, {
            "revision": 0, "audience": "nobody",
        })
        assert hidden["type"] != "error"
        masked = forward(carol, bc, onward["message_id"], own)
        origin(masked["message_id"], bc, onward["message_id"])
        assert masked["forwarded_from_name"] == "Alice"
        assert not masked.get("forwarded_from_sender_user_id") and not masked.get("forwarded_from_conversation_id")
        repeated = forward(carol, own, masked["message_id"], own)
        origin(repeated["message_id"], bc, onward["message_id"])
        assert repeated["forwarded_from_name"] == "Alice"

        attachment = bob.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": bc, "filename": "Owned saved source.txt", "mime_type": "text/plain",
            "size_bytes": 1, "content_b64": "YQ==",
        })
        assert attachment["type"] == "message_deliver"
        attached = forward(carol, bc, attachment["payload"]["message_id"], own)
        origin(attached["message_id"], bc, attachment["payload"]["message_id"])
        assert attached["attachment_id"] == attachment["payload"]["attachment_id"]

        exported = forward(carol, own, repeated["message_id"], bc)
        assert not any(name in stored(exported["message_id"], bc) for name in ORIGIN_FIELDS), (
            "Private Saved source copied into an ordinary chat"
        )
        public_only(snapshot(bob, bc))
        public_only(snapshot(carol, own))

        note = carol.request(MessageType.MESSAGE_SEND, {"conversation_id": own, "text": "My notes"})["payload"]
        copied_note = forward(carol, own, note["message_id"], own)
        assert not any(name in stored(copied_note["message_id"]) for name in ORIGIN_FIELDS), "Invented note origin"
        legacy = forward(carol, bc, onward["message_id"], own)
        # An owned pre-upgrade record fixture: original public attribution is known,
        # but the immediate source was never stored. Do not fabricate a migration.
        for name in ORIGIN_FIELDS:
            stored(legacy["message_id"]).pop(name, None)
        app.state.save_runtime_state()
        legacy_copy = forward(carol, own, legacy["message_id"], own)
        assert not any(name in stored(legacy_copy["message_id"]) for name in ORIGIN_FIELDS), "Guessed legacy origin"

        conversation = app.state.conversations[own]
        before = deepcopy((conversation.messages, conversation.changes, conversation.change_seq))
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned Saved source save failure")):
            failed = carol.request(MessageType.MESSAGE_FORWARD, {
                "source_conversation_id": bc, "source_message_id": onward["message_id"],
                "target_conversation_id": own,
            })
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert (conversation.messages, conversation.changes, conversation.change_seq) == before, (
            "Failed source/message commit changed the Saved store"
        )
        retried = forward(carol, bc, onward["message_id"], own)
        origin(retried["message_id"], bc, onward["message_id"])
        public_only(snapshot(carol, own))

    restored = ServerApplication(**storage)
    records = {item["message_id"]: item for item in restored.state.conversations[own].messages}
    for message_id, wanted in expected.items():
        assert tuple(records[message_id].get(name) for name in ORIGIN_FIELDS) == wanted, "Saved origin not durable"
    assert not any(name in records[legacy_copy["message_id"]] for name in ORIGIN_FIELDS)
    with local_server(restored) as endpoint, Peer(endpoint) as carol, Peer(endpoint) as bob:
        carol.login("carol")
        bob.login("bob")
        public_only(snapshot(carol, own))
        public_only(snapshot(bob, bc))
        assert snapshot(bob, own) is None


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="saved-message-sources-") as directory:
        for label, storage in (("JSON", {"state_file": str(Path(directory) / "runtime.json")}),
                               ("SQLite", {"db_file": str(Path(directory) / "runtime.sqlite3")})):
            verify(**storage)
            print("[ok]", label, "actual nested/hidden/attachment/private/self/legacy/failure/retry/reload Saved origins")


if __name__ == "__main__":
    main()
