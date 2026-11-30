"""Validator for REQ-MESSAGE-EDIT-DELETE (E7)."""
from __future__ import annotations

import sys
from pathlib import Path
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from server.server.app import ServerApplication  # noqa: E402
from server.server.connection_registry import ConnectionRegistry  # noqa: E402
from server.server.protocol import MessageType, make_envelope  # noqa: E402
from server.server.services.rich_text import notification_text  # noqa: E402


class Inbox:
    def __init__(self) -> None:
        self.messages: list[dict] = []

    def writer(self, message: dict) -> None:
        self.messages.append(message)

    def pop_type(self, type_: str) -> dict | None:
        for i, m in enumerate(self.messages):
            if m.get("type") == type_:
                return self.messages.pop(i)
        return None


def _login(app, username, password, device_id, seq):
    resp = app.dispatch(
        {
            **make_envelope(MessageType.LOGIN_REQUEST, correlation_id=f"corr_{username}", sequence=seq),
            "payload": {"username": username, "password": password, "device_id": device_id},
        }
    )
    return resp["payload"]


def _send(app, session, conv_id, text, seq):
    return app.dispatch(
        {
            **make_envelope(
                MessageType.MESSAGE_SEND, correlation_id=f"corr_send_{seq}",
                session_id=session["session_id"], actor_user_id=session["user_id"], sequence=seq,
            ),
            "payload": {"conversation_id": conv_id, "text": text},
        }
    )


def _edit(app, session, conv_id, message_id, new_text, seq, corr=None):
    return app.dispatch(
        {
            **make_envelope(
                MessageType.MESSAGE_EDIT, correlation_id=corr or f"corr_edit_{seq}",
                session_id=session["session_id"], actor_user_id=session["user_id"], sequence=seq,
            ),
            "payload": {"conversation_id": conv_id, "message_id": message_id, "text": new_text},
        }
    )


def _delete(app, session, conv_id, message_id, seq, corr=None):
    return app.dispatch(
        {
            **make_envelope(
                MessageType.MESSAGE_DELETE, correlation_id=corr or f"corr_delete_{seq}",
                session_id=session["session_id"], actor_user_id=session["user_id"], sequence=seq,
            ),
            "payload": {"conversation_id": conv_id, "message_id": message_id},
        }
    )


def test_edit_own_message_pushes_update() -> None:
    registry = ConnectionRegistry()
    alice_inbox = Inbox()
    bob_inbox = Inbox()
    app = ServerApplication(connection_registry=registry)
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    bob = _login(app, "bob", "bob_pw", "dev_bob_win", 2)
    registry.register(alice["session_id"], alice_inbox.writer)
    registry.register(bob["session_id"], bob_inbox.writer)

    sent = _send(app, alice, "conv_alice_bob", "halo", seq=3)
    mid = sent["payload"]["message_id"]
    # drain bob's inbox of the send push
    bob_inbox.pop_type("message_deliver")

    resp = _edit(app, alice, "conv_alice_bob", mid, "hello (fixed)", seq=4)
    assert resp["type"] == "message_edited"
    assert resp["payload"]["text"] == "hello (fixed)"
    assert resp["payload"]["edited"] is True

    # bob got a push, alice got only the response
    push = bob_inbox.pop_type("message_edited")
    assert push is not None and push["payload"]["text"] == "hello (fixed)"
    assert alice_inbox.pop_type("message_edited") is None

    # storage reflects edit
    msg = app.state.conversations["conv_alice_bob"].messages[-1]
    assert msg["text"] == "hello (fixed)"
    assert msg["edited"] is True


def test_edit_others_message_denied() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    bob = _login(app, "bob", "bob_pw", "dev_bob_win", 2)
    sent = _send(app, alice, "conv_alice_bob", "mine", seq=3)
    mid = sent["payload"]["message_id"]

    resp = _edit(app, bob, "conv_alice_bob", mid, "mine too", seq=4, corr="corr_steal")
    assert resp["type"] == "error"
    assert resp["payload"]["code"] == "message_edit_denied"


