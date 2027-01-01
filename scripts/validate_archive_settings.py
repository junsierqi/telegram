"""Exercise durable archive settings and incoming-message behavior over TCP."""
from __future__ import annotations

import argparse
import json
import sys
import tempfile
import threading
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import snapshot
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def check_archive(**storage):
    app = ServerApplication(**storage)
    app.auth_service.register(username="archive_stranger", password="archive_stranger_pw",
                              display_name="Archive Stranger", device_id="archive-fixture")
    get_rules = MessageType.ARCHIVE_SETTINGS_GET_REQUEST
    update_rules = MessageType.ARCHIVE_SETTINGS_UPDATE_REQUEST
    seeded = "conv_alice_bob"

    def set_policy(peer, revision, policy, auto=False):
        return peer.request(update_rules, {
            "expected_revision": revision, "unarchive_policy": policy, "archive_and_mute": auto,
        })

    def archive(peer, conversation_id=seeded):
        reply = peer.request(MessageType.CONVERSATION_ARCHIVE_TOGGLE_REQUEST, {
            "conversation_id": conversation_id, "archived": True,
        })
        assert reply["type"] == "conversation_archive_toggle_response", reply["payload"]

    def send(peer, chat_id, text):
        return peer.request(MessageType.MESSAGE_SEND, {"conversation_id": chat_id, "text": text})

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as stranger:
        alice.login("alice")
        bob.login("bob")
        stranger.login("archive_stranger")
        defaults = {"revision": 0, "unarchive_policy": "any_unmuted", "archive_and_mute": False}
        assert bob.request(get_rules, {})["payload"] == defaults
        archive(bob)
        counts = len(app.state.conversations[seeded].messages)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("failed message transaction")):
            assert send(alice, seeded, "must roll back")["payload"]["code"] == "unknown"
        assert len(app.state.conversations[seeded].messages) == counts and snapshot(bob, seeded)["archived"]
        assert send(alice, seeded, "unmuted message")["type"] == "message_deliver"
        assert not snapshot(bob, seeded)["archived"]
        assert any(frame["type"] == "conversation_preferences_changed"
                   and frame["payload"] == {"conversation_id": seeded, "archived": False, "muted_until_ms": 0}
                   for frame in bob.pending)
        assert set_policy(bob, 0, "invented")["payload"]["code"] == "invalid_archive_settings"
        assert set_policy(bob, 0, "none")["payload"]["revision"] == 1
        assert set_policy(bob, 0, "any_unmuted")["payload"]["code"] == "archive_settings_conflict"
        archive(bob)
        assert send(alice, seeded, "keep despite unread")["type"] == "message_deliver"
        assert snapshot(bob, seeded)["archived"]
        folder = {"folder_id": "keep", "name": "Stay Archive", "included_conversation_ids": [seeded]}
        reply = bob.request(MessageType.CHAT_FOLDERS_UPDATE_REQUEST, {"expected_revision": 0, "folders": [folder]})
        assert reply["type"] == "chat_folders_response", reply["payload"]
        assert set_policy(bob, 1, "not_in_folders_unmuted", True)["payload"]["revision"] == 2
        assert send(alice, seeded, "keep because in a folder")["type"] == "message_deliver"
        assert snapshot(bob, seeded)["archived"]
        bob.request(MessageType.CHAT_FOLDERS_UPDATE_REQUEST, {"expected_revision": 1, "folders": []})
        assert send(alice, seeded, "no longer in a folder")["type"] == "message_deliver"
        assert not snapshot(bob, seeded)["archived"]
        archive(bob)
        reply = bob.request(MessageType.CONVERSATION_MUTE_UPDATE_REQUEST, {"conversation_id": seeded, "muted_until_ms": -1})
        assert reply["type"] == "conversation_mute_update_response", reply["payload"]
        assert send(alice, seeded, "muted stays archived")["type"] == "message_deliver"
        assert snapshot(bob, seeded)["archived"] and not snapshot(alice, seeded)["archived"]

        unknown = open_chat(stranger, bob.actor)["conversation_id"]
        assert send(stranger, unknown, "first message from an unknown account")["type"] == "message_deliver"
        other_view = snapshot(bob, unknown)
        assert other_view["archived"] and other_view["muted_until_ms"] == -1
        stranger_view = snapshot(stranger, unknown)
        assert not stranger_view["archived"] and stranger_view["muted_until_ms"] == 0
        invited_group = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Group from a non-contact", "participant_user_ids": [bob.actor],
        })["payload"]["conversation_id"]
        assert snapshot(bob, invited_group)["archived"] and snapshot(bob, invited_group)["muted_until_ms"] == -1
        assert not snapshot(alice, invited_group)["archived"]
        assert any(frame["type"] == "conversation_updated" and frame["payload"]["conversation_id"] == invited_group
                   and frame["payload"]["archived"] and frame["payload"]["muted_until_ms"] == -1 for frame in bob.pending)
        channel = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Channel from a non-contact", "peer_kind": "channel",
        })["payload"]["conversation_id"]
        added = alice.request(MessageType.CONVERSATION_ADD_PARTICIPANT, {"conversation_id": channel, "user_id": bob.actor})
        assert added["type"] == "conversation_updated"
        assert snapshot(bob, channel)["archived"] and snapshot(bob, channel)["muted_until_ms"] == -1
        assert alice.request(get_rules, {})["payload"] == defaults
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("failed settings transaction")):
            assert set_policy(bob, 2, "none")["payload"]["code"] == "unknown"

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as bob:
        bob.login("bob")
        assert bob.request(get_rules, {})["payload"] == {
            "revision": 2, "unarchive_policy": "not_in_folders_unmuted", "archive_and_mute": True,
        }
        assert snapshot(bob, unknown)["archived"] and snapshot(bob, unknown)["muted_until_ms"] == -1
        assert snapshot(bob, invited_group)["archived"] and snapshot(bob, channel)["archived"]


