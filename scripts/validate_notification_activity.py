"""Verify real owned notification activity and its authorization transaction boundaries."""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
from pathlib import Path
import sys
import subprocess
import tempfile
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T

LIST = T.NOTIFICATION_ACTIVITY_LIST_REQUEST
READ = T.NOTIFICATION_ACTIVITY_READ_REQUEST
CHANGED = "notification_activity_changed"


def activity_state(peer: Peer, **payload) -> dict:
    response = peer.request(LIST, payload)
    assert response["type"] == "notification_activity_response", response.get("payload", {}).get("code")
    return response["payload"]


def unread_activity(peer: Peer, **payload) -> dict:
    page = activity_state(peer, **payload)
    return {**page, "items": [item for item in page["items"] if item["unread"]]}


def verify_reactions(**storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob, Peer(address) as reader:
        alice.login("alice")
        bob.login("bob")
        reader.login("alice")
        assert unread_activity(alice) == {"items": [], "next_cursor": ""}
        sent = alice.request(T.MESSAGE_SEND, {"conversation_id": "conv_alice_bob", "text": "Actual reaction target"})
        message_id = sent["payload"]["message_id"]
        target = {"conversation_id": "conv_alice_bob", "message_id": message_id}

        def react(emoji: str) -> dict:
            return bob.request(T.MESSAGE_REACTION, {**target, "emoji": emoji})

        assert react("👍")["type"] == "message_reaction_updated"
        page = unread_activity(alice)
        assert len(page["items"]) == 1
        first = page["items"][0]
        assert first["kind"] == "reaction" and first["actor_user_id"] == "u_bob"
        assert first["unread"] and first["can_notify"] and not first["notify"]
        assert first["target_text"] == "Actual reaction target"
        pushes = [item for item in alice.pending if item["type"] == CHANGED]
        assert pushes and pushes[-1]["payload"]["items"][0]["notify"]
        assert pushes[-1]["actor_user_id"] == "u_alice" and pushes[-1]["session_id"] == alice.credential
        assert unread_activity(reader)["items"][0]["event_id"] == first["event_id"]
        assert not unread_activity(bob)["items"] and not any(item["type"] == CHANGED for item in bob.pending)
        rejected = bob.request(READ, {**target, "event_ids": [first["event_id"]]})
        assert rejected["type"] == "error" and rejected["payload"]["code"] == "conversation_permission_denied"
        for kind, payload in ((LIST, {"limit": True}), (LIST, {"cursor": "invalid!"}),
                              (READ, {**target, "event_ids": []}),
                              (READ, {**target, "event_ids": [1]}),
                              (READ, {**target, "conversation_id": [], "event_ids": [first["event_id"]]})):
            rejected = alice.request(kind, payload)
            assert rejected["type"] == "error" and rejected["payload"]["code"] == "invalid_input_payload"
        assert react("❤️")["type"] == "message_reaction_updated"
        assert unread_activity(alice)["items"][0]["event_id"] == first["event_id"]
        assert react("👍")["type"] == "message_reaction_updated"
        assert react("❤️")["type"] == "message_reaction_updated"
        assert not unread_activity(alice)["items"]
        assert react("👍")["type"] == "message_reaction_updated"
        latest = unread_activity(alice)["items"][0]
        assert latest["event_id"] != first["event_id"]
        old_read = alice.request(READ, {**target, "event_ids": [first["event_id"]]})
        assert old_read["type"] == "notification_activity_response" and not old_read["payload"]["items"]
        assert unread_activity(alice)["items"][0]["event_id"] == latest["event_id"]
        conversation = app.state.conversations["conv_alice_bob"]
        previous = deepcopy(conversation.messages), conversation.change_seq, deepcopy(conversation.changes)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned reaction/activity write failure")):
            failed = react("🔥")
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert (conversation.messages, conversation.change_seq, conversation.changes) == previous
        assert unread_activity(alice)["items"][0]["event_id"] == latest["event_id"]
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned activity read write failure")):
            failed = reader.request(READ, {**target, "event_ids": [latest["event_id"]]})
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert (conversation.messages, conversation.change_seq, conversation.changes) == previous
        restored = ServerApplication(**storage)
        assert restored.chat_service.list_notification_activity("u_alice")["items"][0]["event_id"] == latest["event_id"]
        done = reader.request(READ, {**target, "event_ids": [latest["event_id"]]})
        assert done["type"] == "notification_activity_response" and not done["payload"]["items"][0]["unread"]
        assert not unread_activity(alice)["items"] and not unread_activity(reader)["items"]
        marker = activity_state(alice)["items"][0]
        assert not marker["unread"] and marker["version"] > latest["version"]
        assert react("🔥")["type"] == "message_reaction_updated"
        secondary = activity_state(alice)["items"][0]
        assert secondary["event_id"] == marker["event_id"]
        assert not secondary["unread"], "Existing read reactor became unread after adding a second emoji"
    assert not any(item["unread"] for item in ServerApplication(**storage).chat_service.list_notification_activity("u_alice")["items"])
    print("[ok] actual TCP message-owned reaction activity, owner push, read IDs, removal, rollback and durable reload")


def verify_polls(**storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")

        def create(settings: dict) -> dict:
            response = alice.request(T.POLL_CREATE_CONFIGURED_REQUEST, {
                "conversation_id": "conv_alice_bob", "question": "Actual vote target",
                "options": ["First", "Second"], "multiple_choice": False, "settings": settings,
            })
            assert response["type"] == "poll_updated", response.get("payload", {}).get("code")
            return {"conversation_id": "conv_alice_bob", "message_id": response["payload"]["message_id"]}

        public = create({"public_votes": True})
        assert alice.request(T.POLL_VOTE_REQUEST, {**public, "option_indices": [0]})["type"] == "poll_updated"
        assert not unread_activity(alice)["items"], "Self-vote created owner activity"
        first_vote = {**public, "option_indices": [0]}
        assert bob.request(T.POLL_VOTE_REQUEST, first_vote)["type"] == "poll_updated"
        item = unread_activity(alice)["items"][0]
        assert item["kind"] == "poll_vote" and item["poll_option"] == "First"
        assert item["poll_question"] == "Actual vote target" and item["can_notify"] and not item["notify"]
        alice.pending.clear()
        conversation = app.state.conversations["conv_alice_bob"]
        previous = deepcopy(conversation.messages), conversation.change_seq, deepcopy(conversation.changes)
        assert bob.request(T.POLL_VOTE_REQUEST, first_vote)["type"] == "poll_updated"
        assert (conversation.messages, conversation.change_seq, conversation.changes) == previous
        assert unread_activity(alice)["items"][0]["event_id"] == item["event_id"]
        assert not any(value["type"] == CHANGED for value in alice.pending), "No-op vote emitted activity"
        assert bob.request(T.POLL_VOTE_REQUEST, {**public, "option_indices": [1]})["type"] == "poll_updated"
        changed = unread_activity(alice)["items"][0]
        assert changed["event_id"] == item["event_id"] and changed["poll_option"] == "Second"
        pushes = [value for value in alice.pending if value["type"] == CHANGED]
        assert pushes and not pushes[-1]["payload"]["items"][0]["notify"], "Revote retriggered notification"
        previous = deepcopy(conversation.messages), conversation.change_seq, deepcopy(conversation.changes)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned poll/activity write failure")):
            failed = bob.request(T.POLL_VOTE_REQUEST, first_vote)
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert (conversation.messages, conversation.change_seq, conversation.changes) == previous
        restored = ServerApplication(**storage)
        assert restored.chat_service.list_notification_activity("u_alice")["items"][0]["poll_option"] == "Second"
        assert alice.request(READ, {**public, "event_ids": [item["event_id"]]})["type"] == "notification_activity_response"
        assert bob.request(T.POLL_VOTE_REQUEST, first_vote)["type"] == "poll_updated"
        assert not unread_activity(alice)["items"], "Read voter became new unread activity on revote"
        for settings in ({"public_votes": False}, {"public_votes": True, "hide_results": True,
                                                   "close_at_ms": int(time.time() * 1000) + 60000}):
            private = create(settings)
            assert bob.request(T.POLL_VOTE_REQUEST, {**private, "option_indices": [0]})["type"] == "poll_updated"
            assert not unread_activity(alice)["items"], "Private voter identity leaked through activity"
        retry = create({"public_votes": True})
        previous = deepcopy(conversation.messages), conversation.change_seq, deepcopy(conversation.changes)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned first vote write failure")):
            failed = bob.request(T.POLL_VOTE_REQUEST, {**retry, "option_indices": [0]})
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert (conversation.messages, conversation.change_seq, conversation.changes) == previous
        assert bob.request(T.POLL_VOTE_REQUEST, {**retry, "option_indices": [0]})["type"] == "poll_updated"
        assert len(unread_activity(alice)["items"]) == 1
    assert sum(item["unread"] for item in ServerApplication(**storage).chat_service.list_notification_activity("u_alice")["items"]) == 1
    print("[ok] actual TCP public-vote activity, quiet self/private/no-op/revote, atomic rollback, read and reload")


def verify_block_rollback(**storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        previous = deepcopy(app.state.blocked_users)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned failed block write")):
            failed = alice.request(T.BLOCK_USER_REQUEST, {"target_user_id": "u_bob"})
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert app.state.blocked_users == previous
        assert ServerApplication(**storage).state.blocked_users == previous
        sent = bob.request(T.MESSAGE_SEND, {"conversation_id": "conv_alice_bob", "text": "Allowed after failed block"})
        assert sent["type"] == "message_deliver"
        assert alice.request(T.BLOCK_USER_REQUEST, {"target_user_id": "u_bob"})["type"] != "error"
        previous = deepcopy(app.state.blocked_users)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned failed unblock write")):
            failed = alice.request(T.UNBLOCK_USER_REQUEST, {"target_user_id": "u_bob"})
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert app.state.blocked_users == previous
        assert ServerApplication(**storage).state.blocked_users == previous
        denied = bob.request(T.MESSAGE_SEND, {"conversation_id": "conv_alice_bob", "text": "Denied after failed unblock"})
        assert denied["type"] == "error"
        assert alice.request(T.UNBLOCK_USER_REQUEST, {"target_user_id": "u_bob"})["type"] != "error"
        sent = bob.request(T.MESSAGE_SEND, {"conversation_id": "conv_alice_bob", "text": "Allowed after actual unblock"})
        assert sent["type"] == "message_deliver"
    assert not ServerApplication(**storage).block_mute_service.is_blocked_by("u_alice", "u_bob")
    print("[ok] actual TCP failed block/unblock authorization rollback, retry and durable reload")


def verify_policy(**storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")

        def write(kind, payload):
            response = alice.request(kind, payload)
            assert response["type"] != "error", response.get("payload", {}).get("code")
            return response["payload"]

        group = write(T.CONVERSATION_CREATE, {"participant_user_ids": ["u_bob"], "title": "Actual activity policies"})
        conversation_id = group["conversation_id"]

        def target(label: str, expected: bool) -> dict:
            message = write(T.MESSAGE_SEND, {"conversation_id": conversation_id, "text": label})
            response = bob.request(T.MESSAGE_REACTION, {
                "conversation_id": conversation_id, "message_id": message["message_id"], "emoji": "+",
            })
            assert response["type"] == "message_reaction_updated"
            current = next(item for item in activity_state(alice)["items"]
                           if item["message_id"] == message["message_id"])
            assert current["unread"] and current["can_notify"] == expected
            assert not current["notify"], "Initial synchronization requested historical alerts"
            pushes = [item for item in alice.pending if item["type"] == CHANGED
                      and item["payload"]["items"][0]["message_id"] == message["message_id"]]
            assert pushes and pushes[-1]["payload"]["items"][0]["notify"] == expected
            verified = write(T.NOTIFICATION_ACTIVITY_GET_REQUEST, {
                "conversation_id": conversation_id, "message_id": message["message_id"], "event_id": current["event_id"],
            })
            assert len(verified["items"]) == 1 and verified["items"][0]["can_notify"] == expected
            assert not verified["items"][0]["notify"]
            return current

        target("Default actual eligibility", True)
        write(T.CONVERSATION_MUTE_UPDATE_REQUEST, {"conversation_id": conversation_id, "muted_until_ms": -1})
        rules = write(T.NOTIFICATION_RULES_GET_REQUEST, {})
        write(T.NOTIFICATION_RULES_UPDATE_REQUEST, {"revision": rules["revision"], "category": "groups", "enabled": False})
        target("Muted target group still permits reactor notifications", True)
        write(T.CONVERSATION_MUTE_UPDATE_REQUEST, {"conversation_id": "conv_alice_bob", "muted_until_ms": -1})
        target("Muted reactor private peer suppresses notification", False)
        write(T.CONVERSATION_MUTE_UPDATE_REQUEST, {"conversation_id": "conv_alice_bob", "muted_until_ms": 0})
        write(T.CONTACT_ADD, {"target_user_id": "u_bob"})
        settings = write(T.REACTION_NOTIFICATION_SETTINGS_GET_REQUEST, {})
        write(T.REACTION_NOTIFICATION_SETTINGS_UPDATE_REQUEST, {
            "revision": settings["revision"], "messages_from": 1, "show_previews": False,
        })
        contact = target("Directed contact permits notification", True)
        assert not contact["show_sender"]
        write(T.CONTACT_REMOVE, {"target_user_id": "u_bob"})
        target("Noncontact remains unread without notification", False)
        write(T.CONTACT_ADD, {"target_user_id": "u_bob"})
        target("Contact restoration permits future event", True)
        settings = write(T.REACTION_NOTIFICATION_SETTINGS_GET_REQUEST, {})
        write(T.REACTION_NOTIFICATION_SETTINGS_UPDATE_REQUEST, {"revision": settings["revision"], "messages_from": 0})
        target("None suppresses banner but retains unread", False)
        settings = write(T.REACTION_NOTIFICATION_SETTINGS_GET_REQUEST, {})
        write(T.REACTION_NOTIFICATION_SETTINGS_UPDATE_REQUEST, {"revision": settings["revision"], "messages_from": 2})
        write(T.BLOCK_USER_REQUEST, {"target_user_id": "u_bob"})
        target("Blocked group reactor cannot notify", False)
        write(T.UNBLOCK_USER_REQUEST, {"target_user_id": "u_bob"})
        write(T.ACCOUNT_SETTINGS_UPDATE_REQUEST, {"notifications_enabled": False, "message_preview_enabled": False})
        hidden = target("Disabled account preserves unread privately", False)
        assert not hidden["show_preview"]
        write(T.ACCOUNT_SETTINGS_UPDATE_REQUEST, {"notifications_enabled": True, "message_preview_enabled": False})
        hidden = target("Content preview disabled independently", True)
        assert not hidden["show_preview"]
        owner_export = write(T.ACCOUNT_EXPORT_REQUEST, {})
        foreign_export = bob.request(T.ACCOUNT_EXPORT_REQUEST, {})
        assert "notification_activity" not in str(owner_export)
        assert "notification_activity" not in str(foreign_export["payload"])
        removed = bob.request(T.ACCOUNT_DELETE_REQUEST, {"password": "bob_pw"})
        assert removed["type"] == "account_delete_response"
        assert not activity_state(alice)["items"]
        for conversation in app.state.conversations.values():
            for message in conversation.messages:
                assert not any(item.get("actor_user_id") == "u_bob"
                               for item in message.get("notification_activity", []))
    assert not ServerApplication(**storage).chat_service.list_notification_activity("u_alice")["items"]
    print("[ok] actual TCP contact/source/block/reactor-mute/target-group-mute/privacy/quiet verification/export/delete policies")


def verify_sdk(binary: Path, **storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address:
        result = subprocess.run([str(binary.resolve()), address[0], str(address[1])],
                                capture_output=True, text=True, timeout=70)
        assert result.returncode == 0, result.stdout + result.stderr
        assert "actual Qt-free activity RPC/push/owner/reaction/public-vote/cursor/read/quiet restore ok" in result.stdout
    assert not any(item["unread"] for item in ServerApplication(**storage).chat_service.list_notification_activity("u_alice")["items"])
    print("[ok] actual Qt-free activity RPC/push/owner/reaction/public-vote/cursor/read/quiet restore and reload")


def verify_pagination(**storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as owner, Peer(address) as actor:
        owner.login("alice")
        actor.login("bob")
        expected = set()
        for index in range(25):
            if index:
                time.sleep(.21)
            sent = owner.request(T.MESSAGE_SEND, {
                "conversation_id": "conv_alice_bob", "text": "界" * 4090 + str(index),
            })
            assert sent["type"] != "error", sent.get("payload", {}).get("code")
            response = actor.request(T.MESSAGE_REACTION, {
                "conversation_id": "conv_alice_bob", "message_id": sent["payload"]["message_id"],
                "emoji": "👍",
            })
            assert response["type"] == "message_reaction_updated"
            expected.add(sent["payload"]["message_id"])
        for limit in (7, 100):
            cursor = ""
            seen = set()
            cursors = set()
            pages = 0
            while True:
                page = activity_state(owner, cursor=cursor, limit=limit)
                assert 0 < len(page["items"]) <= limit
                encoded = sum(len(json.dumps(item, ensure_ascii=True).encode("ascii"))
                              for item in page["items"])
                assert encoded <= 512 * 1024, encoded
                for item in page["items"]:
                    assert item["message_id"] not in seen
                    seen.add(item["message_id"])
                pages += 1
                cursor = page["next_cursor"]
                if not cursor:
                    break
                assert cursor not in cursors
                cursors.add(cursor)
            assert seen == expected and pages > 1
        assert not activity_state(actor)["items"]
    restored = ServerApplication(**storage).chat_service.list_notification_activity("u_alice", limit=7)
    assert len(restored["items"]) == 7 and restored["next_cursor"]
    print("[ok] actual TCP multi-page count/encoded-byte bounds, Unicode, cursor uniqueness, owner and reload")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--block-only", action="store_true")
    parser.add_argument("--reactions-only", action="store_true")
    parser.add_argument("--polls-only", action="store_true")
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--sdk-only", action="store_true")
    parser.add_argument("--policy-only", action="store_true")
    parser.add_argument("--pagination-only", action="store_true")
    args = parser.parse_args()
    if args.sdk_only and args.binary is None:
        parser.error("--sdk-only requires --binary")
    selected = [
        ("block", args.block_only, verify_block_rollback),
        ("reactions", args.reactions_only, verify_reactions),
        ("polls", args.polls_only, verify_polls),
        ("policy", args.policy_only, verify_policy),
        ("pagination", args.pagination_only, verify_pagination),
    ]
    explicit = any(enabled for _, enabled, _ in selected) or args.sdk_only
    with tempfile.TemporaryDirectory(prefix="notification-activity-") as temporary:
        folder = Path(temporary)
        for name, enabled, check in selected:
            if not explicit or enabled:
                for key, suffix in (("state_file", "json"), ("db_file", "sqlite3")):
                    check(**{key: str(folder / (name + "." + suffix))})
        if args.binary is not None and (not explicit or args.sdk_only):
            for key, suffix in (("state_file", "json"), ("db_file", "sqlite3")):
                verify_sdk(args.binary, **{key: str(folder / ("sdk." + suffix))})
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
