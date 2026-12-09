"""Exercise private pin ownership through the real local TCP service."""
from __future__ import annotations

import json
import sys
import time
from contextlib import ExitStack
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error, snapshot
from scripts.validate_connection_resume import Peer, local_server, send
from server.server.app import ServerApplication
from server.server.message_pins import PRIVATE_PIN_USERS_KEY
from server.server.protocol import MessageType

CONVERSATION = "conv_alice_bob"


def pin(peer: Peer, message_id: str, pinned: bool, only_for_me: bool) -> None:
    reply = peer.request(MessageType.MESSAGE_PIN_SCOPED_REQUEST, {
        "conversation_id": CONVERSATION, "message_id": message_id,
        "pinned": pinned, "only_for_me": only_for_me,
    })
    assert reply["type"] == "message_pin_updated", reply.get("payload")
    assert reply["payload"]["pinned"] is pinned


def visible(peer: Peer, message_id: str) -> bool:
    conversation = snapshot(peer, CONVERSATION)
    assert conversation is not None
    encoded = json.dumps(conversation)
    assert PRIVATE_PIN_USERS_KEY not in encoded and "pin_owner_user_id" not in encoded
    return next(message["pinned"] for message in conversation["messages"]
                if message["message_id"] == message_id)


def verify(storage: dict[str, str]) -> None:
    app = ServerApplication(**storage)
    app.auth_service.register(username="charlie", password="charlie_pw",
                              display_name="Outsider", device_id="private-pin-fixture")
    with ExitStack() as stack:
        endpoint = stack.enter_context(local_server(app))
        alice, bob, mirror, outsider = [stack.enter_context(Peer(endpoint)) for _ in range(4)]
        for peer, username in ((alice, "alice"), (bob, "bob"),
                               (mirror, "alice"), (outsider, "charlie")):
            peer.login(username)
        message_id = send(bob, "Private pin ownership")["message_id"]
        target = {"conversation_id": CONVERSATION, "message_id": message_id}
        before = snapshot(bob, CONVERSATION)
        assert before is not None
        pin(alice, message_id, True, True)
        assert visible(alice, message_id) and visible(mirror, message_id)
        assert not visible(bob, message_id)
        assert any(frame["type"] == "message_pin_updated"
                   and frame["payload"]["message_id"] == message_id for frame in mirror.pending)
        assert not any(frame["type"] == "message_pin_updated" for frame in bob.pending)
        delta = bob.request(MessageType.CONVERSATION_SYNC, {
            "cursors": {CONVERSATION: message_id},
            "versions": {CONVERSATION: before["version"]},
        })
        assert delta["type"] == "conversation_sync"
        assert not any(change.get("kind") == "message_pin_updated"
                       for conversation in delta["payload"]["conversations"]
                       for change in conversation.get("changes", []))
        for peer, expected in ((alice, True), (bob, False)):
            export = peer.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})
            assert export["type"] == "account_export_response"
            assert (target in export["payload"].get("private_message_pins", [])) is expected
            assert PRIVATE_PIN_USERS_KEY not in json.dumps(export)

        # An unrelated metadata change builds a generic descriptor and fans it
        # out. Each recipient must still receive their own pin state.
        changed = alice.request(MessageType.AUTO_DELETE_REQUEST, {
            "conversation_id": CONVERSATION, "seconds": 86400,
        })
        assert changed["type"] == "auto_delete_response"
        for peer, expected in ((mirror, True), (bob, False)):
            assert visible(peer, message_id) is expected
            update = next(frame["payload"] for frame in reversed(peer.pending)
                          if frame["type"] == "conversation_updated"
                          and frame["payload"]["conversation_id"] == CONVERSATION)
            assert next(message["pinned"] for message in update["messages"]
                        if message["message_id"] == message_id) is expected
            assert PRIVATE_PIN_USERS_KEY not in json.dumps(update)
            page = peer.request(MessageType.CONVERSATION_SYNC, {
                "history_limits": {CONVERSATION: 1},
            })
            page_conversation = next(row for row in page["payload"]["conversations"]
                                     if row["conversation_id"] == CONVERSATION)
            assert len(page_conversation["messages"]) == 1
            assert page_conversation["messages"][0]["pinned"] is expected

        group = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Pin scope fixture", "participant_user_ids": [bob.actor],
        })["payload"]["conversation_id"]
        grouped = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": group, "text": "Group message",
        })["payload"]["message_id"]
        error(alice, MessageType.MESSAGE_PIN_SCOPED_REQUEST, {
            "conversation_id": group, "message_id": grouped,
            "pinned": True, "only_for_me": True,
        }, "invalid_input_payload")
        error(outsider, MessageType.MESSAGE_PIN_SCOPED_REQUEST,
              {**target, "pinned": True, "only_for_me": True}, "conversation_access_denied")
        for extra in ({"pinned": 1}, {"pinned": "false"}, {"only_for_me": True},
                      {"actor_user_id": bob.actor}):
            error(alice, MessageType.MESSAGE_PIN, {**target, **extra}, "invalid_input_payload")
        for extra in ({}, {"pinned": True}, {"pinned": True, "only_for_me": 1},
                      {"pinned": True, "only_for_me": True, "user_id": bob.actor}):
            error(alice, MessageType.MESSAGE_PIN_SCOPED_REQUEST,
                  {**target, **extra}, "invalid_input_payload")
        assert alice.request(MessageType.MESSAGE_PIN, target)["type"] == "message_pin_updated"
        assert visible(alice, message_id) and visible(bob, message_id)
        pin(alice, message_id, False, True)
        assert not visible(alice, message_id) and visible(bob, message_id)
        pin(alice, message_id, False, False)
        assert not visible(alice, message_id) and not visible(bob, message_id)

        conversation = app.state.conversations[CONVERSATION]
        stored = next(message for message in conversation.messages
                      if message["message_id"] == message_id)
        original = deepcopy(stored)
        original_changes = deepcopy(conversation.changes)
        original_sequence = conversation.change_seq
        save = app.state.save_runtime_state

        def fail_staged_save() -> None:
            if PRIVATE_PIN_USERS_KEY in stored:
                raise OSError("Owned pin storage failure")
            save()

        with patch.object(app.state, "save_runtime_state", side_effect=fail_staged_save):
            error(alice, MessageType.MESSAGE_PIN_SCOPED_REQUEST,
                  {**target, "pinned": True, "only_for_me": True}, "unknown")
        assert stored == original and conversation.changes == original_changes
        assert conversation.change_seq == original_sequence
        assert not visible(alice, message_id) and not visible(bob, message_id)
        pin(alice, message_id, True, True)
        sequence = conversation.change_seq
        pin(alice, message_id, True, True)
        assert conversation.change_seq == sequence
        assert PRIVATE_PIN_USERS_KEY in stored

        # Malformed stored metadata is an explicit fixture-only failure case.
        valid_owners = stored[PRIVATE_PIN_USERS_KEY]
        stored[PRIVATE_PIN_USERS_KEY] = ["not-a-participant"]
        try:
            error(alice, MessageType.MESSAGE_PIN_SCOPED_REQUEST,
                  {**target, "pinned": True, "only_for_me": True}, "unknown")
        finally:
            stored[PRIVATE_PIN_USERS_KEY] = valid_owners
            app.state.save_runtime_state()

        scheduled = send(alice, "Scheduled pin rejection",
                         scheduled_at_ms=int(time.time() * 1000) + 3600000)["message_id"]
        error(alice, MessageType.MESSAGE_PIN_SCOPED_REQUEST, {
            "conversation_id": CONVERSATION, "message_id": scheduled,
            "pinned": True, "only_for_me": True,
        }, "unknown_message")
        hidden = send(alice, "Hidden pin rejection")["message_id"]
        removed = alice.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
            "conversation_id": CONVERSATION, "message_ids": [hidden],
            "for_everyone": False, "request_id": "a" * 32,
        })
        assert removed["type"] == "message_delete_batch_response"
        error(alice, MessageType.MESSAGE_PIN_SCOPED_REQUEST, {
            "conversation_id": CONVERSATION, "message_id": hidden,
            "pinned": True, "only_for_me": True,
        }, "unknown_message")
        deleted = send(alice, "Deleted pin rejection")["message_id"]
        assert alice.request(MessageType.MESSAGE_DELETE, {
            "conversation_id": CONVERSATION, "message_id": deleted,
        })["type"] == "message_deleted"
        error(alice, MessageType.MESSAGE_PIN_SCOPED_REQUEST, {
            "conversation_id": CONVERSATION, "message_id": deleted,
            "pinned": True, "only_for_me": True,
        }, "message_already_deleted")
        invited = alice.request(MessageType.CALL_INVITE_REQUEST, {
            "callee_user_id": bob.actor, "kind": "audio",
        })
        assert invited["type"] == "call_state"
        call_id = invited["payload"]["call_id"]
        assert alice.request(MessageType.CALL_END_REQUEST, {
            "call_id": call_id,
        })["type"] == "call_state"
        calls = alice.request(MessageType.CALL_HISTORY_LIST_REQUEST, {"limit": 100})
        call_message = next(entry["message_id"] for entry in calls["payload"]["entries"]
                            if entry["call_id"] == call_id)
        error(alice, MessageType.MESSAGE_PIN_SCOPED_REQUEST, {
            "conversation_id": CONVERSATION, "message_id": call_message,
            "pinned": True, "only_for_me": True,
        }, "conversation_permission_denied")

    reloaded = ServerApplication(**storage)
    with local_server(reloaded) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert visible(alice, message_id) and not visible(bob, message_id)
        # The pinned message belongs to the surviving account, so deletion must
        # remove only the departing account's private pin metadata.
        deleted = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {
            "password": "alice_pw", "two_fa_code": "",
        })
        assert deleted["type"] == "account_delete_response", deleted.get("type")
        assert not visible(bob, message_id)
        remaining = next(message for message in reloaded.state.conversations[CONVERSATION].messages
                         if message["message_id"] == message_id)
        assert PRIVATE_PIN_USERS_KEY not in remaining
    print("[ok] private pin TCP isolation, mirror sync, delta, export, strict scope, rollback and reload")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="private-message-pins-") as temporary:
        verify({"state_file": str(Path(temporary) / "pins.json")})
        verify({"db_file": str(Path(temporary) / "pins.sqlite")})