def test_edit_empty_text_rejected() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    _login(app, "bob", "bob_pw", "dev_bob_win", 2)
    sent = _send(app, alice, "conv_alice_bob", "x", seq=3)
    mid = sent["payload"]["message_id"]

    resp = _edit(app, alice, "conv_alice_bob", mid, "   ", seq=4, corr="corr_blank")
    assert resp["type"] == "error"
    assert resp["payload"]["code"] == "empty_message"


def test_delete_own_message_soft_deletes() -> None:
    registry = ConnectionRegistry()
    bob_inbox = Inbox()
    app = ServerApplication(connection_registry=registry)
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    bob = _login(app, "bob", "bob_pw", "dev_bob_win", 2)
    registry.register(bob["session_id"], bob_inbox.writer)

    sent = _send(app, alice, "conv_alice_bob", "secret", seq=3)
    mid = sent["payload"]["message_id"]
    bob_inbox.pop_type("message_deliver")

    resp = _delete(app, alice, "conv_alice_bob", mid, seq=4)
    assert resp["type"] == "message_deleted"
    assert resp["payload"]["deleted"] is True

    # bob receives push
    push = bob_inbox.pop_type("message_deleted")
    assert push is not None and push["payload"]["message_id"] == mid

    # storage: message stays (for id continuity) but text cleared + deleted=True
    msg = next(m for m in app.state.conversations["conv_alice_bob"].messages if m["message_id"] == mid)
    assert msg.get("deleted") is True
    assert msg["text"] == ""

    # Sync exposes deleted flag
    sync = app.dispatch(
        {
            **make_envelope(
                MessageType.CONVERSATION_SYNC, correlation_id="corr_sync",
                session_id=bob["session_id"], actor_user_id=bob["user_id"], sequence=5,
            ),
            "payload": {},
        }
    )
    conv = sync["payload"]["conversations"][0]
    soft = next(m for m in conv["messages"] if m["message_id"] == mid)
    assert soft["deleted"] is True and soft["text"] == ""


def test_delete_idempotency_rejected() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    _login(app, "bob", "bob_pw", "dev_bob_win", 2)
    sent = _send(app, alice, "conv_alice_bob", "x", seq=3)
    mid = sent["payload"]["message_id"]
    _delete(app, alice, "conv_alice_bob", mid, seq=4)

    again = _delete(app, alice, "conv_alice_bob", mid, seq=5, corr="corr_again")
    assert again["type"] == "error"
    assert again["payload"]["code"] == "message_already_deleted"


def test_edit_after_delete_rejected() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    _login(app, "bob", "bob_pw", "dev_bob_win", 2)
    sent = _send(app, alice, "conv_alice_bob", "x", seq=3)
    mid = sent["payload"]["message_id"]
    _delete(app, alice, "conv_alice_bob", mid, seq=4)

    resp = _edit(app, alice, "conv_alice_bob", mid, "revived", seq=5, corr="corr_revive")
    assert resp["type"] == "error"
    assert resp["payload"]["code"] == "message_already_deleted"


def test_delete_others_denied() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    bob = _login(app, "bob", "bob_pw", "dev_bob_win", 2)
    sent = _send(app, alice, "conv_alice_bob", "x", seq=3)
    mid = sent["payload"]["message_id"]

    resp = _delete(app, bob, "conv_alice_bob", mid, seq=4, corr="corr_bobdel")
    assert resp["type"] == "error"
    assert resp["payload"]["code"] == "message_delete_denied"


def test_edit_unknown_message_rejected() -> None:
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
    _login(app, "bob", "bob_pw", "dev_bob_win", 2)

    resp = _edit(app, alice, "conv_alice_bob", "msg_ghost", "noop", seq=3, corr="corr_ghost_edit")
    assert resp["type"] == "error"
    assert resp["payload"]["code"] == "unknown_message"


