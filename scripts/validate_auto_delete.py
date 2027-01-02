"""Check chat auto-delete rules and deadline delivery through the TCP service."""

from __future__ import annotations

import argparse
import json
import sys
import tempfile
import threading
from copy import deepcopy
from datetime import datetime, timezone
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import error, snapshot
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def check_auto_delete(**storage):
    app = ServerApplication(**storage)
    direct = "conv_alice_bob"
    clock = [app.chat_service._now_ms()]
    operation = MessageType.AUTO_DELETE_REQUEST

    def message(peer, conversation, text):
        result = peer.request(MessageType.MESSAGE_SEND, {"conversation_id": conversation, "text": text})
        assert result["type"] == "message_deliver", result
        return result["payload"]["message_id"]

    with (
        patch.object(app.chat_service, "_now_ms", side_effect=lambda: clock[0]),
        local_server(app) as endpoint,
        Peer(endpoint) as alice,
        Peer(endpoint) as bob,
    ):
        alice.login("alice")
        bob.login("bob")
        seeded = [row["message_id"] for row in snapshot(bob, direct)["messages"] if not row["deleted"]]
        existing = message(alice, direct, "Before enabling auto-delete")
        assert alice.request(operation, {"seconds": 5})["payload"]["seconds"] == 5
        assert bob.request(operation, {})["payload"]["seconds"] == 0
        assert alice.request(operation, {"conversation_id": direct})["payload"]["seconds"] == 0
        group = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "TTL group", "participant_user_ids": [bob.actor],
        })["payload"]["conversation_id"]
        assert snapshot(bob, group)["auto_delete_seconds"] == 5
        override = {"title": "Explicit group timer", "participant_user_ids": [bob.actor], "auto_delete_seconds": 0}
        explicit_group = alice.request(MessageType.CONVERSATION_CREATE, override)["payload"]["conversation_id"]
        assert snapshot(bob, explicit_group)["auto_delete_seconds"] == 0
        error(alice, MessageType.CONVERSATION_CREATE, {**override, "auto_delete_seconds": True}, "invalid_registration_payload")
        channel = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Channel does not inherit private defaults", "peer_kind": "channel",
        })["payload"]["conversation_id"]
        assert snapshot(alice, channel)["auto_delete_seconds"] == 0
        error(alice, operation, {"conversation_ids": [channel]}, "conversation_permission_denied")
        error(bob, operation, {"conversation_id": group, "seconds": 0}, "conversation_permission_denied")
        alice.request(operation, {"seconds": 10})
        error(bob, operation, {"conversation_ids": [direct, group]}, "conversation_permission_denied")
        assert snapshot(alice, direct)["auto_delete_seconds"] == 0
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture storage failure")):
            error(alice, operation, {"conversation_ids": [direct, group]}, "unknown")
        assert snapshot(alice, direct)["auto_delete_seconds"] == 0
        assert snapshot(alice, group)["auto_delete_seconds"] == 5
        assert alice.request(operation, {"conversation_ids": [direct, group]})["payload"]["seconds"] == 10
        assert snapshot(bob, direct)["auto_delete_seconds"] == 10
        assert snapshot(bob, group)["auto_delete_seconds"] == 10
        alice.request(operation, {"seconds": 5})
        alice.request(operation, {"conversation_id": direct, "seconds": 0})
        alice.request(operation, {"conversation_id": group, "seconds": 5})
        saved = open_chat(alice, alice.actor)["conversation_id"]
        error(alice, operation, {"conversation_id": saved, "seconds": 5}, "conversation_permission_denied")
        error(alice, operation, {"conversation_id": direct, "seconds": True}, "invalid_registration_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture storage failure")):
            error(alice, operation, {"conversation_id": direct, "seconds": 10}, "unknown")
        assert snapshot(bob, direct)["auto_delete_seconds"] == 0
        assert alice.request(operation, {"conversation_id": direct, "seconds": 5})["payload"]["seconds"] == 5
        assert snapshot(bob, direct)["auto_delete_seconds"] == 5
        expired = message(alice, direct, "Expired private text")
        attached = alice.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": direct, "filename": "expiry.txt", "size_bytes": 1, "content_b64": "YQ==",
        })["payload"]
        retained_file = alice.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": direct, "filename": "retained.txt", "size_bytes": 1, "content_b64": "Yg==",
        })["payload"]
        forwarded = alice.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": direct, "source_message_id": retained_file["message_id"],
            "target_conversation_id": saved,
        })
        assert forwarded["type"] == "message_deliver"
        alice.request(operation, {"conversation_id": direct, "seconds": 0})
        retained = message(alice, direct, "After turning auto-delete off")
        version = snapshot(bob, direct)["version"]
        when = clock[0] + 5_000
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture storage failure")):
            app.chat_service.expire_messages(now_ms=when)
        assert any(row.get("attachment_id") == attached["attachment_id"] for row in app.state.conversations[direct].messages)
        clock[0] = when
        delivered = set()
        while delivered != {expired, attached["message_id"], retained_file["message_id"]}:
            event = bob.pending.pop(0) if bob.pending else bob.read()
            if event["type"] == "message_deleted":
                delivered.add(event["payload"]["message_id"])
        result = snapshot(bob, direct)
        assert [row["message_id"] for row in result["messages"] if not row["deleted"]] == [*seeded, existing, retained]
        assert all(row["text"] == "" for row in result["messages"] if row["deleted"])
        sync = bob.request(MessageType.CONVERSATION_SYNC, {
            "cursors": {direct: retained}, "versions": {direct: version},
        })["payload"]
        change = next(item for item in sync["conversations"] if item["conversation_id"] == direct)
        assert {(event["kind"], event["message_id"]) for event in change["changes"]} == {
            ("message_deleted", mid) for mid in delivered
        }
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": attached["attachment_id"]}, "unknown_attachment")
        error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": retained_file["attachment_id"]}, "attachment_access_denied")
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {
            "attachment_id": retained_file["attachment_id"],
        })["payload"]["content_b64"] == "Yg=="
        assert not bob.request(MessageType.MESSAGE_SEARCH_REQUEST, {
            "query": "Expired private text", "conversation_id": direct,
        })["payload"]["results"]
        scheduled = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": group, "text": "New countdown on delivery", "scheduled_at_ms": clock[0] + 10_000,
        })["payload"]["message_id"]
        pending_expiry = message(alice, group, "Countdown persists after restart")

    restored = ServerApplication(**storage)
    with (
        patch.object(restored.chat_service, "_now_ms", side_effect=lambda: clock[0]),
        local_server(restored) as endpoint,
        Peer(endpoint) as alice,
        Peer(endpoint) as bob,
    ):
        alice.login("alice")
        bob.login("bob")
        assert alice.request(operation, {})["payload"]["seconds"] == 5
        assert [row["message_id"] for row in snapshot(bob, group)["messages"]] == [pending_expiry]
        clock[0] += 15_000
        snapshot(bob, group)
        row, = [row for row in restored.state.conversations[group].messages if not row.get("deleted")]
        assert row["message_id"] == scheduled and not row.get("deleted") and row["expires_at_ms"] == clock[0] + 5_000
        assert any(row["message_id"] == pending_expiry and row.get("deleted")
                   for row in restored.state.conversations[group].messages)
        clock[0] += 5_000
        row, = [row for row in snapshot(bob, group)["messages"] if row["message_id"] == scheduled]
        assert row["message_id"] == scheduled and row["deleted"] and not row["text"]


