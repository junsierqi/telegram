"""Validator for REQ-CONTACTS (E8)."""
from __future__ import annotations

import sys
import tempfile
from dataclasses import replace
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from server.server.app import ServerApplication  # noqa: E402
from server.server.protocol import MessageType, make_envelope  # noqa: E402
from scripts.validate_connection_resume import Peer, local_server  # noqa: E402
from scripts.validate_channel_service import error, snapshot  # noqa: E402
from scripts.validate_direct_conversations import open_chat  # noqa: E402


class FakeClock:
    def __init__(self, start: float = 1000.0) -> None:
        self.t = start

    def __call__(self) -> float:
        return self.t


def _login(app, username, password, device_id, seq):
    resp = app.dispatch(
        {
            **make_envelope(MessageType.LOGIN_REQUEST, correlation_id=f"corr_{username}", sequence=seq),
            "payload": {"username": username, "password": password, "device_id": device_id},
        }
    )
    return resp["payload"]


def _add(app, session, target_id, seq, corr=None):
    return app.dispatch(
        {
            **make_envelope(
                MessageType.CONTACT_ADD, correlation_id=corr or f"corr_add_{seq}",
                session_id=session["session_id"], actor_user_id=session["user_id"], sequence=seq,
            ),
            "payload": {"target_user_id": target_id},
        }
    )


def _remove(app, session, target_id, seq, corr=None):
    return app.dispatch(
        {
            **make_envelope(
                MessageType.CONTACT_REMOVE, correlation_id=corr or f"corr_rm_{seq}",
                session_id=session["session_id"], actor_user_id=session["user_id"], sequence=seq,
            ),
            "payload": {"target_user_id": target_id},
        }
    )


def _list(app, session, seq, corr=None):
    return app.dispatch(
        {
            **make_envelope(
                MessageType.CONTACT_LIST_REQUEST, correlation_id=corr or f"corr_list_{seq}",
                session_id=session["session_id"], actor_user_id=session["user_id"], sequence=seq,
            ),
            "payload": {},
        }
    )


def test_add_then_list_shows_contact() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    resp = _add(app, alice, "u_bob", seq=2)
    assert resp["type"] == "contact_list_response", resp
    contacts = resp["payload"]["contacts"]
    assert len(contacts) == 1
    assert contacts[0]["user_id"] == "u_bob"
    assert contacts[0]["display_name"] == "Bob"


def test_duplicate_add_rejected() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    _add(app, alice, "u_bob", seq=2)
    dup = _add(app, alice, "u_bob", seq=3, corr="corr_dup")
    assert dup["type"] == "error"
    assert dup["payload"]["code"] == "contact_already_added"


def test_self_add_rejected() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    resp = _add(app, alice, "u_alice", seq=2, corr="corr_self")
    assert resp["type"] == "error"
    assert resp["payload"]["code"] == "contact_self_not_allowed"


def test_unknown_user_rejected() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    resp = _add(app, alice, "u_ghost", seq=2, corr="corr_ghost")
    assert resp["type"] == "error"
    assert resp["payload"]["code"] == "unknown_user"


def test_remove_requires_present() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    # remove without having added
    resp = _remove(app, alice, "u_bob", seq=2, corr="corr_missing_rm")
    assert resp["type"] == "error"
    assert resp["payload"]["code"] == "contact_not_present"

    # add then remove works
    _add(app, alice, "u_bob", seq=3)
    ok = _remove(app, alice, "u_bob", seq=4)
    assert ok["type"] == "contact_list_response"
    assert ok["payload"]["contacts"] == []


def test_directed_not_mutual() -> None:
    """Alice adds Bob; Bob's list is empty."""
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    bob = _login(app, "bob", "bob_pw", "dev_bob_win", 2)
    _add(app, alice, "u_bob", seq=3)

    alice_list = _list(app, alice, seq=4)["payload"]["contacts"]
    bob_list = _list(app, bob, seq=5)["payload"]["contacts"]
    assert len(alice_list) == 1 and alice_list[0]["user_id"] == "u_bob"
    assert bob_list == []


def test_online_flag_mirrors_presence_ttl() -> None:
    clock = FakeClock(start=1000.0)
    app = ServerApplication(clock=clock, presence_ttl_seconds=5.0)
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    _login(app, "bob", "bob_pw", "dev_bob_win", 2)
    _add(app, alice, "u_bob", seq=3)

    # freshly logged in — online
    contacts = _list(app, alice, seq=4)["payload"]["contacts"]
    assert contacts[0]["online"] is True

    # advance past TTL — offline
    clock.t += 6.0
    # need to refresh alice's session too or her call errors? AuthService.resolve_session
    # doesn't require freshness; it only checks presence for the target. So alice can still dispatch.
    contacts_stale = _list(app, alice, seq=5)["payload"]["contacts"]
    assert contacts_stale[0]["online"] is False


