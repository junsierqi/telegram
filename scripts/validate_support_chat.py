"""Verify server-owned support routing, ordinary durable chats and the actual SDK."""
from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def register_operator(app: ServerApplication) -> dict[str, str]:
    """Trusted fixture setup; this is not email delivery or proof validation."""
    return app.auth_service.register(
        username="", password="owned_operator_pw", display_name="Owned Support",
        device_id="support-operator-owned", verified_email="support@example.test",
    )


def open_support(peer: Peer, **extra) -> dict:
    return peer.request(MessageType.SUPPORT_CHAT_REQUEST, extra)


def verify_service(**storage) -> None:
    app = ServerApplication(**storage)
    operator = register_operator(app)
    operator_id = operator["user_id"]
    with local_server(app) as address, Peer(address) as alice, Peer(address) as staff:
        alice.login("alice")
        staff.credential, staff.actor = operator["session_id"], operator_id
        assert staff.request(MessageType.PROFILE_GET_REQUEST, {})["type"] == "profile_response"
        before = set(app.state.conversations)
        for target in ("", "missing-operator", alice.actor):
            app.support_user_id = target
            response = open_support(alice, target_user_id=operator_id)
            assert response["payload"]["code"] == "support_unavailable"
            assert set(app.state.conversations) == before
        app.support_user_id = operator_id
        forged = alice.request(MessageType.SUPPORT_CHAT_REQUEST, {}, actor=operator_id)
        assert forged["payload"]["code"] == "session_actor_mismatch"
        unauthenticated = alice.request(MessageType.SUPPORT_CHAT_REQUEST, {}, credential="")
        assert unauthenticated["type"] == "error"
        assert set(app.state.conversations) == before
        save = app.state.save_runtime_state

        def fail_new_chat_save():
            if any(set(item.participant_user_ids) == {alice.actor, operator_id}
                   for item in app.state.conversations.values()):
                raise OSError("owned support save failure")
            return save()

        with patch.object(app, "_fanout_to_users", wraps=app._fanout_to_users) as fanout:
            with patch.object(app.state, "save_runtime_state", side_effect=fail_new_chat_save):
                failed = open_support(alice)
            assert not any(call.kwargs.get("message_type") == MessageType.CONVERSATION_UPDATED
                           for call in fanout.call_args_list), "Failed support creation leaked a conversation event"
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert set(app.state.conversations) == before, "Failed support creation retained a conversation"
        assert not any(item.get("type") == "conversation_updated" for item in staff.pending)
        opened = open_support(alice, target_user_id=alice.actor)
        assert opened["type"] == "conversation_updated"
        descriptor = opened["payload"]
        conversation_id = descriptor["conversation_id"]
        assert descriptor["peer_kind"] == "user"
        assert set(descriptor["participant_user_ids"]) == {alice.actor, operator_id}
        assert len(set(app.state.conversations) - before) == 1
        for _ in range(3):
            assert open_support(alice)["payload"]["conversation_id"] == conversation_id
        ordinary = alice.request(MessageType.CONVERSATION_OPEN_DIRECT_REQUEST, {"target_user_id": operator_id})
        assert ordinary["payload"]["conversation_id"] == conversation_id
        assert open_support(staff)["payload"]["code"] == "support_unavailable"
        sent = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": conversation_id, "text": "Owned support question",
        })
        assert sent["type"] == "message_deliver"
        assert staff.expect_delivery(sent["payload"]["message_id"])["text"] == "Owned support question"
        reply = staff.request(MessageType.MESSAGE_SEND, {
            "conversation_id": conversation_id, "text": "Owned operator reply",
        })
        assert reply["type"] == "message_deliver"
        assert alice.expect_delivery(reply["payload"]["message_id"])["text"] == "Owned operator reply"
        assert staff.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": alice.actor})["type"] == "block_user_ack"
        denied = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": conversation_id, "text": "Blocked support question",
        })
        assert denied["payload"]["code"] == "blocked_by_recipient", "Support bypassed ordinary messaging policy"
    restored = ServerApplication(support_user_id=operator_id, **storage)
    with local_server(restored) as address, Peer(address) as alice:
        alice.login("alice")
        descriptor = open_support(alice)["payload"]
        assert descriptor["conversation_id"] == conversation_id
        snapshot = alice.request(MessageType.CONVERSATION_SYNC, {})
        conversation = next(item for item in snapshot["payload"]["conversations"]
                            if item["conversation_id"] == conversation_id)
        assert [item["text"] for item in conversation["messages"]] == [
            "Owned support question", "Owned operator reply",
        ]
    print("[ok] actual support target authority/auth/rollback/retry/send/fanout and storage reload")


def verify_sdk(binary: Path, **storage) -> None:
    app = ServerApplication(**storage)
    operator = register_operator(app)
    for available in (False, True):
        app.support_user_id = operator["user_id"] if available else ""
        with local_server(app) as address:
            child = subprocess.run(
                [str(binary.resolve()), address[0], str(address[1]),
                 "success" if available else "unavailable", operator["user_id"]],
                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30,
            )
            if child.returncode:
                print(child.stdout)
            assert child.returncode == 0 and "[ok] Qt-free SDK support conversation contract" in child.stdout
    restored = ServerApplication(support_user_id=operator["user_id"], **storage)
    records = [item for item in restored.state.conversations.values()
               if set(item.participant_user_ids) == {"u_alice", operator["user_id"]}]
    assert len(records) == 1 and any(item["text"] == "Owned C++ support question"
                                   for item in records[0].messages)
    print("[ok] actual Qt-free SDK received unavailable/success and durable support message")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--pg-dsn")
    args = parser.parse_args()
    for invalid in (None, 7, "x" * 257, "bad\0operator"):
        try:
            ServerApplication(support_user_id=invalid)
        except ValueError:
            pass
        else:
            raise AssertionError("Invalid server support configuration accepted")
    with tempfile.TemporaryDirectory(prefix="support-service-") as temporary:
        folder = Path(temporary)
        for storage in ({"db_file": str(folder / "support.sqlite3")},
                        {"state_file": str(folder / "support.json")}):
            verify_service(**storage)
        if args.binary is not None:
            verify_sdk(args.binary, db_file=str(folder / "sdk.sqlite3"))
        else:
            print("[unverified] actual SDK binary not supplied")
        if args.pg_dsn:
            verify_service(pg_dsn=args.pg_dsn)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
