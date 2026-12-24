"""Exercise group mention authority, independent receipts and durable viewer privacy."""
from __future__ import annotations

from contextlib import ExitStack
from copy import deepcopy
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch
from urllib.parse import quote

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import snapshot
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_group_pin_notifications import notify, send
from scripts.validate_message_media_read import receipt, upload
from server.server.app import ServerApplication
from server.server.message_mentions import MENTION_READ_USERS, MENTION_USERS, initialize_mentions
from server.server.protocol import MessageType
from server.server.state import ConversationRecord, UserRecord


def verify_public_identity_fixture() -> None:
    legacy_id = "u_phone_15551234567"
    users = {
        "sender": UserRecord("sender", "alice", "", "Alice"),
        legacy_id: UserRecord(legacy_id, "phone:+15551234567", "", "Contact"),
    }
    assert users[legacy_id].public_user_id == ""
    conversation = ConversationRecord("legacy-group", ["sender", legacy_id], peer_kind="group")
    row = {"sender_user_id": "sender", "text": "Contact", "formatting": {
        "spans": [{"offset": 0, "length": 7, "tags": "mention://" + quote(legacy_id, safe="")}],
        "blocks": [],
    }}
    initialize_mentions(conversation, row, users, ())
    assert row[MENTION_USERS] == [], "A private phone-derived identifier became a public mention"
    reply = {"sender_user_id": "sender", "text": "Reply", "reply_to_message_id": "original"}
    initialize_mentions(conversation, reply, users,
                        ({"message_id": "original", "sender_user_id": legacy_id},))
    assert reply[MENTION_USERS] == [legacy_id], "Actual reply authority depended on a public handle"
    pin = {"sender_user_id": "sender", "text": "Pinned a message",
           "pin_action": {"message_id": "original", "notify_members": True}}
    initialize_mentions(conversation, pin, users, ())
    assert pin[MENTION_USERS] == [legacy_id], "Group notify-all excluded an existing member"


def status(peer: Peer, conversation: str, identifier: str) -> dict:
    result = snapshot(peer, conversation)
    assert result is not None
    serialized = json.dumps(result)
    assert MENTION_USERS not in serialized and MENTION_READ_USERS not in serialized
    return next(row["mention_status"] for row in result["messages"]
                if row["message_id"] == identifier)


def read(peer: Peer, conversation: str, identifiers: list[str], code: str = "") -> dict:
    result = peer.request(MessageType.MESSAGE_MENTIONS_READ_REQUEST, {
        "conversation_id": conversation, "message_ids": identifiers,
    })
    if code:
        assert result["type"] == "error" and result["payload"]["code"] == code, result
    else:
        assert result["type"] == "message_mentions_read_response", result
        assert result["payload"]["mention_state"]["user_id"] == peer.actor
    return result