def test_contacts_persist() -> None:
    with tempfile.NamedTemporaryFile(suffix=".json", delete=False) as f:
        path = f.name
    try:
        app = ServerApplication(state_file=path)
        alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
        _add(app, alice, "u_bob", seq=2)

        app2 = ServerApplication(state_file=path)
        assert app2.state.contacts.get("u_alice") == ["u_bob"]
    finally:
        Path(path).unlink(missing_ok=True)

def check_named_contact_transaction(**storage) -> None:
    app = ServerApplication(**storage)
    note = {"text": "Work 😀", "spans": [{"offset": 5, "length": 2, "tags": "**"}], "blocks": []}
    request = {"target_user_id": "u_bob", "display_name": "  Work Bob  ", "note": note}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as other_device:
        alice.login("alice")
        bob.login("bob")
        login = other_device.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "alice-notes-other-device",
        })
        assert login["type"] == "login_response"
        other_device.credential = login["payload"]["session_id"]
        other_device.actor = login["payload"]["user_id"]
        invalid = alice.request(MessageType.CONTACT_ADD, {**request, "display_name": "x" * 65})
        assert invalid["type"] == "error" and invalid["payload"]["code"] == "invalid_registration_payload"
        split_emoji = {"text": "😀", "spans": [{"offset": 1, "length": 1, "tags": "**"}]}
        invalid = alice.request(MessageType.CONTACT_ADD, {**request, "note": split_emoji})
        assert invalid["payload"]["code"] == "invalid_registration_payload"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
            failed = alice.request(MessageType.CONTACT_ADD, request)
            assert failed["payload"]["code"] == "unknown"
        assert not app.state.contacts.get("u_alice") and not app.state.contact_aliases.get("u_alice")
        saved = alice.request(MessageType.CONTACT_ADD, request)
        assert saved["type"] == "contact_list_response" and saved["payload"]["contacts"][0]["display_name"] == "Work Bob"
        assert saved["payload"]["contacts"][0]["note"] == note
        assert other_device.request(MessageType.CONTACT_LIST_REQUEST, {})["payload"]["contacts"][0]["note"] == note
        bob_contacts = bob.request(MessageType.CONTACT_ADD, {"target_user_id": "u_alice"})["payload"]["contacts"]
        assert all(contact["note"] is None for contact in bob_contacts)
        shared = alice.request(MessageType.CONTACT_SHARE_REQUEST, {"target_user_id": "u_bob"})["payload"]
        assert "note" not in shared
        exported = alice.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})["payload"]
        assert exported["contacts"] == [{"target_user_id": "u_bob", "note": note}]
        exported = bob.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})["payload"]
        assert exported["contacts"] == [{"target_user_id": "u_alice"}]
        assert app.state.users["u_bob"].display_name == "Bob"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
            invalid = {**request, "display_name": "Unsaved", "note": {"text": ""}}
            assert alice.request(MessageType.CONTACT_EDIT, invalid)["payload"]["code"] == "unknown"
            assert alice.request(MessageType.CONTACT_REMOVE, {"target_user_id": "u_bob"})["payload"]["code"] == "unknown"
        assert app.state.contacts["u_alice"] == ["u_bob"] and app.state.contact_aliases["u_alice"]["u_bob"] == "Work Bob"
        unchanged = alice.request(MessageType.CONTACT_EDIT, {"target_user_id": "u_bob", "display_name": "Work Bob"})
        assert unchanged["payload"]["contacts"][0]["note"] == note
    if storage:
        app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        restored = alice.request(MessageType.CONTACT_LIST_REQUEST, {})["payload"]["contacts"][0]
        assert restored["display_name"] == "Work Bob" and restored["note"] == note
        cleared = alice.request(MessageType.CONTACT_EDIT, {**request, "note": {"text": ""}})
        assert cleared["payload"]["contacts"][0]["note"] is None
        assert alice.request(MessageType.CONTACT_EDIT, request)["payload"]["contacts"][0]["note"] == note
        assert alice.request(MessageType.CONTACT_REMOVE, {"target_user_id": "u_bob"})["type"] == "contact_list_response"
    if storage:
        app = ServerApplication(**storage)
    assert not app.state.contacts.get("u_alice") and not app.state.contact_aliases.get("u_alice")
    assert not app.state.contact_notes.get("u_alice")


def test_named_contact_transaction() -> None:
    with tempfile.TemporaryDirectory(prefix="named-contact-") as directory:
        check_named_contact_transaction(db_file=str(Path(directory) / "state.sqlite3"))
        check_named_contact_transaction(state_file=str(Path(directory) / "state.json"))


