"""Validate service/bot command handling through the control plane."""
from __future__ import annotations

import argparse
from copy import deepcopy
import subprocess
import sys
from tempfile import TemporaryDirectory
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from server.server.app import ServerApplication  # noqa: E402
from server.server.protocol import MessageType, make_envelope  # noqa: E402
from server.server.state import ConversationRecord  # noqa: E402
from scripts.validate_connection_resume import Peer, local_server  # noqa: E402


def login(app: ServerApplication) -> dict:
    return app.dispatch(
        {
            **make_envelope(MessageType.LOGIN_REQUEST, correlation_id="login"),
            "payload": {
                "username": "alice",
                "password": "alice_pw",
                "device_id": "dev_alice_win",
            },
        }
    )["payload"]


def command(app: ServerApplication, session: dict, value: str, seq: int = 2) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                MessageType.SERVICE_COMMAND,
                correlation_id=f"svc_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": {
                "conversation_id": "service_telegram",
                "command": value,
            },
        }
    )


def sync(app: ServerApplication, session: dict, seq: int = 20) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                MessageType.CONVERSATION_SYNC,
                correlation_id=f"sync_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": {},
        }
    )


def verify_original_scenarios() -> None:
    app = ServerApplication()
    session = login(app)
    app.state.conversations["service_telegram"] = ConversationRecord(
        conversation_id="service_telegram",
        participant_user_ids=[session["user_id"]],
        title="Telegram",
    )

    print("[scenario] /start command returns official service response")
    response = command(app, session, "/start")
    assert response["type"] == "message_deliver", response
    payload = response["payload"]
    assert payload["sender_user_id"] == "telegram", payload
    assert "Use /help" in payload["text"], payload
    messages = app.state.conversations["service_telegram"].messages
    assert messages[-2]["text"] == "/start", messages
    assert messages[-1]["reply_to_message_id"] == messages[-2]["message_id"], messages
    print("[ok ] service command stores user command and official reply")

    print("[scenario] /help and /security are supported")
    help_response = command(app, session, "/help", 3)
    security_response = command(app, session, "/security", 4)
    assert "Available commands" in help_response["payload"]["text"], help_response
    assert "Security alerts" in security_response["payload"]["text"], security_response
    print("[ok ] built-in service commands return deterministic replies")

    print("[scenario] unknown command is handled inside service conversation")
    unknown = command(app, session, "/unknown", 5)
    assert unknown["type"] == "message_deliver", unknown
    assert "Unknown service command" in unknown["payload"]["text"], unknown
    print("[ok ] unknown service commands produce guidance instead of errors")

    print("[scenario] empty service command is rejected")
    empty = command(app, session, "   ", 6)
    assert empty["type"] == "error", empty
    assert empty["payload"]["code"] == "empty_message", empty
    print("[ok ] empty commands return the existing empty_message error")

    print("[scenario] service command history appears in conversation sync")
    synced = sync(app, session)
    conversations = synced["payload"]["conversations"]
    service = next(c for c in conversations if c["conversation_id"] == "service_telegram")
    texts = [m["text"] for m in service["messages"]]
    assert "/start" in texts and "/security" in texts, texts
    assert any(m["sender_user_id"] == "telegram" for m in service["messages"]), service
    print("[ok ] sync exposes command and service reply history")

    print("\nAll 5/5 service command scenarios passed.")


def prepare_service(app: ServerApplication) -> None:
    for name, owner in (("service_telegram", "u_alice"), ("service_foreign", "u_bob")):
        app.state.conversations[name] = ConversationRecord(
            conversation_id=name, participant_user_ids=[owner], title="Telegram",
        )
    app.state.save_runtime_state()


def history(app: ServerApplication) -> tuple:
    conversation = app.state.conversations["service_telegram"]
    return deepcopy((conversation.messages, conversation.change_seq, conversation.changes))


def assert_pairs(app: ServerApplication, commands: list[str]) -> None:
    messages, sequence, changes = history(app)
    assert len(messages) == len(changes) == sequence == 2 * len(commands)
    assert len({message["message_id"] for message in messages}) == len(messages)
    for index, value in enumerate(commands):
        user, reply = messages[2 * index:2 * index + 2]
        assert user["sender_user_id"] == "u_alice" and user["text"] == value
        assert reply["sender_user_id"] == "telegram"
        assert reply["reply_to_message_id"] == user["message_id"]
        assert changes[2 * index]["message_id"] == user["message_id"]
        assert changes[2 * index + 1]["reply_to_message_id"] == user["message_id"]