def verify_failure_transaction(
    storage: dict[str, str], mode: str, concurrent: bool, storage_name: str,
) -> dict:
    """Exercise owned pre-write faults and real snapshots through authenticated TCP."""
    assert mode in ("policy", "automatic")
    app = ServerApplication(**storage)
    get = MessageType.ARCHIVE_SETTINGS_GET_REQUEST
    update = MessageType.ARCHIVE_SETTINGS_UPDATE_REQUEST
    with (
        local_server(app) as endpoint,
        Peer(endpoint) as owner,
        Peer(endpoint) as companion,
        Peer(endpoint) as other,
    ):
        owner.login("alice")
        companion.login("alice")
        other.login("bob")
        other_request = {
            "expected_revision": 0, "unarchive_policy": "none", "archive_and_mute": True,
        }
        saved_other = other.request(update, other_request)
        assert saved_other["type"] == "archive_settings_response"
        before = owner.request(get, {})["payload"]
        assert companion.request(get, {})["payload"] == before
        before_settings = deepcopy(app.state.account_settings)
        prior_events = sum(event["type"] == "archive_settings_response" for event in companion.pending)
        request = {
            "expected_revision": before["revision"],
            "unarchive_policy": "none" if mode == "policy" else before["unarchive_policy"],
            "archive_and_mute": True if mode == "automatic" else before["archive_and_mute"],
        }
        original_save = app.state.save_runtime_state
        original_update = app.archive_service.update
        context = threading.local()
        entered, release = threading.Event(), threading.Event()
        snapshot_started, snapshot_done = threading.Event(), threading.Event()
        results, errors = [], []

        def marked_update(*args, **kwargs):
            context.archive = True
            try:
                return original_update(*args, **kwargs)
            finally:
                context.archive = False

        def fail_save():
            if getattr(context, "archive", False):
                assert app.state.account_settings["u_alice"]["archive_revision"] == before["revision"] + 1
                entered.set()
                if not release.wait(10):
                    raise RuntimeError("Owned archive pre-write barrier expired")
                raise OSError("Owned archive pre-write failure")
            return original_save()

        def submit():
            try:
                results.append(owner.request(update, request))
            except Exception as exc:  # noqa: BLE001 - Forward worker failure to the main thread.
                errors.append(exc)

        def save_independent_snapshot():
            snapshot_started.set()
            try:
                original_save()
            except Exception as exc:  # noqa: BLE001 - Forward worker failure to the main thread.
                errors.append(exc)
            finally:
                snapshot_done.set()

        worker = threading.Thread(target=submit, name="owned-archive-update")
        snapshot_worker = threading.Thread(
            target=save_independent_snapshot, name="owned-archive-snapshot",
        )
        with (
            patch.object(app.archive_service, "update", side_effect=marked_update),
            patch.object(app.state, "save_runtime_state", side_effect=fail_save),
        ):
            worker.start()
            try:
                assert entered.wait(10), "Archive update did not reach owned failure point"
                if concurrent:
                    snapshot_worker.start()
                    assert snapshot_started.wait(10)
                    assert not snapshot_done.wait(0.2), (
                        "Independent snapshot crossed a staged failed archive mutation"
                    )
            finally:
                release.set()
                worker.join(10)
                if snapshot_worker.ident is not None:
                    snapshot_worker.join(10)
            assert not worker.is_alive() and not snapshot_worker.is_alive()
        assert not errors, errors
        assert len(results) == 1
        assert results[0]["type"] == "error" and results[0]["payload"]["code"] == "unknown"
        assert app.state.account_settings == before_settings
        assert owner.request(get, {})["payload"] == before
        assert companion.request(get, {})["payload"] == before
        assert other.request(get, {})["payload"] == saved_other["payload"]
        assert sum(event["type"] == "archive_settings_response" for event in companion.pending) == prior_events
        reopened = ServerApplication(**storage)
        assert reopened.state.account_settings == before_settings
        assert reopened.archive_service.get("u_alice").revision == before["revision"]
        accepted = owner.request(update, request)
        assert accepted["type"] == "archive_settings_response"
        saved = accepted["payload"]
        assert saved == {
            "revision": before["revision"] + 1,
            "unarchive_policy": request["unarchive_policy"],
            "archive_and_mute": request["archive_and_mute"],
        }
        assert companion.request(get, {})["payload"] == saved
        assert sum(event["type"] == "archive_settings_response" for event in companion.pending) == prior_events + 1
        stale = owner.request(update, request)
        assert stale["type"] == "error" and stale["payload"]["code"] == "archive_settings_conflict"
        assert owner.request(get, {})["payload"] == saved
        no_op = dict(request, expected_revision=saved["revision"])
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("No-op must not save")):
            assert owner.request(update, no_op)["payload"] == saved
        assert companion.request(get, {})["payload"] == saved
        assert sum(event["type"] == "archive_settings_response" for event in companion.pending) == prior_events + 1
        restored = ServerApplication(**storage)
        assert restored.archive_service.get("u_alice").revision == saved["revision"]
        assert restored.archive_service.get("u_alice").unarchive_policy == saved["unarchive_policy"]
        assert restored.archive_service.get("u_alice").archive_and_mute == saved["archive_and_mute"]
        assert other.request(get, {})["payload"] == saved_other["payload"]
        assert restored.state.account_settings["u_bob"] == before_settings["u_bob"]
    return {
        "passed": True, "storage": storage_name, "mode": mode, "concurrent": concurrent,
        "snapshot_blocked_through_rollback": concurrent,
        "failure_error": "unknown", "settings_rolled_back": True,
        "failed_change_not_durable": True, "retry_durable": True,
        "stale_revision_rejected": True, "no_op_does_not_save_or_publish": True,
        "other_owner_retained": True, "success_only_changed_event": True,
        "boundary": "Real authenticated local TCP/storage/reopen with explicit owned pre-write fault/barrier and independent original snapshot. Reopens share this process; original incoming-message/folder/notification behavior remains in unchanged check_archive. PG/distinct-process/Core/UI evidence separate.",
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    cases = []
    with tempfile.TemporaryDirectory(prefix="telegram-archive-settings-") as directory:
        check_archive(db_file=str(Path(directory) / "runtime.sqlite3"))
        print("[ok ] SQLite archive policies, incoming messages, account scope, rollback and restart")
        check_archive(state_file=str(Path(directory) / "runtime.json"))
        print("[ok ] JSON archive policies, incoming messages, account scope, rollback and restart")
        for storage_name in ("json", "sqlite"):
            key = "state_file" if storage_name == "json" else "db_file"
            for mode in ("policy", "automatic"):
                for concurrent in (False, True):
                    name = f"failure-{storage_name}-{mode}-{int(concurrent)}"
                    storage = {key: str(Path(directory) / name)}
                    cases.append(verify_failure_transaction(storage, mode, concurrent, storage_name))
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(json.dumps({
            "passed": True, "original_storage_scenarios": 2, "cases": cases,
            "boundary": "Original check_archive unchanged; eight actual authenticated TCP policy/automatic serial/concurrent JSON/SQLite rollback/snapshot/retry/reopen cases. Explicit owned pre-write fault/barrier and independent original real snapshot. Same-process reopens; PG/distinct service process/Core/native acceptance separate.",
        }, indent=2), encoding="utf-8")
