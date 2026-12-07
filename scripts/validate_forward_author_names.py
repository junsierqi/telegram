"""Real TCP forward-author names; explicit fault/legacy records are fixtures."""

from __future__ import annotations

import json
import sys
import tempfile
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server, send
from scripts.validate_contact_batch import add_contact, seed_users
from scripts.validate_direct_conversations import open_chat
from scripts.validate_saved_message_sources import forward, public_only
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def snapshot(peer: Peer, conversation_id: str) -> dict:
    response = peer.request(MessageType.CONVERSATION_SYNC, {})
    assert response["type"] == "conversation_sync", response
    return next(row for row in response["payload"]["conversations"]
                if row["conversation_id"] == conversation_id)


def verify(**storage: str) -> None:
    app = ServerApplication(**storage)
    ids = seed_users(app)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob, Peer(address) as carol:
        for peer, name in ((alice, "alice"), (bob, "bob"), (carol, "carol")):
            peer.login(name)
        target = open_chat(bob, ids["carol"])["conversation_id"]
        saved = open_chat(carol, ids["carol"])["conversation_id"]
        bob_saved = open_chat(bob, ids["bob"])["conversation_id"]
        original = send(alice, "Public original author")
        copied = forward(bob, "conv_alice_bob", original["message_id"], target)
        saved_copy = forward(carol, target, copied["message_id"], saved)
        # Immediate-source groups only: no legacy author group can supply Alice's name.
        assert all(row.get("saved_source_conversation_id") for row in app.state.conversations[saved].messages)
        for peer, conversation in ((carol, target), (bob, target), (carol, saved)):
            descriptor = snapshot(peer, conversation)
            assert ids["alice"] not in descriptor["participant_user_ids"]
            assert descriptor["user_display_names"].get(ids["alice"]) == "Alice", (
                "Public forward author missing from existing name map", conversation,
            )
            public_only(descriptor)

        add_contact(carol, ids["alice"], "Carol private alias")
        add_contact(bob, ids["alice"], "Bob private alias")
        for peer in (carol, bob):
            descriptor = snapshot(peer, target)
            assert descriptor["user_display_names"][ids["alice"]] == "Alice"
            assert "private alias" not in json.dumps(descriptor), "Owner alias leaked into public map"

        assert alice.request(MessageType.FORWARD_PRIVACY_UPDATE_REQUEST, {
            "revision": 0, "audience": "nobody",
        })["type"] != "error"
        hidden = forward(bob, "conv_alice_bob", original["message_id"], bob_saved)
        assert hidden["forwarded_from_name"] == "Alice" and not hidden.get("forwarded_from_sender_user_id")
        hidden_descriptor = snapshot(bob, bob_saved)
        assert ids["alice"] not in hidden_descriptor["user_display_names"], "Hidden author identity was resolved"
        hidden_record = next(row for row in app.state.conversations[bob_saved].messages
                             if row["message_id"] == hidden["message_id"])
        # The private immediate source identifies a conversation, not a public author.
        assert hidden_record["saved_source_conversation_id"] == "conv_alice_bob"

        carol.pending.clear()
        bob.pending.clear()
        response = alice.request(MessageType.PROFILE_UPDATE_REQUEST, {"display_name": "Alice renamed"})
        assert response["type"] == "profile_response", response
        snapshot(carol, target)
        updates = [event["payload"] for event in carol.pending if event["type"] == "conversation_updated"]
        for conversation in (target, saved):
            assert any(row["conversation_id"] == conversation
                       and row["user_display_names"].get(ids["alice"]) == "Alice renamed"
                       for row in updates), "Public author rename did not invalidate related history"
        snapshot(bob, target)
        assert not any(event["type"] == "conversation_updated"
                       and event["payload"]["conversation_id"] == bob_saved for event in bob.pending), (
            "Unlinked hidden-only history was treated as an author dependency"
        )
        assert ids["alice"] not in snapshot(bob, bob_saved)["user_display_names"]
        assert hidden_record["forwarded_from_name"] == "Alice", "Historical hidden label changed"
        before = deepcopy(app.state._runtime_payload())
        carol.pending.clear()
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned rename failure")):
            failed = alice.request(MessageType.PROFILE_UPDATE_REQUEST, {"display_name": "Uncommitted name"})
        assert failed["type"] == "error"
        assert app.state._runtime_payload() == before, "Failed rename changed authoritative state"
        snapshot(carol, target)
        assert not any(event["type"] == "conversation_updated" for event in carol.pending), "Failed rename pushed"

        groups = carol.request(MessageType.SAVED_MESSAGES_GROUPS_REQUEST, {"limit": 50, "before": ""})
        assert groups["type"] == "saved_messages_groups_response", groups
        group = groups["payload"]["groups"][0]
        history = carol.request(MessageType.SAVED_MESSAGES_GROUP_HISTORY_REQUEST, {
            "group_id": group["group_id"], "before_message_id": "", "limit": 50,
        })
        assert history["type"] == "saved_messages_group_history_response", history
        assert history["payload"]["conversation"]["user_display_names"][ids["alice"]] == "Alice renamed"
        assert any(row["message_id"] == saved_copy["message_id"]
                   for row in history["payload"]["conversation"]["messages"])

        # Explicit owned stored-record fixtures exercise exclusion without weakening API checks.
        conversation = app.state.conversations[target]
        row = next(row for row in conversation.messages if row["message_id"] == copied["message_id"])
        baseline = deepcopy(row)
        for flag in ("scheduled", "deleted"):
            row[flag] = True
            assert ids["alice"] not in app.chat_service.conversation_user_display_names(target, ids["carol"])
            row.clear()
            row.update(baseline)
        assert app.chat_service.conversation_user_display_names(target, ids["alice"]) == {}, "Foreign history names leaked"
        app.state.save_runtime_state()

        removed = carol.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
            "conversation_id": target, "message_ids": [copied["message_id"]],
            "for_everyone": False, "request_id": "f" * 32,
        })
        assert removed["type"] == "message_delete_batch_response", removed.get("payload", {}).get("code")
        assert ids["alice"] not in snapshot(carol, target)["user_display_names"], "Locally hidden author leaked"
        assert snapshot(bob, target)["user_display_names"][ids["alice"]] == "Alice renamed"

    restored = ServerApplication(**storage)
    with local_server(restored) as address, Peer(address) as carol, Peer(address) as bob:
        carol.login("carol")
        bob.login("bob")
        assert ids["alice"] not in snapshot(carol, target)["user_display_names"]
        assert snapshot(bob, target)["user_display_names"][ids["alice"]] == "Alice renamed"
        assert snapshot(carol, saved)["user_display_names"][ids["alice"]] == "Alice renamed"
        assert ids["alice"] not in snapshot(bob, bob_saved)["user_display_names"]
        for peer, wanted in ((carol, "Carol private alias"), (bob, "Bob private alias")):
            contacts = peer.request(MessageType.CONTACT_LIST_REQUEST, {})["payload"]["contacts"]
            assert next(row["display_name"] for row in contacts if row["user_id"] == ids["alice"]) == wanted


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="forward-author-names-") as directory:
        for label, storage in (("JSON", {"state_file": str(Path(directory) / "state.json")}),
                               ("SQLite", {"db_file": str(Path(directory) / "state.sqlite3")})):
            verify(**storage)
            print("[ok]", label, "real public forward names, rename push, private aliases, hidden provenance, rollback and reload")


if __name__ == "__main__":
    main()
