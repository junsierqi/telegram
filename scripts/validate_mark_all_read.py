"""Verify existing durable read APIs and the portable read-all executor over real TCP."""
from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import snapshot
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_group_pin_notifications import send
from scripts.validate_message_media_read import upload
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.state import ConversationRecord


def verify(storage: dict[str, str], core_binary: Path | None) -> None:
    app = ServerApplication(**storage)
    app.state.conversations["read_all_empty"] = ConversationRecord(
        conversation_id="read_all_empty", participant_user_ids=["u_alice"],
        title="Empty reminder", peer_kind="group", roles={"u_alice": "owner"},
    )
    app.state.save_runtime_state()
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        created = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Read-all independent contents", "participant_user_ids": [bob.actor],
        })
        assert created["type"] == "conversation_updated", created
        cid = created["payload"]["conversation_id"]
        target = send(alice, cid, "Reply target")
        text = send(bob, cid, "Unread text mention", reply_to_message_id=target)
        voice = upload(bob, cid, "voice", reply_to_message_id=target)
        send(bob, "conv_alice_bob", "Unread ordinary read-all message")
        deleted = send(bob, "conv_alice_bob", "Deleted latest inbox position")
        response = bob.request(MessageType.MESSAGE_DELETE, {
            "conversation_id": "conv_alice_bob", "message_id": deleted,
        })
        assert response["type"] == "message_deleted", "Delete fixture response type mismatch"
        marked = alice.request(MessageType.CONVERSATION_UNREAD_MARK_UPDATE_REQUEST, {
            "conversation_id": "read_all_empty", "unread_mark": True,
        })
        assert marked["type"] == "conversation_unread_mark_update_response", marked
        before = snapshot(alice, cid)
        assert before and before["mention_state"]["unread_count"] == 2
        if core_binary is not None:
            result = subprocess.run(
                [str(core_binary), endpoint[0], str(endpoint[1])], capture_output=True,
                text=True, encoding="utf-8", errors="replace", timeout=120, check=False,
            )
            assert result.returncode == 0, result.stdout + result.stderr
            assert "actual Core/service/account settlement ok" in result.stdout
        else:
            # Service-only sweep checks the existing API contract explicitly.
            # The compiled integration mode exercises the shared C++ executor instead.
            for conversation, identifier in ((cid, voice["message_id"]), ("conv_alice_bob", deleted)):
                read = alice.request(MessageType.MESSAGE_READ, {
                    "conversation_id": conversation, "message_id": identifier,
                })
                assert read["type"] == "message_read_update", "Durable read API failed"
            cleared = alice.request(MessageType.CONVERSATION_UNREAD_MARK_UPDATE_REQUEST, {
                "conversation_id": "read_all_empty", "unread_mark": False,
            })
            assert cleared["type"] == "conversation_unread_mark_update_response"
        after = snapshot(alice, cid)
        assert after and after["unread_count"] == 0
        assert snapshot(alice, "conv_alice_bob")["unread_count"] == 0
        assert after["mention_state"]["unread_count"] == 2
        rows = {row["message_id"]: row for row in after["messages"]}
        assert rows[text]["mention_status"]["unread"] is True
        assert rows[voice["message_id"]]["mention_status"]["unread"] is True
        assert rows[voice["message_id"]]["media_unread"] is True
        reloaded = ServerApplication(**storage)
        assert reloaded.chat_service.conversation_unread_state(cid, alice.actor).unread_count == 0
        assert "read_all_empty" not in reloaded.state.conversation_unread_marks.get(alice.actor, set())
        stored = reloaded.state.conversations[cid].messages
        assert all(not row.get("mention_read_user_ids") for row in stored)
        assert all(not row.get("media_read_user_ids") for row in stored)
    mode = "Core/TCP" if core_binary else "TCP service-only (C++ executor not run)"
    print("read-all actual", mode, "persistence/independent contents ok", next(iter(storage)))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--core-binary", type=Path, help="Also exercise the compiled shared executor")
    args = parser.parse_args()
    with TemporaryDirectory(prefix="telegram-read-all-") as directory:
        for key, filename in (("state_file", "state.json"), ("db_file", "state.sqlite")):
            verify({key: str(Path(directory) / filename)},
                   args.core_binary.resolve() if args.core_binary else None)


if __name__ == "__main__":
    main()
