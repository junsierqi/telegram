"""Validate P0-M1 composer RPC semantics.

Covers Telegram-like send options now exposed by the desktop composer:
silent sends suppress offline push notifications while still delivering,
and scheduled sends stay hidden from sync until their due timestamp.
"""
from __future__ import annotations

import tempfile
import time
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from server.server.app import ServerApplication  # noqa: E402
from server.server.protocol import MessageType, make_envelope  # noqa: E402
from scripts.validate_channel_service import snapshot  # noqa: E402
from scripts.validate_connection_resume import Peer, local_server  # noqa: E402


def _login(app: ServerApplication, user: str, password: str, device: str, seq: int) -> dict:
    resp = app.dispatch({
        **make_envelope(MessageType.LOGIN_REQUEST, correlation_id=f"corr_login_{seq}", sequence=seq),
        "payload": {"username": user, "password": password, "device_id": device},
    })
    assert resp["type"] == "login_response", resp
    return resp["payload"]


def _send(app: ServerApplication, session: dict, payload: dict, seq: int) -> dict:
    return app.dispatch({
        **make_envelope(
            MessageType.MESSAGE_SEND,
            correlation_id=f"corr_send_{seq}",
            session_id=session["session_id"],
            actor_user_id=session["user_id"],
            sequence=seq,
        ),
        "payload": payload,
    })


def _sync(app: ServerApplication, session: dict, seq: int) -> dict:
    return app.dispatch({
        **make_envelope(
            MessageType.CONVERSATION_SYNC,
            correlation_id=f"corr_sync_{seq}",
            session_id=session["session_id"],
            actor_user_id=session["user_id"],
            sequence=seq,
        ),
        "payload": {},
    })


def _texts(sync: dict, conversation_id: str) -> list[str]:
    conversations = sync["payload"]["conversations"]
    for conversation in conversations:
        if conversation["conversation_id"] == conversation_id:
            return [message["text"] for message in conversation["messages"]]
    return []


def scenario_silent_send_suppresses_offline_push() -> None:
    print("[scenario] silent MESSAGE_SEND delivers but skips offline push")
    app = ServerApplication(presence_ttl_seconds=5.0)
    bob = _login(app, "bob", "bob_pw", "dev_bob", 1)
    app.dispatch({
        **make_envelope(
            MessageType.PUSH_TOKEN_REGISTER,
            correlation_id="corr_push_register",
            session_id=bob["session_id"],
            actor_user_id=bob["user_id"],
            sequence=2,
        ),
        "payload": {"platform": "fcm", "token": "token_bob"},
    })
    del app.state.sessions[bob["session_id"]]
    alice = _login(app, "alice", "alice_pw", "dev_alice", 3)
    app.push_token_service.drain_pending()
    resp = _send(app, alice, {
        "conversation_id": "conv_alice_bob",
        "text": "silent ping",
        "silent": True,
    }, 4)
    assert resp["type"] == "message_deliver", resp
    assert resp["payload"]["silent"] is True, resp
    assert app.push_token_service.drain_pending() == []
    print("[ok ] silent field round-trips and offline notification is suppressed")


def scenario_scheduled_send_hidden_until_due() -> None:
    print("[scenario] scheduled MESSAGE_SEND is hidden until release_due_scheduled")
    app = ServerApplication()
    alice = _login(app, "alice", "alice_pw", "dev_alice", 1)
    now = int(time.time() * 1000)
    due = now + 60_000
    resp = _send(app, alice, {
        "conversation_id": "conv_alice_bob",
        "text": "future ping",
        "scheduled_at_ms": due,
    }, 2)
    assert resp["type"] == "message_deliver", resp
    assert resp["payload"]["scheduled"] is True, resp
    assert resp["payload"]["scheduled_at_ms"] == due, resp
    assert "future ping" not in _texts(_sync(app, alice, 3), "conv_alice_bob")
    app.chat_service.release_due_scheduled(now_ms=due)
    assert "future ping" in _texts(_sync(app, alice, 4), "conv_alice_bob")
    print("[ok ] future message is hidden, then visible after due release")


