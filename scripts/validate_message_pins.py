"""Exercise authoritative pinned subsets and atomic clearing over the real TCP API."""
from __future__ import annotations

import sys
import time
from contextlib import ExitStack
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_group_pin_notifications import send as send_message
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.rate_limiter import DEFAULT_LIMITS
from server.server.services.group_policy import GroupPermission


def send(peer: Peer, conversation: str, text: str, **options: Any) -> str:
    # Positive pin checks must not depend on storage or runner speed for refill.
    time.sleep(1.0 / DEFAULT_LIMITS["message_send"].rate)
    return send_message(peer, conversation, text, **options)


def query(peer: Peer, conversation: str, **options: Any) -> dict[str, Any]:
    response = peer.request(MessageType.MESSAGE_PINS_REQUEST, {
        "conversation_id": conversation, **options,
    })
    assert response["type"] == "message_pins_response", response
    return response["payload"]


def set_pin(peer: Peer, conversation: str, message: str, **options: Any) -> None:
    response = peer.request(
        MessageType.MESSAGE_PIN_SCOPED_REQUEST if "only_for_me" in options else MessageType.MESSAGE_PIN,
        {"conversation_id": conversation, "message_id": message, "pinned": True, **options},
    )
    assert response["type"] == "message_pin_updated", response