def verify(storage: dict[str, str]) -> None:
    app = ServerApplication(**storage)
    # This feature sequence sends 11 messages without a guaranteed token refill.
    app.rate_limiter.configure("message_send", rate=5.0, burst=12)
    app.auth_service.register(username="charlie", password="charlie_pw", display_name="Charlie",
                              device_id="mention-registration")
    with ExitStack() as stack:
        endpoint = stack.enter_context(local_server(app))
        alice, bob, mirror, charlie = [stack.enter_context(Peer(endpoint)) for _ in range(4)]
        for peer, username in ((alice, "alice"), (bob, "bob"), (mirror, "bob"), (charlie, "charlie")):
            peer.login(username)
        created = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Mention authority", "participant_user_ids": [bob.actor, charlie.actor],
        })
        assert created["type"] == "conversation_updated", created
        cid = created["payload"]["conversation_id"]
        conversation = app.state.conversations[cid]
        assert snapshot(bob, cid) is not None
        assert any(frame["type"] == "conversation_updated"
                   and frame["payload"]["mention_state"]["user_id"] == bob.actor
                   for frame in bob.pending), "Conversation push reused another viewer's private state"
        first = send(alice, cid, "Hello @bob, @charlie and @alice")
        assert status(bob, cid, first)["unread"] is True
        assert status(charlie, cid, first)["mentioned"] is True
        assert status(alice, cid, first)["mentioned"] is False
        before = snapshot(bob, cid)
        assert before["mention_state"]["unread_count"] == 1
        # Inbox reads do not acknowledge message contents.
        assert bob.request(MessageType.MESSAGE_READ, {
            "conversation_id": cid, "message_id": first,
        })["type"] == "message_read_update"
        assert status(bob, cid, first)["unread"] is True
        markers = dict(conversation.read_markers)
        original = deepcopy(conversation.messages)
        sequence, changes = conversation.change_seq, deepcopy(conversation.changes)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("mention writer fixture")):
            read(bob, cid, [first], "unknown")
        assert conversation.messages == original
        assert conversation.change_seq == sequence and conversation.changes == changes
        read(bob, cid, [first])
        assert status(mirror, cid, first)["unread"] is False
        assert status(charlie, cid, first)["unread"] is True
        assert conversation.read_markers == markers
        sequence = conversation.change_seq
        read(bob, cid, [first])
        assert conversation.change_seq == sequence
        for ids in ([], [first, first], [None], [True], ["x"] * 101):
            read(bob, cid, ids, "invalid_input_payload")
        spoofed = bob.request(MessageType.MESSAGE_MENTIONS_READ_REQUEST, {
            "conversation_id": cid, "message_ids": [first], "user_id": charlie.actor,
        })
        assert spoofed["type"] == "error" and spoofed["payload"]["code"] == "invalid_input_payload"
        # Full-batch validation prevents a valid first row from being partly consumed.
        second = send(alice, cid, "Again @bob")
        read(bob, cid, [second, "foreign-opaque-id"], "unknown_message")
        assert status(bob, cid, second)["unread"] is True
        # Alias changes never reparse accepted historical messages.
        app.auth_service.update_profile_username(bob.actor, "renamed_bob")
        assert status(bob, cid, second)["unread"] is True
        old_alias = send(alice, cid, "Old @bob")
        assert status(bob, cid, old_alias)["mentioned"] is False
        new_alias = send(alice, cid, "New @renamed_bob")
        assert status(bob, cid, new_alias)["unread"] is True
        for text in ("a@renamed_bob.example", "https://example.test/@renamed_bob", "x@renamed_bob"):
            identifier = send(alice, cid, text)
            assert status(bob, cid, identifier)["mentioned"] is False
        formatted = alice.request(MessageType.MESSAGE_SEND_FORMATTED, {
            "conversation_id": cid, "text": "😀 @renamed_bob",
            "formatting": {"spans": [{"offset": 3, "length": 12, "tags": "`"}], "blocks": []},
        })
        assert formatted["type"] == "message_deliver", formatted
        assert status(bob, cid, formatted["payload"]["message_id"])["mentioned"] is False
        reply_target = send(bob, cid, "Actual reply author")
        reply = send(alice, cid, "Reply without a handle", reply_to_message_id=reply_target)
        assert status(bob, cid, reply)["unread"] is True
        notify(alice, cid, reply_target, False)
        pin = next(row for row in snapshot(bob, cid)["messages"] if row.get("pin_action"))
        assert pin["mention_status"]["mentioned"] is False
        assert alice.request(MessageType.MESSAGE_PIN, {
            "conversation_id": cid, "message_id": reply_target, "pinned": False,
        })["type"] == "message_pin_updated"
        notify(alice, cid, reply_target, True)
        pin = [row for row in snapshot(bob, cid)["messages"] if row.get("pin_action")][-1]
        assert pin["mention_status"]["unread"] is True and pin["mention_status"]["pinned"] is True
        exported = bob.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})
        assert exported["type"] == "account_export_response"
        assert MENTION_USERS not in json.dumps(exported) and MENTION_READ_USERS not in json.dumps(exported)
        explicit = alice.request(MessageType.MESSAGE_SEND_FORMATTED, {
            "conversation_id": cid, "text": "😀 Bob",
            "formatting": {"spans": [{"offset": 3, "length": 3,
                                      "tags": "mention://" + quote(bob.actor, safe="")}], "blocks": []},
        })
        assert explicit["type"] == "message_deliver", explicit
        assert status(bob, cid, explicit["payload"]["message_id"])["unread"]
        editable = send(alice, cid, "Stable @renamed_bob")
        read(bob, cid, [editable])
        for text, mentioned, unread in (("Keep @renamed_bob and @charlie", True, False),
                                         ("Only @charlie", False, False),
                                         ("Re-add @renamed_bob", True, True)):
            result = alice.request(MessageType.MESSAGE_EDIT, {
                "conversation_id": cid, "message_id": editable, "text": text,
            })
            assert result["type"] == "message_edited", result
            projected = status(bob, cid, editable)
            assert projected["mentioned"] is mentioned and projected["unread"] is unread
        voice = upload(alice, cid, "voice", reply_to_message_id=reply_target)
        assert status(bob, cid, voice["message_id"])["unread"]
        read(bob, cid, [voice["message_id"]], "invalid_input_payload")
        snapshot(mirror, cid)
        before_voice_read = snapshot(bob, cid)["mention_state"]["unread_count"]
        bob.pending.clear()
        mirror.pending.clear()
        receipt(bob, cid, voice)
        assert status(mirror, cid, voice["message_id"])["unread"] is False
        for viewer in (bob, mirror):
            assert any(
                frame["type"] == "conversation_mentions_updated"
                and frame["payload"]["mention_state"]["user_id"] == bob.actor
                and frame["payload"]["mention_state"]["unread_count"] == before_voice_read - 1
                and any(row["message_id"] == voice["message_id"]
                        and row["mention_status"]["unread"] is False
                        for row in frame["payload"]["messages"])
                for frame in viewer.pending
            ), "Media reader and other owning SIDs must both receive their private mention state"
        reloaded = ServerApplication(**storage)
        rows = reloaded.state.conversations[cid].messages
        assert bob.actor in next(row for row in rows if row["message_id"] == first)[MENTION_READ_USERS]
        assert bob.actor in next(row for row in rows if row["message_id"] == second)[MENTION_USERS]
    print("group mention authority/receipt/privacy/reload ok", next(iter(storage)))


if __name__ == "__main__":
    verify_public_identity_fixture()
    with TemporaryDirectory(prefix="telegram-mentions-") as directory:
        root = Path(directory)
        for key, filename in (("state_file", "state.json"), ("db_file", "state.sqlite")):
            verify({key: str(root / filename)})
