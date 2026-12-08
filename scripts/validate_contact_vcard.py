"""Real contact-detail snapshots and durable operations; injected faults are fixtures."""

from __future__ import annotations

import argparse
import json
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_channel_service import snapshot
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_message_send_idempotency import PROCESS_TEXT, process_service
from scripts.validate_saved_message_groups import expect
from server.server.app import ServerApplication
from server.server.protocol import MessageType

OPERATION = "message_send_contact_once"
ROOM = "conv_alice_bob"
VCARD = (
    "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Shared Contact\r\n"
    "TEL;TYPE=CELL:+123456789\r\nEMAIL:shared@example.com\r\n"
    "URL:https://example.com:8443/person\r\nNOTE:First\\nSecond\r\n"
    "UID:u_bob\r\nPHOTO;VALUE=uri:https://example.com/avatar\r\nEND:VCARD\r\n"
)


def intent(key: str, **extra: object) -> dict:
    return dict(conversation_id=ROOM, request_id=key, display_name="Shared Contact", vcard=VCARD, **extra)


def once(peer: Peer, payload: dict, *, code: str = "", **identity: str) -> dict:
    # Preserve the actual5/s limiter rather than disabling it for the invalid matrix.
    time.sleep(.21)
    response = peer.request(MessageType.MESSAGE_SEND_CONTACT_ONCE, payload, **identity)
    if code:
        assert response["type"] == "error" and response["payload"]["code"] == code, response
    else:
        assert response["type"] == "message_deliver", response
        assert response["actor_user_id"] == peer.actor and response["session_id"] == peer.credential
    return response["payload"]


def messages(app: ServerApplication) -> tuple:
    return deepcopy((
        {key: (value.messages, value.change_seq, value.changes)
         for key, value in app.state.conversations.items()},
        app.state.message_send_receipts,
    ))


