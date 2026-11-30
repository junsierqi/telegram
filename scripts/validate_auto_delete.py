"""Check chat auto-delete rules and deadline delivery through the TCP service."""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import error, snapshot
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def check_auto_delete(**storage):
    app = ServerApplication(**storage)
    direct = "conv_alice_bob"
    clock = [app.chat_service._now_ms()]
    operation = MessageType.AUTO_DELETE_REQUEST

    def message(peer, conversation, text):
        result = peer.request(MessageType.MESSAGE_SEND, {"conversation_id": conversation, "text": text})
        assert result["type"] == "message_deliver", result
        return result["payload"]["message_id"]

    with (
        patch.object(app.chat_service, "_now_ms", side_effect=lambda: clock[0]),
        local_server(app) as endpoint,
        Peer(endpoint) as alice,
        Peer(endpoint) as bob,
    ):
        alice.login("alice")
        bob.login("bob")
        seeded = [row["message_id"] for row in snapshot(bob, direct)["messages"] if not row["deleted"]]
        existing = message(alice, direct, "Before enabling auto-delete")
        assert alice.request(operation, {"seconds": 5})["payload"]["seconds"] == 5
        assert bob.request(operation, {})["payload"]["seconds"] == 0
        assert alice.request(operation, {"conversation_id": direct})["payload"]["seconds"] == 0
        group = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "TTL group", "participant_user_ids": [bob.actor],
        })["payload"]["conversation_id"]
        assert snapshot(bob, group)["auto_delete_seconds"] == 5
        override = {"title": "Explicit group timer", "participant_user_ids": [bob.actor], "auto_delete_seconds": 0}
        explicit_group = alice.request(MessageType.CONVERSATION_CREATE, override)["payload"]["conversation_id"]
        assert snapshot(bob, explicit_group)["auto_delete_seconds"] == 0
        error(alice, MessageType.CONVERSATION_CREATE, {**override, "auto_delete_seconds": True}, "invalid_registration_payload")
        channel = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Channel does not inherit private defaults", "peer_kind": "channel",
        })["payload"]["conversation_id"]
        assert snapshot(alice, channel)["auto_delete_seconds"] == 0
        error(alice, operation, {"conversation_ids": [channel]}, "conversation_permission_denied")
        error(bob, operation, {"conversation_id": group, "seconds": 0}, "conversation_permission_denied")
        alice.request(operation, {"seconds": 10})
        error(bob, operation, {"conversation_ids": [direct, group]}, "conversation_permission_denied")
        assert snapshot(alice, direct)["auto_delete_seconds"] == 0
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture storage failure")):
            error(alice, operation, {"conversation_ids": [direct, group]}, "unknown")
        assert snapshot(alice, direct)["auto_delete_seconds"] == 0
        assert snapshot(alice, group)["auto_delete_seconds"] == 5
        assert alice.request(operation, {"conversation_ids": [direct, group]})["payload"]["seconds"] == 10
        assert snapshot(bob, direct)["auto_delete_seconds"] == 10
        assert snapshot(bob, group)["auto_delete_seconds"] == 10
        alice.request(operation, {"seconds": 5})
        alice.request(operation, {"conversation_id": direct, "seconds": 0})
        alice.request(operation, {"conversation_id": group, "seconds": 5})
        saved = open_chat(alice, alice.actor)["conversation_id"]
        error(alice, operation, {"conversation_id": saved, "seconds": 5}, "conversation_permission_denied")
        error(alice, operation, {"conversation_id": direct, "seconds": True}, "invalid_registration_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture storage failure")):
            error(alice, operation, {"conversation_id": direct, "seconds": 10}, "unknown")
        assert snapshot(bob, direct)["auto_delete_seconds"] == 0
        assert alice.request(operation, {"conversation_id": direct, "seconds": 5})["payload"]["seconds"] == 5
        assert snapshot(bob, direct)["auto_delete_seconds"] == 5
        expired = message(alice, direct, "Expired private text")
        attached = alice.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": direct, "filename": "expiry.txt", "size_bytes": 1, "content_b64": "YQ==",
        })["payload"]
        retained_file = alice.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": direct, "filename": "retained.txt", "size_bytes": 1, "content_b64": "Yg==",
        })["payload"]
        forwarded = alice.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": direct, "source_message_id": retained_file["message_id"],
            "target_conversation_id": saved,
        })
        assert forwarded["type"] == "message_deliver"
        alice.request(operation, {"conversation_id": direct, "seconds": 0})
        retained = message(alice, direct, "After turning auto-delete off")
        version = snapshot(bob, direct)["version"]
        when = clock[0] + 5_000
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture storage failure")):
            app.chat_service.expire_messages(now_ms=when)
        assert any(row.get("attachment_id") == attached["attachment_id"] for row in app.state.conversations[direct].messages)
        clock[0] = when
        delivered = set()
        while delivered != {expired, attached["message_id"], retained_file["message_id"]}:
            event = bob.pending.pop(0) if bob.pending else bob.read()
            if event["type"] == "message_deleted":
                delivered.add(event["payload"]["message_id"])
        result = snapshot(bob, direct)
        assert [row["message_id"] for row in result["messages"] if not row["deleted"]] == [*seeded, existing, retained]
        assert all(row["text"] == "" for row in result["messages"] if row["deleted"])
        sync = bob.request(MessageType.CONVERSATION_SYNC, {
            "cursors": {direct: retained}, "versions": {direct: version},
        })["payload"]
        change = next(item for item in sync["conversations"] if item["conversation_id"] == direct)
        assert {(event["kind"], event["message_id"]) for event in change["changes"]} == {
            ("message_deleted", mid) for mid in delivered
        }
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": attached["attachment_id"]}, "unknown_attachment")
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": retained_file["attachment_id"]}, "attachment_access_denied")
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {
            "attachment_id": retained_file["attachment_id"],
        })["payload"]["content_b64"] == "Yg=="
        assert not bob.request(MessageType.MESSAGE_SEARCH_REQUEST, {
            "query": "Expired private text", "conversation_id": direct,
        })["payload"]["results"]
        scheduled = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": group, "text": "New countdown on delivery", "scheduled_at_ms": clock[0] + 10_000,
        })["payload"]["message_id"]
        pending_expiry = message(alice, group, "Countdown persists after restart")

    restored = ServerApplication(**storage)
    with (
        patch.object(restored.chat_service, "_now_ms", side_effect=lambda: clock[0]),
        local_server(restored) as endpoint,
        Peer(endpoint) as alice,
        Peer(endpoint) as bob,
    ):
        alice.login("alice")
        bob.login("bob")
        assert alice.request(operation, {})["payload"]["seconds"] == 5
        assert [row["message_id"] for row in snapshot(bob, group)["messages"]] == [pending_expiry]
        clock[0] += 15_000
        snapshot(bob, group)
        row, = [row for row in restored.state.conversations[group].messages if not row.get("deleted")]
        assert row["message_id"] == scheduled and not row.get("deleted") and row["expires_at_ms"] == clock[0] + 5_000
        assert any(row["message_id"] == pending_expiry and row.get("deleted")
                   for row in restored.state.conversations[group].messages)
        clock[0] += 5_000
        row, = [row for row in snapshot(bob, group)["messages"] if row["message_id"] == scheduled]
        assert row["message_id"] == scheduled and row["deleted"] and not row["text"]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-auto-delete-") as directory:
        check_auto_delete(db_file=str(Path(directory) / "runtime.sqlite3"))
        print("[ok ] SQLite auto-delete defaults, permissions, rollback, deadlines and restart")
        check_auto_delete(state_file=str(Path(directory) / "runtime.json"))
        print("[ok ] JSON auto-delete defaults, permissions, rollback, deadlines and restart")
