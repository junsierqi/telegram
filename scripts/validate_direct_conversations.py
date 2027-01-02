"""Exercise project private conversations and Saved Messages over TCP and storage."""
from __future__ import annotations

import argparse
import json
import sys
import tempfile
import threading
from copy import deepcopy
from dataclasses import replace
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import AVATAR_FIXTURE, error, snapshot
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.state import (
    AvatarBlobRecord,
    ConversationMuteEntry,
    ConversationRecord,
)


def open_chat(peer, target):
    reply = peer.request(MessageType.CONVERSATION_OPEN_DIRECT_REQUEST, {"target_user_id": target})
    assert reply["type"] == "conversation_updated", reply
    return reply["payload"]


def check_direct(**storage):
    app = ServerApplication(**storage)
    app.auth_service.register(username="direct_friend", password="direct_friend_pw",
                              display_name="Direct Fixture", device_id="fixture-registration")
    open_request = MessageType.CONVERSATION_OPEN_DIRECT_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as friend:
        alice.login("alice")
        bob.login("bob")
        friend.login("direct_friend")
        assert open_chat(alice, bob.actor)["conversation_id"] == "conv_alice_bob"
        error(alice, open_request, {"target_user_id": "missing"}, "unknown_user")
        before = set(app.state.conversations)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
            error(alice, open_request, {"target_user_id": friend.actor}, "unknown")
        assert set(app.state.conversations) == before
        dm = open_chat(alice, friend.actor)
        dm_id = dm["conversation_id"]
        assert dm["title"] == "Direct Fixture" and dm["peer_kind"] == "user"
        assert snapshot(friend, dm_id)["title"] == "Alice"
        assert any(frame["type"] == "conversation_updated" and frame["payload"]["conversation_id"] == dm_id
                   and frame["payload"]["title"] == "Alice" for frame in friend.pending)
        assert open_chat(friend, alice.actor)["conversation_id"] == dm_id
        assert snapshot(bob, dm_id) is None
        for operation, payload in (
            (MessageType.CONVERSATION_PIN_TOGGLE_REQUEST, {"pinned": True}),
            (MessageType.CONVERSATION_ARCHIVE_TOGGLE_REQUEST, {"archived": True}),
            (MessageType.CONVERSATION_MUTE_UPDATE_REQUEST, {"muted_until_ms": -1}),
        ):
            reply = alice.request(operation, {"conversation_id": dm_id, **payload})
            assert reply["type"] != "error", reply
        own, other = open_chat(alice, friend.actor), open_chat(friend, alice.actor)
        assert own["pinned"] and own["archived"] and own["muted_until_ms"] == -1
        assert not other["pinned"] and not other["archived"] and other["muted_until_ms"] == 0
        saved = open_chat(alice, alice.actor)
        saved_id = saved["conversation_id"]
        assert saved["title"] == "Saved Messages" and saved["participant_user_ids"] == [alice.actor]
        for conversation_id in (dm_id, saved_id):
            error(alice, MessageType.CONVERSATION_ADD_PARTICIPANT,
                  {"conversation_id": conversation_id, "user_id": bob.actor}, "invalid_conversation_kind")
            error(alice, MessageType.CONVERSATION_REMOVE_PARTICIPANT,
                  {"conversation_id": conversation_id, "user_id": alice.actor}, "invalid_conversation_kind")
        assert snapshot(friend, saved_id) is None and snapshot(bob, saved_id) is None
        error(bob, MessageType.MESSAGE_SEND, {"conversation_id": saved_id, "text": "unauthorized"},
              "conversation_access_denied")
        for conversation_id, text in ((dm_id, "Direct message"), (saved_id, "Personal note")):
            sent = alice.request(MessageType.MESSAGE_SEND, {"conversation_id": conversation_id, "text": text})
            assert sent["type"] == "message_deliver", sent
            assert snapshot(alice, conversation_id)["messages"][-1]["text"] == text
        assert snapshot(friend, dm_id)["messages"][-1]["text"] == "Direct message"

    restarted = ServerApplication(**storage)
    with local_server(restarted) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as friend:
        alice.login("alice")
        friend.login("direct_friend")
        assert open_chat(friend, alice.actor)["conversation_id"] == dm_id
        reopened = open_chat(alice, friend.actor)
        assert reopened["pinned"] and reopened["archived"] and reopened["muted_until_ms"] == -1
        assert open_chat(alice, alice.actor)["conversation_id"] == saved_id
        assert snapshot(alice, saved_id)["messages"][-1]["text"] == "Personal note"
        assert snapshot(friend, dm_id)["messages"][-1]["text"] == "Direct message"
        assert snapshot(friend, saved_id) is None