def wire_case(storage: dict) -> dict:
    app = ServerApplication(**storage)
    # Explicit private-field fixture: never inferred from an actual email-registration flow.
    app.state.users["u_bob"].email = "private-bob@example.invalid"
    app.state.save_runtime_state()
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        raw = intent("raw-contact")
        with Peer(address) as unauthenticated:
            reply = unauthenticated.request(MessageType.MESSAGE_SEND_CONTACT_ONCE, raw)
            assert reply["type"] == "error" and "contact_card" not in reply["payload"]
        once(alice, raw, actor=bob.actor, code="session_actor_mismatch")
        once(alice, raw, credential="invalid-token", code="invalid_session")
        before = deepcopy((app.state.users, app.state.contacts, set(app.state.conversations)))
        first = once(alice, {**raw, "actor_user_id": bob.actor, "username": "bob", "email": "invented"})
        expected = {"user_id": "", "display_name": "Shared Contact", "username": "", "vcard": VCARD}
        assert first["contact_card"] == expected and first["sender_user_id"] == alice.actor
        assert before == (app.state.users, app.state.contacts, set(app.state.conversations)), "Raw card created identity/chat"
        assert not first["replayed"] and first["request_id"] == raw["request_id"]
        bob.expect_delivery(first["message_id"])
        replay = once(alice, raw)
        assert replay["replayed"] and replay["message_id"] == first["message_id"]
        snapshot(bob, ROOM)
        assert not any(event["type"] == "message_deliver" and event["payload"]["message_id"] == first["message_id"]
                       for event in bob.pending), "Replay produced another actual recipient push"
        bob.pending.clear()
        own = open_chat(alice, alice.actor)["conversation_id"]
        copied = expect(alice, MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": ROOM, "source_message_id": first["message_id"],
            "target_conversation_id": own, "request_id": "raw-forward", "drop_author": True,
        }, "message_deliver")
        assert copied["contact_card"] == expected
        assert next(message for message in snapshot(alice, own)["messages"]
                    if message["message_id"] == copied["message_id"])["contact_card"] == expected
        registered = {**intent("registered-contact"), "target_user_id": bob.actor, "display_name": "Forged name"}
        once(alice, registered, code="contact_not_present")
        expect(alice, MessageType.CONTACT_ADD, {
            "target_user_id": bob.actor, "display_name": "Private Alias", "note": {"text": "Private note"},
        }, "contact_list_response")
        public = app.state.users[bob.actor]
        legacy = expect(alice, MessageType.MESSAGE_SEND_CONTACT, {
            "conversation_id": ROOM, "target_user_id": bob.actor,
        }, "message_deliver")
        canonical = {"user_id": public.public_user_id, "display_name": public.public_display_name,
                     "username": public.public_username}
        assert legacy["contact_card"] == canonical and set(legacy["contact_card"]) == set(canonical)
        known = once(alice, registered)
        assert known["contact_card"] == {**canonical, "vcard": VCARD}
        assert "Private Alias" not in json.dumps(known) and public.email not in json.dumps(known)
        plain = once(alice, {**registered, "request_id": "registered-no-vcard", "vcard": ""})
        assert plain["contact_card"] == canonical and set(plain["contact_card"]) == set(canonical)
        public.display_name = "Renamed public owner"
        app.state.save_runtime_state()
        expect(alice, MessageType.CONTACT_REMOVE, {"target_user_id": bob.actor}, "contact_list_response")
        repeated = once(alice, {**registered, "display_name": "New ignored sender name"})
        assert repeated["message_id"] == known["message_id"] and repeated["contact_card"] == known["contact_card"]
        once(alice, {**registered, "request_id": "new-after-remove"}, code="contact_not_present")
        # Receipt identity is global across mutation kinds and exact caller intent.
        once(alice, {**raw, "display_name": "Changed"}, code="invalid_input_payload")
        once(alice, {**raw, "vcard": VCARD.replace("First", "Changed")}, code="invalid_input_payload")
        expect(alice, MessageType.MESSAGE_SEND, {
            "conversation_id": ROOM, "text": "Different operation", "request_id": "text-collision",
        }, "message_deliver")
        once(alice, {**raw, "request_id": "text-collision"}, code="invalid_input_payload")
        malformed = [
            {"conversation_id": None}, {"conversation_id": ""}, {"conversation_id": "x" * 129},
            {"request_id": None}, {"request_id": ""}, {"request_id": "bad key"},
            {"target_user_id": 1}, {"target_user_id": "x" * 129},
            {"display_name": None}, {"display_name": " "}, {"display_name": "x" * 257},
            {"vcard": None}, {"vcard": ""}, {"vcard": "NOTE:no envelope"},
            {"vcard": VCARD + VCARD}, {"vcard": VCARD.replace("3.0", "5.0")},
            {"vcard": VCARD.replace("First", "First\x00")},
            {"vcard": "BEGIN:VCARD\nVERSION:3.0\nNOTE:" + "界" * 11000 + "\nEND:VCARD"},
        ]
        for index, invalid in enumerate(malformed):
            before_messages = messages(app)
            once(alice, {**raw, "request_id": f"invalid-{index}", **invalid}, code="invalid_input_payload")
            assert messages(app) == before_messages, "Invalid content changed messages/receipts"
        failed = {**raw, "request_id": "failed-contact"}
        before_messages = messages(app)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned contact snapshot rollback")):
            once(alice, failed, code="unknown")
        assert messages(app) == before_messages
        assert messages(ServerApplication(**storage)) == before_messages
        assert not once(alice, failed)["replayed"]
        concurrent = {**raw, "request_id": "concurrent-contact"}
        fanout = app._fanout_to_conversation
        delivered = []

        def observe(**options: object) -> None:
            if options["message_type"] == MessageType.MESSAGE_DELIVER:
                delivered.append(options["payload"].message_id)
            fanout(**options)

        def submit(_: int) -> dict:
            with Peer(address) as peer:
                peer.login("alice")
                return once(peer, concurrent)

        with patch.object(app, "_fanout_to_conversation", observe), ThreadPoolExecutor(max_workers=4) as pool:
            results = list(pool.map(submit, range(4)))
        assert len({row["message_id"] for row in results}) == 1
        assert sum(not row["replayed"] for row in results) == 1 and len(delivered) == 1
        # The same nonce belonging to another authenticated sender remains independent.
        foreign = once(bob, raw)
        assert foreign["sender_user_id"] == bob.actor and foreign["message_id"] != first["message_id"]
        group = expect(bob, MessageType.CONVERSATION_CREATE, {
            "peer_kind": "group", "title": "Contact access", "participant_user_ids": [alice.actor, bob.actor],
        }, "conversation_updated")["conversation_id"]
        group_intent = {**raw, "conversation_id": group, "request_id": "group-card"}
        once(alice, group_intent)
        expect(alice, MessageType.CONVERSATION_LEAVE_REQUEST, {
            "conversation_id": group, "confirmed": True,
        }, "conversation_updated")
        once(alice, group_intent, code="conversation_access_denied")
        once(alice, {**group_intent, "request_id": "new-group-card"}, code="conversation_access_denied")
        expect(alice, MessageType.MESSAGE_DELETE, {
            "conversation_id": ROOM, "message_id": first["message_id"],
        }, "message_deleted")
        once(alice, raw, code="message_already_deleted")
        durable_copy = copied["message_id"]
    restored = ServerApplication(**storage)
    saved = next(row for row in restored.state.conversations[own].messages if row["message_id"] == durable_copy)
    assert saved["contact_card"] == expected
    assert restored.chat_service._contact_card(saved).vcard == VCARD
    assert len([row for row in restored.state.conversations[ROOM].messages
                if row.get("send_request_id") == "concurrent-contact"]) == 1
    return {"canonical_public_snapshot": True, "legacy_three_fields": True, "raw_no_implicit_identity": True,
            "receipt_permissions_and_isolation": True, "single_concurrent_message_fanout": True,
            "rollback_memory_and_disk": True, "forward_and_reload_exact_vcard": True}