def check_contact_card(**storage) -> None:
    app = ServerApplication(**storage)
    number = "+15550000000"
    legacy_id = "u_phone_" + number[1:]
    app.state.users[legacy_id] = replace(app.state.users["u_bob"], user_id=legacy_id,
                                         username=f"phone:{number}", display_name=number, profile_username="old_friend")
    conversation = "conv_alice_bob"
    card_request = {"conversation_id": conversation, "target_user_id": "u_bob"}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        error(alice, MessageType.MESSAGE_SEND_CONTACT, card_request, "contact_not_present")
        assert alice.request(MessageType.CONTACT_ADD, {
            "target_user_id": bob.actor, "display_name": "Private alias",
            "note": {"text": "Private note"},
        })["type"] == "contact_list_response"
        error(alice, MessageType.MESSAGE_SEND_CONTACT, {**card_request, "conversation_id": "nonexistent"}, "unknown_conversation")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture storage failure")):
            error(alice, MessageType.MESSAGE_SEND_CONTACT, card_request, "unknown")
        assert not any(row.get("contact_card") for row in snapshot(alice, conversation)["messages"])
        sent = alice.request(MessageType.MESSAGE_SEND_CONTACT, card_request)
        card = sent["payload"]["contact_card"]
        message_id = sent["payload"]["message_id"]
        assert card == {"user_id": bob.actor, "display_name": app.state.users[bob.actor].public_display_name,
                        "username": app.state.users[bob.actor].public_username}
        assert "Private" not in sent["payload"]["text"]
        assert bob.expect_delivery(message_id)["contact_card"] == card
        error(alice, MessageType.MESSAGE_EDIT, {"conversation_id": conversation, "message_id": message_id,
                                              "text": "Substituted name"}, "message_edit_denied")
        saved = open_chat(bob, bob.actor)["conversation_id"]
        forward = bob.request(MessageType.MESSAGE_FORWARD, {"source_conversation_id": conversation,
                              "source_message_id": message_id, "target_conversation_id": saved})
        assert forward["payload"]["contact_card"] == card
        assert alice.request(MessageType.CONTACT_ADD, {"target_user_id": legacy_id})["type"] == "contact_list_response"
        legacy = alice.request(MessageType.MESSAGE_SEND_CONTACT, {**card_request, "target_user_id": legacy_id})["payload"]
        assert legacy["contact_card"] == {"user_id": "", "display_name": "New user", "username": "old_friend"}
        assert number[1:] not in str(legacy)
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as bob, Peer(endpoint) as alice:
        bob.login("bob")
        alice.login("alice")
        assert next(row for row in snapshot(bob, conversation)["messages"] if row["message_id"] == message_id)["contact_card"] == card
        assert snapshot(bob, saved)["messages"][0]["contact_card"] == card
        assert alice.request(MessageType.MESSAGE_DELETE, {"conversation_id": conversation, "message_id": message_id})["type"] == "message_deleted"
        assert snapshot(bob, saved)["messages"][0]["contact_card"] == card
    app = ServerApplication(**storage)
    deleted = next(row for row in app.state.conversations[conversation].messages if row["message_id"] == message_id)
    assert deleted["deleted"] and "contact_card" not in deleted and deleted["text"] == ""


def test_contact_card() -> None:
    with tempfile.TemporaryDirectory(prefix="contact-card-") as directory:
        check_contact_card(db_file=str(Path(directory) / "card.sqlite3"))
        check_contact_card(state_file=str(Path(directory) / "card.json"))


SCENARIOS = [
    ("add_then_list_shows_contact", test_add_then_list_shows_contact),
    ("duplicate_add_rejected", test_duplicate_add_rejected),
    ("self_add_rejected", test_self_add_rejected),
    ("unknown_user_rejected", test_unknown_user_rejected),
    ("remove_requires_present", test_remove_requires_present),
    ("directed_not_mutual", test_directed_not_mutual),
    ("online_flag_mirrors_presence_ttl", test_online_flag_mirrors_presence_ttl),
    ("contacts_persist", test_contacts_persist),
    ("named_contact_commit_rollback_and_reload", test_named_contact_transaction),
    ("contact_card_send_forward_privacy_and_reload", test_contact_card),
]


def main() -> int:
    failures: list[str] = []
    for name, fn in SCENARIOS:
        try:
            fn()
            print(f"[ok ] {name}")
        except Exception as exc:
            failures.append(f"{name}: {exc}")
            print(f"[FAIL] {name}: {exc}")
    print(f"passed {len(SCENARIOS) - len(failures)}/{len(SCENARIOS)}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