def verify_service(**storage) -> None:
    app = ServerApplication(**storage)
    prepare_service(app)
    commands = ["/start", "/help", "/security", "/unknown"]
    with local_server(app) as address, Peer(address) as alice, Peer(address) as other, Peer(address) as bob:
        alice.login("alice")
        other.login("alice")
        bob.login("bob")
        before = history(app)
        for peer, payload, overrides, code in (
            (alice, {"conversation_id": "missing", "command": "/help"}, {}, "unknown_conversation"),
            (bob, {"conversation_id": "service_telegram", "command": "/help"}, {},
             "conversation_access_denied"),
            (alice, {"conversation_id": "service_telegram", "command": " "}, {}, "empty_message"),
            (alice, {"conversation_id": "service_telegram", "command": "/help"},
             {"actor": bob.actor}, "session_actor_mismatch"),
        ):
            response = peer.request(MessageType.SERVICE_COMMAND, payload, **overrides)
            assert response["type"] == "error" and response["payload"]["code"] == code, response
            assert history(app) == before
        unauthenticated = alice.request(
            MessageType.SERVICE_COMMAND,
            {"conversation_id": "service_telegram", "command": "/help"}, credential="",
        )
        assert unauthenticated["type"] == "error" and history(app) == before
        save = app.state.save_runtime_state
        failures = []

        def fail_staged_save() -> None:
            if len(app.state.conversations["service_telegram"].messages) > len(before[0]):
                failures.append(True)
                raise OSError("owned service-command pre-write failure")
            save()

        def assert_failed_save() -> None:
            failure_count = len(failures)
            with patch.object(app, "_fanout_to_conversation", wraps=app._fanout_to_conversation) as fanout:
                with patch.object(app.state, "save_runtime_state", side_effect=fail_staged_save):
                    failed = alice.request(MessageType.SERVICE_COMMAND, {
                        "conversation_id": "service_telegram", "command": "/start",
                    })
                assert failed["type"] == "error" and failed["payload"]["code"] == "unknown", failed
                assert len(failures) == failure_count + 1 and not fanout.called
                assert history(app) == before, "Failed service command leaked staged memory/history"
            if storage:
                assert history(ServerApplication(**storage)) == before, "Failed command reached durable state"

        assert_failed_save()
        for value in commands:
            response = alice.request(MessageType.SERVICE_COMMAND, {
                "conversation_id": "service_telegram", "command": "  " + value + "  ",
            })
            assert response["type"] == "message_deliver", response
            reply = response["payload"]
            assert reply["sender_user_id"] == "telegram" and reply["reply_to_message_id"]
            pushed = other.expect_delivery(reply["message_id"])
            assert pushed == reply, "Other authenticated session received a different reply"
        assert_pairs(app, commands)
        before = history(app)
        assert_failed_save()
        snapshot = alice.request(MessageType.CONVERSATION_SYNC, {})
        conversation = next(item for item in snapshot["payload"]["conversations"]
                            if item["conversation_id"] == "service_telegram")
        assert len(conversation["messages"]) == 8
        assert not any(item.get("type") == "message_deliver" for item in bob.pending)
    if storage:
        restored = ServerApplication(**storage)
        assert history(restored) == history(app)
        assert_pairs(restored, commands)
    print("[ok] real TCP service commands: rights, no failed-write fanout, rollback/retry, linked deltas/reload")


def verify_sdk(binary: Path, *, fault: bool, **storage) -> None:
    app = ServerApplication(**storage)
    prepare_service(app)
    save = app.state.save_runtime_state
    failures = []

    def save_once_fault() -> None:
        if fault and not failures and app.state.conversations["service_telegram"].messages:
            failures.append(True)
            raise OSError("owned SDK service-command pre-write failure")
        save()

    with patch.object(app.state, "save_runtime_state", side_effect=save_once_fault):
        with local_server(app) as address:
            child = subprocess.run(
                [str(binary.resolve()), address[0], str(address[1]), "fault" if fault else "normal"],
                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=40,
            )
    assert child.returncode == 0, child.stdout
    assert "[ok] Qt-free SDK service command contract" in child.stdout, child.stdout
    assert len(failures) == int(fault)
    commands = ["/start", "/help", "/security", "/unknown"]
    assert_pairs(app, commands)
    assert_pairs(ServerApplication(**storage), commands)
    print("[ok] actual Qt-free SDK typed reply, rights, save-fault/retry and durable sync")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    args = parser.parse_args()
    verify_original_scenarios()
    verify_service()
    with TemporaryDirectory(prefix="service-commands-") as directory:
        root = Path(directory)
        for mode in ("json", "sqlite"):
            key = "state_file" if mode == "json" else "db_file"
            verify_service(**{key: str(root / ("api." + mode))})
            if args.binary:
                for fault in (False, True):
                    verify_sdk(args.binary, fault=fault,
                               **{key: str(root / (f"sdk-{int(fault)}." + mode))})
    if not args.binary:
        print("[info] Optional compiled SDK not supplied; genuine Python API checks executed above")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