def process_restart(storage: dict) -> dict:
    payload = {**intent("contact-process-restart"), "display_name": PROCESS_TEXT}
    with (
        process_service(storage, drop=True) as (address, first_pid, committed),
        Peer(address) as peer,
    ):
        peer.login("alice")
        credential, actor = peer.credential, peer.actor
        peer.socket.settimeout(.5)
        try:
            peer.request(MessageType.MESSAGE_SEND_CONTACT_ONCE, payload)
        except TimeoutError:
            pass
        else:
            raise AssertionError("Owned committed reply was not dropped")
        ids = committed()
    with process_service(storage) as (address, second_pid, _):
        assert first_pid != second_pid
        with Peer(address) as peer:
            peer.credential, peer.actor = credential, actor
            assert peer.request(MessageType.SESSION_INFO_REQUEST, {})["type"] == "session_info_response"
            replay = once(peer, payload)
            assert replay["replayed"] and replay["message_id"] == ids[0]
            assert replay["contact_card"] == {"user_id": "", "display_name": PROCESS_TEXT, "username": "", "vcard": VCARD}
    restored = ServerApplication(**storage)
    assert len(restored.state.message_send_receipts) == 1
    return {"service_pids": [first_pid, second_pid], "committed_reply_dropped": True,
            "resumed_session_and_exact_snapshot": True, "durable_operations": 1}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    reports = {}
    with tempfile.TemporaryDirectory(prefix="contact-vcard-") as temporary:
        root = Path(temporary)
        for label, storage in (("json", {"state_file": str(root / "state.json")}),
                               ("sqlite", {"db_file": str(root / "state.sqlite3")})):
            reports[label] = wire_case(storage)
            print("[ok] real contact snapshot", label, flush=True)
        for label, storage in (("json", {"state_file": str(root / "restart.json")}),
                               ("sqlite", {"db_file": str(root / "restart.sqlite3")})):
            reports[label + "_restart"] = process_restart(storage)
            print("[ok] real dropped-reply process restart", label, flush=True)
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "contact-vcard-service.json").write_text(json.dumps(reports, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