def verify_failure_transaction(
    storage: dict[str, str],
    route: str,
    mode: str,
    concurrent: bool,
    storage_name: str,
) -> dict:
    """Keep all selected timer records unchanged through failed durable saves."""
    assert route in ("default", "conversation", "apply") and mode in ("set", "clear")
    now = datetime(2026, 1, 15, tzinfo=timezone.utc).timestamp()
    app = ServerApplication(clock=lambda: now, **storage)
    operation = MessageType.AUTO_DELETE_REQUEST
    baseline, wanted = (0, 10) if mode == "set" else (10, 0)
    with (
        local_server(app) as endpoint,
        Peer(endpoint) as owner,
        Peer(endpoint) as companion,
        Peer(endpoint) as other,
    ):
        owner.login("alice")
        companion.login("alice")
        other.login("bob")
        assert (
            owner.request(
                MessageType.PROFILE_BIO_PRIVACY_UPDATE_REQUEST,
                {
                    "revision": 0,
                    "audience": "everybody",
                    "always": [],
                    "never": [],
                },
            )["type"]
            == "profile_bio_privacy_response"
        )
        assert other.request(operation, {"seconds": 7})["payload"]["seconds"] == 7
        direct = "conv_alice_bob"
        selected = owner.request(
            MessageType.CONVERSATION_CREATE,
            {
                "title": "Owned selected timer",
                "participant_user_ids": ["u_bob"],
                "auto_delete_seconds": 0,
            },
        )["payload"]["conversation_id"]
        untouched = owner.request(
            MessageType.CONVERSATION_CREATE,
            {
                "title": "Owned unselected timer",
                "participant_user_ids": ["u_bob"],
                "auto_delete_seconds": 6,
            },
        )["payload"]["conversation_id"]
        targets = (
            [direct, selected]
            if route == "apply"
            else [direct]
            if route == "conversation"
            else []
        )
        for cid in targets:
            assert (
                owner.request(
                    operation,
                    {
                        "conversation_id": cid,
                        "seconds": baseline,
                    },
                )["payload"]["seconds"]
                == baseline
            )
        default = baseline if route == "default" else wanted if route == "apply" else 20
        assert (
            owner.request(operation, {"seconds": default})["payload"]["seconds"]
            == default
        )
        request = (
            {"seconds": wanted}
            if route == "default"
            else {
                "conversation_id": direct,
                "seconds": wanted,
            }
            if route == "conversation"
            else {"conversation_ids": [direct, selected, direct]}
        )
        companion.request(operation, {})
        companion.pending.clear()
        settings = deepcopy(app.state.account_settings)
        conversations = deepcopy(app.state.conversations)
        features = deepcopy(app.state.account_features)
        avatars = deepcopy(app.state.avatar_blobs)
        attachments = deepcopy(app.state.attachments)
        original_save = app.state.save_runtime_state
        entered, release, started, done = (threading.Event() for _ in range(4))
        results, errors = [], []

        def fail_save():
            if route == "default":
                assert (
                    app.state.account_settings["u_alice"]["default_auto_delete_seconds"]
                    == wanted
                )
            else:
                assert all(
                    app.state.conversations[cid].auto_delete_seconds == wanted
                    for cid in targets
                )
                assert all(
                    app.state.conversations[cid].change_seq
                    == conversations[cid].change_seq + 1
                    for cid in targets
                )
            entered.set()
            if not release.wait(10):
                raise RuntimeError("Owned timer pre-write barrier expired")
            raise OSError("Owned timer pre-write failure")

        def update():
            try:
                results.append(owner.request(operation, request))
            except Exception as exc:  # noqa: BLE001 - Propagate worker failure to the caller.
                errors.append(exc)

        def snapshot():
            started.set()
            try:
                original_save()
            except Exception as exc:  # noqa: BLE001 - Propagate worker failure to the caller.
                errors.append(exc)
            finally:
                done.set()

        worker = threading.Thread(target=update, name="owned-timer-update")
        writer = threading.Thread(target=snapshot, name="owned-timer-snapshot")
        with patch.object(app.state, "save_runtime_state", side_effect=fail_save):
            worker.start()
            try:
                assert entered.wait(10)
                if concurrent:
                    writer.start()
                    assert started.wait(10)
                    assert not done.wait(0.2), (
                        "Independent snapshot crossed a failed timer mutation"
                    )
            finally:
                release.set()
                worker.join(10)
                if writer.ident is not None:
                    writer.join(10)
        assert not worker.is_alive() and not writer.is_alive() and not errors, errors
        assert len(results) == 1 and results[0]["type"] == "error"
        assert results[0]["payload"]["code"] == "unknown"
        assert (
            app.state.account_settings == settings
            and app.state.conversations == conversations
        )
        assert (
            app.state.account_features == features and app.state.avatar_blobs == avatars
        )
        assert app.state.attachments == attachments
        companion.request(operation, {})
        assert not any(
            frame["type"] == "conversation_updated" for frame in companion.pending
        )
        restored = ServerApplication(clock=lambda: now, **storage)
        assert (
            restored.state.account_settings == settings
            and restored.state.conversations == conversations
        )
        assert (
            restored.state.account_features == features
            and restored.state.avatar_blobs == avatars
        )
        assert restored.state.attachments == attachments
        accepted = owner.request(operation, request)
        assert (
            accepted["type"] == "auto_delete_response"
            and accepted["payload"]["seconds"] == wanted
        )
        expected_settings = deepcopy(settings)
        if route == "default":
            expected_settings["u_alice"]["default_auto_delete_seconds"] = wanted
        assert app.state.account_settings == expected_settings
        for cid, original in conversations.items():
            current = app.state.conversations[cid]
            if cid not in targets:
                assert current == original
            else:
                assert current.auto_delete_seconds == wanted
                assert current.change_seq == original.change_seq + 1
                assert current.changes[:-1] == original.changes
                assert current.changes[-1]["kind"] == "conversation_updated"
                expected = deepcopy(current)
                expected.auto_delete_seconds = original.auto_delete_seconds
                expected.change_seq, expected.changes = (
                    original.change_seq,
                    original.changes,
                )
                assert expected == original
        committed = deepcopy(app.state.conversations)
        companion.request(operation, {})
        assert sum(
            frame["type"] == "conversation_updated" for frame in companion.pending
        ) == len(targets)
        # Default updates retain their old repeat-save behavior; unchanged chat/batch updates do not save.
        if route == "default":
            with patch.object(
                app.state, "save_runtime_state", wraps=original_save
            ) as repeated:
                assert (
                    owner.request(operation, request)["payload"] == accepted["payload"]
                )
            assert repeated.call_count == 1
        else:
            with patch.object(
                app.state,
                "save_runtime_state",
                side_effect=AssertionError("Unchanged timers must not save"),
            ):
                assert (
                    owner.request(operation, request)["payload"] == accepted["payload"]
                )
        companion.request(operation, {})
        assert sum(
            frame["type"] == "conversation_updated" for frame in companion.pending
        ) == len(targets)
        assert other.request(operation, {})["payload"]["seconds"] == 7
        assert app.state.conversations[untouched] == conversations[untouched]
        restored = ServerApplication(clock=lambda: now, **storage)
        assert (
            restored.state.account_settings == expected_settings
            and restored.state.conversations == committed
        )
        assert (
            restored.state.account_features == features
            and restored.state.avatar_blobs == avatars
        )
        assert restored.state.attachments == attachments
    return {
        "passed": True,
        "route": route,
        "mode": mode,
        "concurrent": concurrent,
        "storage": storage_name,
        "snapshot_blocked_through_rollback": concurrent,
        "whole_settings_conversations_dependencies_preserved": True,
        "failed_change_not_durable": True,
        "retry_durable": True,
        "other_account_rule_and_unselected_conversation_retained": True,
        "change_sequence_log_and_success_only_events_retained": True,
        "default_repeat_save_and_chat_batch_noop_retained": True,
        "boundary": "Actual owned TCP/storage, fixed-clock/pre-write/barrier and original independent snapshot. Same-process reopen only; original deadline/media/permissions effects and physicalPG/distinct process/Core/native results separate. No new timer/version/no-op contract.",
    }



if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    rows = []
    with tempfile.TemporaryDirectory(prefix="telegram-auto-delete-") as directory:
        check_auto_delete(db_file=str(Path(directory) / "runtime.sqlite3"))
        print(
            "[ok ] SQLite auto-delete defaults, permissions, rollback, deadlines and restart"
        )
        check_auto_delete(state_file=str(Path(directory) / "runtime.json"))
        print(
            "[ok ] JSON auto-delete defaults, permissions, rollback, deadlines and restart"
        )
        for route in ("default", "conversation", "apply"):
            for storage_name in ("json", "sqlite"):
                key = "state_file" if storage_name == "json" else "db_file"
                for mode in ("set", "clear"):
                    for concurrent in (False, True):
                        label = f"{route}-{storage_name}-{mode}-{int(concurrent)}"
                        rows.append(
                            verify_failure_transaction(
                                {key: str(Path(directory) / label)},
                                route,
                                mode,
                                concurrent,
                                storage_name,
                            )
                        )
                        print("[ok] timer transaction", label, flush=True)
    assert len(rows) == 24
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(
            json.dumps(
                {
                    "passed": True,
                    "original_storage_scenarios": 2,
                    "cases": rows,
                },
                indent=2,
            ),
            encoding="utf-8",
        )
