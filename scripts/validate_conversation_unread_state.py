"""Validate recipient-private durable unread state over owned real TCP sessions."""

from __future__ import annotations

import argparse
import json
import sys
import tempfile
import threading
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType, make_response


def login(peer: Peer, name: str, device: str) -> None:
    response = peer.request(MessageType.LOGIN_REQUEST, {
        "username": name, "password": name + "_pw", "device_id": device,
    })
    assert response["type"] == "login_response"
    peer.credential = response["payload"]["session_id"]
    peer.actor = response["payload"]["user_id"]


def event(peer: Peer, kind: str) -> dict:
    for _ in range(30):
        response = peer.pending.pop(0) if peer.pending else peer.read()
        if response["type"] == kind:
            state = response.get("unread_state")
            assert state and state["user_id"] == peer.actor
            assert type(state["unread_count"]) is int and state["unread_count"] >= 0
            assert type(state["version"]) is int and state["version"] >= 0
            return response
    raise AssertionError("Expected owned unread event missing")


def verify_lock_order() -> None:
    app = ServerApplication()
    chat = app.chat_service
    failures: list[str] = []
    nested_done = threading.Event()

    def nested_snapshot() -> None:
        try:
            with chat.call_history_mutation():
                state = chat.conversation_unread_state("conv_alice_bob", "u_alice")
                assert state and state.user_id == "u_alice"
            nested_done.set()
        except (AssertionError, RuntimeError, ValueError) as error:
            failures.append(type(error).__name__ + ": " + str(error))

    nested = threading.Thread(target=nested_snapshot, daemon=True)
    nested.start()
    nested.join(timeout=.75)
    assert nested_done.is_set() and not nested.is_alive() and not failures, (
        "Unread snapshot self-deadlocked inside the production call-history guard", failures,
    )
    chat.update_conversation_history("conv_alice_bob", "u_alice", True, False)
    callback_entered = threading.Event()
    member_attempted = threading.Event()
    member_acquired = threading.Event()
    sender_done = threading.Event()
    member_done = threading.Event()
    original = chat._on_history_reopened

    def reopened(user_id, descriptor) -> None:
        callback_entered.set()
        assert member_attempted.wait(.75), "Membership contender did not start"
        # Under the old delivery-only outer guard the contender acquires the
        # member lock before this nested snapshot and creates the reverse cycle.
        member_acquired.wait(.1)
        original(user_id, descriptor)

    def send() -> None:
        try:
            chat.send_message(conversation_id="conv_alice_bob", sender_user_id="u_bob",
                              text="Owned lock-order reopen")
            sender_done.set()
        except (AssertionError, RuntimeError, ValueError) as error:
            failures.append(type(error).__name__ + ": " + str(error))

    def membership() -> None:
        assert callback_entered.wait(.75), "Production reopen callback did not start"
        member_attempted.set()
        with chat._membership_lock:
            member_acquired.set()
            with chat._delivery_lock:
                member_done.set()

    chat._on_history_reopened = reopened
    sender = threading.Thread(target=send, daemon=True)
    member = threading.Thread(target=membership, daemon=True)
    sender.start()
    member.start()
    sender.join(timeout=1.5)
    member.join(timeout=1.5)
    chat._on_history_reopened = original
    assert sender_done.is_set() and member_done.is_set() and not failures, (
        "Unread callback reversed membership/delivery lock order", failures,
    )