def verify(storage: dict[str, str]) -> None:
    app = ServerApplication(**storage)
    with ExitStack() as stack:
        endpoint = stack.enter_context(local_server(app))
        alice, bob, mirror = [stack.enter_context(Peer(endpoint)) for _ in range(3)]
        alice.login("alice")
        bob.login("bob")
        mirror.login("alice")
        conversation = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Authoritative pinned history", "participant_user_ids": [bob.actor],
        })["payload"]["conversation_id"]
        empty = query(alice, conversation)
        assert empty["count"] == 0 and empty["selected_index"] == -1
        assert empty["selected_message"] is None and empty["can_manage"] is True
        identifiers = [send(alice if index % 2 == 0 else bob, conversation, f"{'match' if index % 2 else 'other'} pin {index}")
                       for index in range(9)]
        for identifier in identifiers:
            set_pin(alice, conversation, identifier)
        newest = query(alice, conversation, limit=3)
        assert newest["count"] == newest["matched_count"] == 9
        assert newest["start_index"] == 6 and newest["selected_index"] == 8
        assert newest["selected_message"]["message_id"] == identifiers[-1]
        assert newest["top_message_id"] == identifiers[-1]
        assert newest["oldest_message_id"] == identifiers[0]
        assert [row["message_id"] for row in newest["conversation"]["messages"]] == identifiers[6:]
        assert all(row["pinned"] is True for row in newest["conversation"]["messages"])
        token = newest["page_token"]
        older = query(alice, conversation, before_message_id=identifiers[6], limit=3, expected_token=token)
        assert older["start_index"] == 3
        assert [row["message_id"] for row in older["conversation"]["messages"]] == identifiers[3:6]
        newer = query(alice, conversation, after_message_id=identifiers[5], limit=3, expected_token=token)
        assert newer["start_index"] == 6
        anchored = query(alice, conversation, around_message_id=identifiers[4], include_anchor=False, limit=2)
        assert anchored["selected_index"] == 3 and anchored["target_is_old"] is True
        assert anchored["target_can_pin"] is True and anchored["target_pinned"] is True
        assert anchored["selected_message"]["message_id"] == identifiers[3]
        filtered = query(alice, conversation, text_query="MATCH", limit=2)
        assert filtered["count"] == 9 and filtered["matched_count"] == 4
        assert all("match" in row["text"] for row in filtered["conversation"]["messages"])
        assert filtered["state_token"] == newest["state_token"]
        assert filtered["page_token"] != token
        by_sender = query(alice, conversation, sender_user_id=bob.actor)
        assert by_sender["count"] == 9 and by_sender["matched_count"] == 4
        assert all(row["sender_user_id"] == bob.actor for row in by_sender["conversation"]["messages"])
        date = anchored["selected_message"]["created_at_ms"]
        by_date = query(alice, conversation, around_created_at_ms=date)
        assert by_date["selected_message"]["created_at_ms"] <= date
        assert by_date["target_can_pin"] is False and by_date["target_is_old"] is False
        assert query(mirror, conversation)["state_token"] == newest["state_token"]
        assert query(bob, conversation)["state_token"] != newest["state_token"]
        for options in ({"limit": True}, {"limit": 0}, {"include_anchor": 1},
                        {"text_query": "x" * 257}, {"unexpected": True},
                        {"around_message_id": identifiers[0], "after_message_id": identifiers[1]},
                        {"before_message_id": identifiers[1]}, {"expected_token": "z" * 64},
                        {"sender_user_id": 1}, {"around_created_at_ms": True},
                        {"around_created_at_ms": -1}, {"around_created_at_ms": 1, "around_message_id": identifiers[0]}):
            error(alice, MessageType.MESSAGE_PINS_REQUEST,
                  {"conversation_id": conversation, **options}, "invalid_input_payload")
        extra = send(alice, conversation, "New pin while confirmation is open")
        set_pin(alice, conversation, extra)
        error(alice, MessageType.MESSAGE_PINS_REQUEST, {
            "conversation_id": conversation, "before_message_id": identifiers[6], "expected_token": token,
        }, "message_pins_conflict")
        clear = {"conversation_id": conversation, "expected_token": newest["state_token"], "expected_count": 9}
        error(alice, MessageType.MESSAGE_PINS_CLEAR_REQUEST, clear, "message_pins_conflict")
        current = query(alice, conversation)
        clear.update(expected_token=current["state_token"], expected_count=10)
        stored = app.state.conversations[conversation]
        previous = deepcopy((stored.messages, stored.change_seq, stored.changes))
        save = app.state.save_runtime_state
        staged = False

        def fail_staged_clear() -> None:
            nonlocal staged
            if stored.change_seq > previous[1] and not any(row.get("pinned") for row in stored.messages):
                staged = True
                raise OSError("injected pin persistence failure after the mutation")
            save()

        with patch.object(app.state, "save_runtime_state", side_effect=fail_staged_clear):
            error(alice, MessageType.MESSAGE_PINS_CLEAR_REQUEST, clear, "unknown")
        assert staged, "The failure fixture did not reach the staged pin mutation"
        assert (stored.messages, stored.change_seq, stored.changes) == previous
        assert query(alice, conversation)["state_token"] == current["state_token"]
        policy = alice.request(MessageType.GROUP_POLICY_REQUEST, {"conversation_id": conversation})["payload"]
        assert alice.request(MessageType.GROUP_POLICY_REQUEST, {
            "conversation_id": conversation, "allowed": int(policy["allowed"] & ~GroupPermission.PIN),
            "slowmode_seconds": policy["slowmode_seconds"], "revision": policy["revision"],
        })["type"] == "group_policy_response"
        assert query(bob, conversation)["can_manage"] is False
        error(bob, MessageType.MESSAGE_PINS_CLEAR_REQUEST, clear, "conversation_permission_denied")
        response = alice.request(MessageType.MESSAGE_PINS_CLEAR_REQUEST, clear)
        assert response["type"] == "message_pins_clear_response", response
        assert response["payload"]["affected_count"] == 10 and response["payload"]["remaining_count"] == 0
        assert alice.request(MessageType.MESSAGE_PINS_CLEAR_REQUEST, clear)["payload"]["affected_count"] == 0
        assert query(bob, conversation)["count"] == 0

        private = "conv_alice_bob"
        own = send(alice, private, "Alice private pin")
        partner = send(bob, private, "Bob private pin")
        set_pin(alice, private, own, only_for_me=True)
        set_pin(bob, private, partner, only_for_me=True)
        own_state = query(alice, private)
        assert own_state["count"] == 1 and own_state["top_message_id"] == own
        assert query(bob, private)["top_message_id"] == partner
        response = alice.request(MessageType.MESSAGE_PINS_CLEAR_REQUEST, {
            "conversation_id": private, "expected_token": own_state["state_token"], "expected_count": 1,
        })
        assert response["type"] == "message_pins_clear_response", response
        assert query(alice, private)["count"] == 0
        assert query(bob, private)["count"] == 1
        assert all("private_pin_user_ids" not in row for row in query(bob, private)["conversation"]["messages"])
        saved = open_chat(alice, alice.actor)["conversation_id"]
        saved_ids = [send(alice, saved, f"Saved pin {index}") for index in range(3)]
        assert all(identifier.startswith("msg_saved_") for identifier in saved_ids)
        for identifier in saved_ids:
            set_pin(alice, saved, identifier)
        ordered = query(alice, saved, limit=3)
        assert [row["message_id"] for row in ordered["conversation"]["messages"]] == saved_ids
        previous = query(alice, saved, around_message_id=saved_ids[2], include_anchor=False)
        assert previous["selected_message"]["message_id"] == saved_ids[1]
        error(bob, MessageType.MESSAGE_PINS_REQUEST, {"conversation_id": saved}, "conversation_access_denied")
        assert alice.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
            "conversation_id": saved, "message_ids": [saved_ids[0]], "for_everyone": False,
            "request_id": "b" * 32,
        })["type"] == "message_delete_batch_response"
        assert query(alice, saved)["count"] == 2
        error(alice, MessageType.MESSAGE_PINS_REQUEST, {
            "conversation_id": saved, "around_message_id": saved_ids[0],
        }, "unknown_message")
        assert alice.request(MessageType.MESSAGE_DELETE, {
            "conversation_id": saved, "message_id": saved_ids[1],
        })["type"] == "message_deleted"
        assert query(alice, saved)["count"] == 1
        removed = query(alice, saved, around_message_id=saved_ids[1])
        assert removed["target_can_pin"] is False and removed["target_pinned"] is False
        scheduled = send(alice, saved, "Future note", scheduled_at_ms=int(time.time() * 1000) + 3600000)
        error(alice, MessageType.MESSAGE_PINS_REQUEST, {
            "conversation_id": saved, "around_message_id": scheduled,
        }, "unknown_message")
        assert query(alice, saved)["count"] == 1
        filtered = query(alice, saved, text_query="Saved")
        assert filtered["matched_count"] == 1
        assert alice.request(MessageType.MESSAGE_EDIT, {
            "conversation_id": saved, "message_id": saved_ids[2], "text": "Edited note",
        })["type"] == "message_edited"
        error(alice, MessageType.MESSAGE_PINS_REQUEST, {
            "conversation_id": saved, "text_query": "Saved", "expected_token": filtered["page_token"],
        }, "message_pins_conflict")
        assert query(alice, saved)["state_token"] == filtered["state_token"]
    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert query(alice, conversation)["count"] == 0
        assert query(alice, private)["count"] == 0
        assert query(bob, private)["top_message_id"] == partner
        assert query(alice, saved)["count"] == 1
    print("[ok] authoritative pin paging/search/context, conflict/atomic rollback, private isolation and durable reload")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="message-pins-") as directory:
        verify({"state_file": str(Path(directory) / "pins.json")})
        verify({"db_file": str(Path(directory) / "pins.sqlite")})