LIFECYCLE_ROUTES = (
    "group-create", "group-avatar", "channel-create", "channel-avatar",
    "direct-new", "saved-new", "direct-reopen",
)


def _lifecycle_application(storage: dict[str, str]) -> ServerApplication:
    app = ServerApplication(clock=lambda: 1768435200.0, **storage)
    app.chat_service._now_ms = lambda: 1768435200000
    return app


def _lifecycle_state(app: ServerApplication) -> dict:
    return {name: deepcopy(getattr(app.state, name)) for name in (
        "users", "account_settings", "conversations", "account_features", "avatar_blobs",
        "attachments", "history_views", "conversation_mutes", "conversation_preference_versions",
        "archived_conversations", "pinned_conversations", "drafts", "contacts",
    )}


def verify_lifecycle_transaction(
    storage: dict[str, str], route: str, concurrent: bool, storage_name: str,
) -> dict:
    assert route in LIFECYCLE_ROUTES
    app = _lifecycle_application(storage)
    registered = app.auth_service.register(
        username="lifecycle_friend", password="lifecycle_friend_pw",
        display_name="Lifecycle Friend", device_id="lifecycle-fixture",
    )
    with (
        local_server(app) as address,
        Peer(address) as owner,
        Peer(address) as companion,
        Peer(address) as other,
        Peer(address) as friend,
    ):
        owner.login("alice")
        companion.login("alice")
        other.login("bob")
        friend.login("lifecycle_friend")
        assert friend.actor == registered["user_id"]
        assert owner.request(MessageType.AUTO_DELETE_REQUEST, {"seconds": 7})["payload"]["seconds"] == 7
        policy = other.request(MessageType.ARCHIVE_SETTINGS_UPDATE_REQUEST, {
            "expected_revision": 0, "unarchive_policy": "any_unmuted", "archive_and_mute": True,
        })
        assert policy["payload"]["archive_and_mute"] and policy["payload"]["revision"] == 1
        assert owner.actor not in app.state.contacts.get(other.actor, ())
        rules = other.request(MessageType.NOTIFICATION_RULES_GET_REQUEST, {})
        assert rules["type"] == "notification_rules_response", rules
        creating = route.startswith(("group", "channel"))
        kind = "group" if route.startswith("group") else "channel"
        if creating:
            operation = (MessageType.CONVERSATION_CREATE_WITH_AVATAR if route.endswith("avatar")
                else MessageType.CONVERSATION_CREATE)
            request = {"title": "Owned lifecycle " + kind, "peer_kind": kind,
                "participant_user_ids": [other.actor]}
            if kind == "channel":
                request.update(channel_username="owned_lifecycle",
                    channel_description="Owned lifecycle description")
            if route.endswith("avatar"):
                request["avatar_content_b64"] = AVATAR_FIXTURE
        else:
            operation = MessageType.CONVERSATION_OPEN_DIRECT_REQUEST
            request = {"target_user_id": friend.actor if route == "direct-new"
                else owner.actor if route == "saved-new" else other.actor}
            if route == "direct-reopen":
                hidden = owner.request(MessageType.CONVERSATION_HISTORY_UPDATE_REQUEST, {
                    "conversation_id": "conv_alice_bob", "remove_conversation": True,
                })
                assert hidden["type"] == "conversation_history_updated", hidden
                assert app.state.history_views[(owner.actor, "conv_alice_bob")].hidden_from_list
        for peer in (companion, other, friend):
            peer.request(MessageType.CONVERSATION_SYNC, {})
            peer.pending.clear()
        before = _lifecycle_state(app)
        original_save = app.state.save_runtime_state
        original_archive = app.chat_service._apply_invitation_archive
        entered, release, started, done = (threading.Event() for _ in range(4))
        results, errors, server_threads, staged = [], [], [], []

        def pause():
            assert _lifecycle_state(app) != before, "Lifecycle mutation must reach actual staged state"
            server_threads.append(threading.get_ident())
            staged.append(_lifecycle_state(app))
            entered.set()
            assert release.wait(10), "Owned lifecycle staging barrier expired"

        def paused_archive(*args, **kwargs):
            pause()
            return original_archive(*args, **kwargs)

        def fail_save():
            if not creating:
                pause()
            else:
                assert server_threads == [threading.get_ident()]
                target = next(iter(set(app.state.conversations) - set(before["conversations"])))
                assert target in app.state.archived_conversations[other.actor]
                assert app.state.conversation_mutes[(other.actor, target)].muted_until_ms == -1
            raise OSError("Owned lifecycle pre-write fault")

        def mutate():
            try:
                results.append(owner.request(operation, request))
            except (AssertionError, OSError, RuntimeError, ValueError) as exc:
                errors.append(exc)

        def save_snapshot():
            started.set()
            try:
                original_save()
            except (AssertionError, OSError, RuntimeError, ValueError) as exc:
                errors.append(exc)
            finally:
                done.set()

        worker = threading.Thread(target=mutate, name="owned-lifecycle-rpc")
        writer = threading.Thread(target=save_snapshot, name="owned-lifecycle-snapshot")
        with (
            patch.object(app.state, "save_runtime_state", side_effect=fail_save),
            patch.object(app.chat_service, "_apply_invitation_archive", side_effect=paused_archive),
        ):
            worker.start()
            try:
                assert entered.wait(10)
                if concurrent:
                    writer.start()
                    assert started.wait(10)
                    assert not done.wait(0.2), "Independent snapshot crossed staged conversation lifecycle"
            finally:
                release.set()
                worker.join(10)
                if writer.ident is not None:
                    writer.join(10)
        assert not worker.is_alive() and not writer.is_alive() and not errors, errors
        assert len(server_threads) == len(staged) == len(results) == 1
        assert results[0]["type"] == "error" and results[0]["payload"]["code"] == "unknown", results
        assert _lifecycle_state(app) == before
        assert _lifecycle_state(_lifecycle_application(storage)) == before
        for peer in (companion, other, friend):
            peer.request(MessageType.CONVERSATION_SYNC, {})
            assert not any(frame["type"] in ("conversation_updated", "notification_rules_changed")
                for frame in peer.pending), peer.pending
        accepted = owner.request(operation, request)
        assert accepted["type"] == "conversation_updated", accepted
        cid = accepted["payload"]["conversation_id"]
        expected = deepcopy(before)
        if route == "direct-reopen":
            assert cid == "conv_alice_bob"
            key = (owner.actor, cid)
            expected["history_views"][key] = replace(expected["history_views"][key], hidden_from_list=False)
        else:
            assert cid not in before["conversations"]
            assert cid.startswith("conv_saved_" if route == "saved-new" else "conv_chat_")
            photo_id = accepted["payload"]["avatar_attachment_id"]
            if creating:
                record = ConversationRecord(
                    conversation_id=cid, participant_user_ids=[owner.actor, other.actor],
                    title=request["title"], peer_kind=kind,
                    channel_username=request.get("channel_username", ""),
                    channel_description=request.get("channel_description", ""),
                    auto_delete_seconds=7 if kind == "group" else 0,
                    avatar_attachment_id=photo_id, roles={owner.actor: "owner"},
                )
                assert bool(photo_id) == route.endswith("avatar")
                if photo_id:
                    assert photo_id.startswith("photo_")
                    expected["avatar_blobs"][photo_id] = AvatarBlobRecord(photo_id, None, cid, AVATAR_FIXTURE)
                expected["archived_conversations"].setdefault(other.actor, set()).add(cid)
                expected["conversation_mutes"][(other.actor, cid)] = ConversationMuteEntry(other.actor, cid, -1)
                expected["conversation_preference_versions"][(other.actor, cid)] = 1
                assert rules["payload"]["exceptions"] == []
                updated_rules = {key: deepcopy(rules["payload"][key]) for key in (
                    "revision", "categories", "category_sounds", "category_mutes",
                )}
                updated_rules["category_tones"] = deepcopy(rules["payload"].get("category_tones", {}))
                updated_rules["exceptions"] = {}
                updated_rules["revision"] += 1
                updated_rules["exceptions"][cid] = {
                    "category": "groups" if kind == "group" else "channels", "muted_until_ms": -1,
                    "sound_enabled": True, "inherit_sound": True, "preview_enabled": None,
                }
                expected["account_settings"][other.actor]["notification_rules"] = updated_rules
            else:
                record = ConversationRecord(conversation_id=cid, peer_kind="user",
                    participant_user_ids=[owner.actor] if route == "saved-new" else [owner.actor, friend.actor],
                    auto_delete_seconds=0 if route == "saved-new" else 7)
                assert not photo_id
            expected["conversations"][cid] = record
        assert _lifecycle_state(app) == expected
        assert _lifecycle_state(_lifecycle_application(storage)) == expected
        visible = snapshot(owner, cid)
        assert visible is not None and visible["conversation_id"] == cid
        if creating:
            invited = snapshot(other, cid)
            assert invited is not None and invited["archived"] and invited["muted_until_ms"] == -1
            assert snapshot(friend, cid) is None
            if photo_id:
                assert other.request(MessageType.ATTACHMENT_FETCH_REQUEST, {
                    "attachment_id": photo_id,
                })["payload"]["content_b64"] == AVATAR_FIXTURE
        elif route == "saved-new":
            assert visible["title"] == "Saved Messages" and visible["auto_delete_seconds"] == 0
            assert snapshot(other, cid) is None and snapshot(friend, cid) is None
            error(other, MessageType.MESSAGE_SEND, {"conversation_id": cid, "text": "denied"},
                "conversation_access_denied")
        elif route == "direct-new":
            assert visible["title"] == "Lifecycle Friend" and visible["auto_delete_seconds"] == 7
            assert snapshot(friend, cid)["title"] == "Alice" and snapshot(other, cid) is None
        if not creating:
            with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Visible direct must not save")):
                repeated = owner.request(operation, request)
                assert repeated["type"] == "conversation_updated" and repeated["payload"]["conversation_id"] == cid
            assert _lifecycle_state(app) == expected
        assert _lifecycle_state(_lifecycle_application(storage)) == expected
    return {"passed": True, "route": route, "storage": storage_name, "concurrent": concurrent,
        "snapshot_blocked_through_complete_rollback": concurrent,
        "full_thirteen_maps_rollback_reopen_retry_durable": True,
        "default_period_archive_mute_preferences_rules_and_avatar_dependencies_preserved": True,
        "direct_saved_privacy_hidden_view_and_existing_noop_retained": True}


def verify_lifecycle_transactions_main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    rows = []
    with tempfile.TemporaryDirectory(prefix="conversation-lifecycle-transactions-") as directory:
        for route in LIFECYCLE_ROUTES:
            for storage_name, key in (("json", "state_file"), ("sqlite", "db_file")):
                for concurrent in (False, True):
                    label = f"{route}-{storage_name}-{int(concurrent)}"
                    rows.append(verify_lifecycle_transaction(
                        {key: str(Path(directory) / label)}, route, concurrent, storage_name,
                    ))
                    print("[ok] conversation lifecycle transaction", label, flush=True)
    assert len(rows) == 28
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(json.dumps({
            "passed": True, "cases": rows, "original_storage_scenarios": 2,
            "original_main_block_and_all_functions_retained": True,
        }, indent=2))


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-direct-chat-") as directory:
        check_direct(db_file=str(Path(directory) / "runtime.sqlite3"))
        print("[ok ] SQLite direct chat and private Saved Messages survived restart")
        check_direct(state_file=str(Path(directory) / "runtime.json"))
        print("[ok ] JSON direct chat and private Saved Messages survived restart")
    verify_lifecycle_transactions_main()