def verify(root: Path) -> None:
    verify_lock_order()
    root.mkdir(parents=True, exist_ok=False)
    database = root / "service.sqlite3"
    app = ServerApplication(db_file=str(database), attachment_dir=str(root / "blobs"))
    peer = "conv_alice_bob"
    with local_server(app) as address, Peer(address) as desktop, Peer(address) as other, Peer(address) as bob:
        login(desktop, "alice", "unread-desktop")
        login(other, "alice", "unread-other")
        login(bob, "bob", "unread-sender")
        bob_unread_before = app.chat_service.conversation_unread_state(peer, bob.actor).unread_count
        versions = []
        ids = []
        for text in ("First unread authority message", "Later message must remain unread"):
            sent = bob.request(MessageType.MESSAGE_SEND, {"conversation_id": peer, "text": text})
            assert sent["type"] == "message_deliver"
            ids.append(sent["payload"]["message_id"])
            delivered = event(desktop, "message_deliver")
            assert delivered["payload"]["message_id"] == ids[-1]
            assert delivered["unread_state"]["unread_count"] == len(ids)
            versions.append(delivered["unread_state"]["version"])
        partial = other.request(MessageType.MESSAGE_READ, {"conversation_id": peer, "message_id": ids[0]})
        assert partial["type"] == "message_read_update"
        assert partial["unread_state"]["user_id"] == other.actor
        assert partial["unread_state"]["unread_count"] == 1
        assert partial["unread_state"]["last_read_message_id"] == ids[0]
        pushed = event(desktop, "message_read_update")
        assert pushed["unread_state"] == partial["unread_state"]
        versions.append(pushed["unread_state"]["version"])
        foreign = event(bob, "message_read_update")
        assert foreign["payload"]["reader_user_id"] == desktop.actor
        assert foreign["unread_state"]["user_id"] == bob.actor
        assert foreign["unread_state"]["unread_count"] == bob_unread_before
        assert foreign["unread_state"]["last_read_message_id"] != ids[0]
        complete = other.request(MessageType.MESSAGE_READ, {"conversation_id": peer, "message_id": ids[1]})
        assert complete["unread_state"]["unread_count"] == 0
        assert event(desktop, "message_read_update")["unread_state"] == complete["unread_state"]
        versions.append(complete["unread_state"]["version"])
        foreign_complete = event(bob, "message_read_update")
        assert foreign_complete["unread_state"]["unread_count"] == bob_unread_before
        assert foreign_complete["unread_state"]["user_id"] == bob.actor
        assert versions == sorted(set(versions)), versions
        third = bob.request(MessageType.MESSAGE_SEND, {"conversation_id": peer, "text": "Write failure stays unread"})
        assert third["type"] == "message_deliver"
        third_id = third["payload"]["message_id"]
        assert event(desktop, "message_deliver")["unread_state"]["unread_count"] == 1
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned write refusal")):
            failed = other.request(MessageType.MESSAGE_READ, {"conversation_id": peer, "message_id": third_id})
        assert failed["type"] == "error" and "unread_state" not in failed
        state = app.chat_service.conversation_unread_state(peer, desktop.actor)
        assert state and state.unread_count == 1 and state.last_read_message_id == ids[1]
        info = desktop.request(MessageType.SESSION_INFO_REQUEST, {})
        assert info["type"] == "session_info_response"
        assert not any(response["type"] == "message_read_update"
                       and response["payload"]["last_read_message_id"] == third_id
                       for response in desktop.pending)
        before = app.state.conversations[peer].change_seq
        retry = other.request(MessageType.MESSAGE_READ, {"conversation_id": peer, "message_id": third_id})
        assert retry["unread_state"]["unread_count"] == 0
        assert retry["unread_state"]["version"] > before
        duplicate = other.request(MessageType.MESSAGE_READ, {"conversation_id": peer, "message_id": ids[0]})
        assert duplicate["payload"]["last_read_message_id"] == third_id
        assert duplicate["unread_state"] == retry["unread_state"]
        before_version = app.state.conversations[peer].change_seq
        before_messages = len(app.state.conversations[peer].messages)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned send refusal")):
            refused = bob.request(MessageType.MESSAGE_SEND, {
                "conversation_id": peer, "text": "Refused message must not advance unread order",
            })
        assert refused["type"] == "error" and "unread_state" not in refused
        assert app.state.conversations[peer].change_seq == before_version
        assert len(app.state.conversations[peer].messages) == before_messages
        for connection in (desktop, other, bob):
            ended = connection.request(MessageType.SESSION_END_REQUEST, {})
            assert ended["type"] == "session_end_response"
    restored = ServerApplication(db_file=str(database), attachment_dir=str(root / "blobs"))
    assert not restored.state.sessions
    assert restored.state.conversations[peer].read_markers["u_alice"] == third_id
    assert restored.chat_service.conversation_unread_state(peer, "u_alice").unread_count == 0
    legacy = make_response(MessageType.SESSION_INFO_RESPONSE, correlation_id="legacy", payload={}).to_dict()
    assert "unread_state" not in legacy
    (root / "result.json").write_text(json.dumps({
        "validation_type": "real-product-path", "recipient_private": True,
        "partial_remaining": 1, "full_remaining": 0, "write_failure_rollback": True,
        "lock_reentrancy_order_fixture": True, "duplicate_monotonic": True, "durable_sessions": 0, "legacy_state_omitted": True,
    }, indent=2) + "\n", encoding="utf-8")
    print("[ok] real TCP actor-private unread state, partial/full read, ordering, rollback and SQLite reload")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    if args.evidence_dir:
        verify(args.evidence_dir)
    else:
        with tempfile.TemporaryDirectory(prefix="conversation-unread-state-") as temporary:
            verify(Path(temporary) / "evidence")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