def test_formatted_messages_round_trip() -> None:
    with TemporaryDirectory() as temp:
        database = str(Path(temp) / "formatted.sqlite")
        app = ServerApplication(db_file=database, connection_registry=ConnectionRegistry())
        alice = _login(app, "alice", "alice_pw", "formatted_alice", 1)
        bob = _login(app, "bob", "bob_pw", "formatted_bob", 2)
        inbox = Inbox()
        app.connection_registry.register(bob["session_id"], inbox.writer)
        conversation_id = "conv_alice_bob"
        layout = {"spans": [{"offset": 1, "length": 2, "tags": "**"}], "blocks": []}

        def request(kind, seq, **payload):
            return app.dispatch({
                **make_envelope(kind, correlation_id=f"formatted_{seq}", session_id=alice["session_id"],
                                actor_user_id=alice["user_id"], sequence=seq),
                "payload": {"conversation_id": conversation_id, **payload},
            })

        bad = {"spans": [{"offset": 2, "length": 1, "tags": "**"}]}
        assert request(MessageType.MESSAGE_SEND_FORMATTED, 3, text="A🙂Z", formatting=bad)["type"] == "error"
        assert inbox.pop_type("message_deliver") is None
        sent = request(MessageType.MESSAGE_SEND_FORMATTED, 4, text="A🙂Z", formatting=layout)
        assert sent["type"] == "message_deliver" and sent["payload"]["formatting"] == layout
        mid = sent["payload"]["message_id"]
        assert inbox.pop_type("message_deliver")["payload"]["formatting"] == layout
        reply = request(MessageType.MESSAGE_SEND_FORMATTED, 5, text="B🙂Y", formatting=layout,
                        reply_to_message_id=mid, scheduled_at_ms=2_000_000_000_000)
        assert reply["payload"]["scheduled"] and reply["payload"]["reply_to_message_id"] == mid
        scheduled = reply["payload"]["message_id"]
        assert inbox.pop_type("message_deliver") is None

        edited_layout = {"spans": [{"offset": 0, "length": 1, "tags": "__"}], "blocks": []}
        edited = request(MessageType.MESSAGE_EDIT_FORMATTED, 6, message_id=mid,
                         text="Updated", formatting=edited_layout)
        assert edited["payload"]["formatting"] == edited_layout
        assert inbox.pop_type("message_edited")["payload"]["formatting"] == edited_layout
        state = app.state.conversations[conversation_id]
        assert state.changes[-1]["formatting"] == edited_layout

        restored = ServerApplication(db_file=database)
        messages = {row["message_id"]: row for row in restored.state.conversations[conversation_id].messages}
        assert messages[mid]["formatting"] == edited_layout and messages[scheduled]["formatting"] == layout
        assert restored.chat_service.send_scheduled_now(conversation_id, scheduled, alice["user_id"]).formatting == layout
        restored_alice = _login(restored, "alice", "alice_pw", "formatted_alice", 1)
        assert _edit(restored, restored_alice, conversation_id, mid, "Plain again", 2)["payload"]["formatting"] is None
        assert "formatting" not in messages[mid]
        assert _delete(restored, restored_alice, conversation_id, scheduled, 3)["type"] == "message_deleted"
        assert "formatting" not in messages[scheduled]


def test_spoilers_stay_out_of_notification_payloads() -> None:
    spoiler = {"spans": [{"offset": 0, "length": 6, "tags": "**\\||"}], "blocks": []}
    assert notification_text("Secret", spoiler) == "Spoiler"
    assert notification_text("a" * 81, None) == "a" * 80


SCENARIOS = [
    ("edit_own_message_pushes_update", test_edit_own_message_pushes_update),
    ("edit_others_message_denied", test_edit_others_message_denied),
    ("edit_empty_text_rejected", test_edit_empty_text_rejected),
    ("delete_own_message_soft_deletes", test_delete_own_message_soft_deletes),
    ("delete_idempotency_rejected", test_delete_idempotency_rejected),
    ("edit_after_delete_rejected", test_edit_after_delete_rejected),
    ("delete_others_denied", test_delete_others_denied),
    ("edit_unknown_message_rejected", test_edit_unknown_message_rejected),
    ("formatted_messages_round_trip", test_formatted_messages_round_trip),
    ("spoilers_stay_out_of_notification_payloads", test_spoilers_stay_out_of_notification_payloads),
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