def check_live_schedule(**storage) -> None:
    """The transport broadcasts once at the due time, including after a restart."""
    now = 100_000
    target = "conv_alice_bob"
    app = ServerApplication(**storage)
    app.chat_service._now_ms = lambda: now
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as other_device:
        alice.login("alice")
        bob.login("bob")
        mobile = other_device.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "fixture-scheduled-secondary",
        })["payload"]
        other_device.credential, other_device.actor = mobile["session_id"], mobile["user_id"]
        saved = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": target, "text": "Persistent scheduled message",
            "scheduled_at_ms": now + 5000, "silent": True,
        })["payload"]
        canceled = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": target, "text": "Canceled scheduled message", "scheduled_at_ms": now + 4000,
        })["payload"]
        canceled_response = alice.request(MessageType.MESSAGE_DELETE, {
            "conversation_id": target, "message_id": canceled["message_id"],
        })
        assert canceled_response["type"] == "message_deleted"
        assert saved["scheduled"] and saved["silent"]
        denied = bob.request(MessageType.MESSAGE_EDIT, {
            "conversation_id": target, "message_id": saved["message_id"], "text": "foreign change",
        })
        assert denied["type"] == "error" and denied["payload"]["code"] == "unknown_message"
        edited = alice.request(MessageType.MESSAGE_EDIT, {
            "conversation_id": target, "message_id": saved["message_id"], "text": "Edited before delivery",
        })
        assert edited["type"] == "message_edited" and edited["payload"]["scheduled"]
        pending = MessageType.SCHEDULED_MESSAGES_LIST_REQUEST
        assert bob.request(pending, {"conversation_id": target})["payload"]["messages"] == []
        own = other_device.request(pending, {"conversation_id": target})["payload"]
        assert [entry["message_id"] for entry in own["messages"]] == [saved["message_id"]]
        assert any(frame["type"] == "scheduled_messages_response" for frame in other_device.pending)
        assert not any(frame["type"] == "scheduled_messages_response" for frame in bob.pending)
        moved = other_device.request(MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST, {
            "conversation_id": target, "message_id": saved["message_id"], "scheduled_at_ms": now + 8000,
        })
        assert moved["type"] == "message_deliver" and moved["payload"]["scheduled_at_ms"] == 108_000
        assert alice.request(pending, {"conversation_id": target})["payload"]["messages"][0]["scheduled_at_ms"] == 108_000
        now += 5001
        assert not app.chat_service.release_due_scheduled(now_ms=now), "the old time released a rescheduled item"
        single = alice.request(MessageType.MESSAGE_SEND, {"conversation_id": target, "text": "Send now",
                              "scheduled_at_ms": now + 4000})["payload"]
        order = {"conversation_id": target, "message_id": single["message_id"]}
        assert bob.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST, order)["payload"]["code"] == "unknown_message"
        assert other_device.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST, order)["payload"]["scheduled"] is False
        assert bob.expect_delivery(single["message_id"])["created_at_ms"] == now
        assert not any(msg["message_id"] == saved["message_id"] for msg in snapshot(bob, target)["messages"])
        assert not any(frame["type"] in ("message_edited", "message_deleted") for frame in bob.pending)
        search = bob.request(MessageType.MESSAGE_SEARCH_REQUEST, {"conversation_id": target, "query": "Edited before delivery"})
        assert search["type"] == "message_search_response" and search["payload"]["results"] == []
        visible = bob.request(MessageType.CONVERSATION_SYNC, {"versions": {target: 0}})["payload"]["conversations"]
        assert not any(change["message_id"] in (saved["message_id"], canceled["message_id"])
                       for row in visible for change in row["changes"])

    restarted = ServerApplication(**storage)
    restarted.chat_service._now_ms = lambda: now
    with local_server(restarted) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        now = 108_001
        for peer in (alice, bob):
            event = peer.expect_delivery(saved["message_id"])
            assert not event["scheduled"] and event["scheduled_at_ms"] == 0
            assert event["created_at_ms"] == 108_000 and event["silent"] and event["text"] == "Edited before delivery"
        stored = snapshot(bob, target)["messages"]
        assert sum(msg["message_id"] == saved["message_id"] for msg in stored) == 1
        assert all(msg["message_id"] != canceled["message_id"] for msg in stored)
        assert restarted.chat_service.release_due_scheduled(now_ms=now) == []


def main() -> int:
    scenario_silent_send_suppresses_offline_push()
    scenario_scheduled_send_hidden_until_due()
    with tempfile.TemporaryDirectory(prefix="telegram-scheduled-delivery-") as directory:
        check_live_schedule(db_file=str(Path(directory) / "runtime.sqlite3"))
        check_live_schedule(state_file=str(Path(directory) / "runtime.json"))
    print("[ok ] scheduled and canceled messages survived SQLite/JSON restart and ran without a new request")
    print("\nAll 3/3 composer scheduled/silent scenarios passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
