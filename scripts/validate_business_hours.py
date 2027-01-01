"""Exercise the repeatable weekly schedule over the real service."""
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

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services import business_hours as business_hours_module


def verify_catalog_readiness() -> None:
    business_hours_module._timezones.cache_clear()
    now = [datetime(2026, 1, 15, tzinfo=timezone.utc).timestamp()]
    try:
        with patch.object(business_hours_module, "available_timezones",
                          wraps=business_hours_module.available_timezones) as enumeration:
            app = ServerApplication(clock=lambda: now[0])
            assert enumeration.call_count == 1, "Cold timezone catalog was not prepared before serving"
            with patch.object(business_hours_module, "available_timezones",
                              side_effect=AssertionError("Zone-file enumeration occurred after readiness")):
                with local_server(app) as address, Peer(address) as alice:
                    alice.login("alice")
                    reply = alice.request(MessageType.BUSINESS_TIMEZONES_REQUEST, {})
                    assert reply["type"] == "business_timezones_response"
                    winter = {item["id"]: item["utc_offset"] for item in reply["payload"]["timezones"]}
                    assert winter["America/New_York"] == -5 * 3600 and winter["UTC"] == 0
                    now[0] = datetime(2026, 7, 15, tzinfo=timezone.utc).timestamp()
                    reply = alice.request(MessageType.BUSINESS_TIMEZONES_REQUEST, {})
                    summer = {item["id"]: item["utc_offset"] for item in reply["payload"]["timezones"]}
                    assert summer["America/New_York"] == -4 * 3600 and summer["UTC"] == 0
                # A second application reuses zone objects without freezing the
                # request's current instant or repeating filesystem enumeration.
                ServerApplication(clock=lambda: now[0])
            assert enumeration.call_count == 1
    finally:
        business_hours_module._timezones.cache_clear()
    print("[ok ] cold timezone I/O finishes before serving; first RPC and DST remain correct")


def verify(**storage):
    now = datetime(2026, 1, 15, tzinfo=timezone.utc).timestamp()
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    get = MessageType.BUSINESS_HOURS_GET_REQUEST
    update = MessageType.BUSINESS_HOURS_UPDATE_REQUEST
    timezones = MessageType.BUSINESS_TIMEZONES_REQUEST
    peer_hours = MessageType.PEER_BUSINESS_HOURS_REQUEST
    alice_chat = {"conversation_id": "conv_alice_bob"}
    request = {
        "enabled": True, "timezone": "America/New_York", "revision": 0,
        "week": [{"start": 10020, "end": 10140}, {"start": 50, "end": 90}, {"start": 500, "end": 700}],
    }
    expected = [{"start": 0, "end": 90}, {"start": 500, "end": 700}, {"start": 10020, "end": 10080}]

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as second, Peer(endpoint) as bob:
        alice.login("alice")
        second.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"] == {
            "enabled": False, "timezone": "", "week": [], "revision": 0, "premium": True,
        }
        assert bob.request(peer_hours, alice_chat)["payload"] == {"available": False}
        winter = {zone["id"]: zone["utc_offset"] for zone in alice.request(timezones, {})["payload"]["timezones"]}
        assert winter["America/New_York"] == -5 * 3600 and winter["UTC"] == 0
        now = datetime(2026, 7, 15, tzinfo=timezone.utc).timestamp()
        summer = {zone["id"]: zone["utc_offset"] for zone in alice.request(timezones, {})["payload"]["timezones"]}
        assert summer["America/New_York"] == -4 * 3600
        assert bob.request(update, request)["payload"]["code"] == "conversation_permission_denied"
        assert alice.request(update, {**request, "timezone": "../New_York"})["payload"]["code"] == "invalid_input_payload"
        assert alice.request(update, {**request, "week": [{"start": 700, "end": 500}]})[
            "payload"]["code"] == "invalid_input_payload"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            assert alice.request(update, request)["type"] == "error"
        assert alice.request(get, {})["payload"]["revision"] == 0
        saved = alice.request(update, request)["payload"]
        assert saved["revision"] == 1 and saved["week"] == expected and saved["enabled"]
        assert second.request(get, {})["payload"] == saved
        assert any(frame["type"] == "business_hours_changed" and frame["payload"] == saved for frame in second.pending)
        assert bob.request(get, {})["payload"]["week"] == []
        assert second.request(update, request)["payload"]["code"] == "business_hours_conflict"
        assert not any(frame["type"] == "business_hours_changed" for frame in bob.pending)
        assert alice.request(update, {**request, "revision": 1})["payload"] == saved
        now = datetime(2026, 7, 20, 14, tzinfo=timezone.utc).timestamp()
        assert bob.request(peer_hours, alice_chat)["payload"] == {
            "available": True, "timezone": "America/New_York", "week": expected, "open_now": True,
        }
        now += 2 * 3600
        assert not bob.request(peer_hours, alice_chat)["payload"]["open_now"]
        assert alice.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": "u_bob"})["type"] != "error"
        assert bob.request(peer_hours, alice_chat)["payload"]["code"] == "blocked_by_recipient"
        assert alice.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": "u_bob"})["type"] != "error"
        assert bob.request(peer_hours, alice_chat)["payload"]["available"]

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(get, {})["payload"] == saved
        disabled = alice.request(update, {**request, "enabled": False, "revision": 1})["payload"]
        assert not disabled["enabled"] and disabled["week"] == expected and disabled["revision"] == 2
        with Peer(endpoint) as bob:
            bob.login("bob")
            assert bob.request(peer_hours, alice_chat)["payload"] == {"available": False}

    with local_server(ServerApplication(**storage)) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(get, {})["payload"] == disabled


def verify_failure_transaction(
    storage: dict[str, str], mode: str, concurrent: bool, storage_name: str,
) -> dict:
    """Exercise real TCP snapshots with original-style owned eligibility and clock."""
    assert mode in ("enable", "schedule")
    now = datetime(2026, 1, 15, tzinfo=timezone.utc).timestamp()
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    get = MessageType.BUSINESS_HOURS_GET_REQUEST
    update = MessageType.BUSINESS_HOURS_UPDATE_REQUEST
    peer_hours = MessageType.PEER_BUSINESS_HOURS_REQUEST
    peer = {"conversation_id": "conv_alice_bob"}
    initial = {"enabled": True, "timezone": "UTC", "revision": 0,
        "week": [{"start": 0, "end": 10080}]}
    with (
        local_server(app) as endpoint,
        Peer(endpoint) as owner,
        Peer(endpoint) as companion,
        Peer(endpoint) as other,
    ):
        owner.login("alice")
        companion.login("alice")
        other.login("bob")
        denied = other.request(update, initial)
        assert denied["type"] == "error" and denied["payload"]["code"] == "conversation_permission_denied"
        other_before = other.request(get, {})["payload"]
        if mode == "schedule":
            assert owner.request(update, initial)["type"] == "business_hours_response"
        before = owner.request(get, {})["payload"]
        assert companion.request(get, {})["payload"] == before
        before_features = deepcopy(app.state.account_features)
        published_before = other.request(peer_hours, peer)["payload"]
        prior_events = sum(event["type"] == "business_hours_changed" for event in companion.pending)
        request = {"enabled": True, "timezone": "UTC" if mode == "enable" else "America/New_York",
            "revision": before["revision"], "week": [{"start": 600, "end": 900}]}
        original_save = app.state.save_runtime_state
        original_update = app.business_hours.update
        context = threading.local()
        entered, release = threading.Event(), threading.Event()
        snapshot_started, snapshot_done = threading.Event(), threading.Event()
        results, errors = [], []

        def marked_update(*args, **kwargs):
            context.hours = True
            try:
                return original_update(*args, **kwargs)
            finally:
                context.hours = False

        def fail_save():
            if getattr(context, "hours", False):
                assert app.state.account_features["u_alice"]["business_hours"]["revision"] == before["revision"] + 1
                entered.set()
                if not release.wait(10):
                    raise RuntimeError("Owned business-hours pre-write barrier expired")
                raise OSError("Owned business-hours pre-write failure")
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

        worker = threading.Thread(target=submit, name="owned-business-hours-update")
        snapshot_worker = threading.Thread(target=save_independent_snapshot, name="owned-business-hours-snapshot")
        with (
            patch.object(app.business_hours, "update", side_effect=marked_update),
            patch.object(app.state, "save_runtime_state", side_effect=fail_save),
        ):
            worker.start()
            try:
                assert entered.wait(10), "Business hours update did not reach owned failure point"
                if concurrent:
                    snapshot_worker.start()
                    assert snapshot_started.wait(10)
                    assert not snapshot_done.wait(0.2), (
                        "Independent snapshot crossed a staged failed business-hours mutation"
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
        assert app.state.account_features == before_features
        assert owner.request(get, {})["payload"] == before
        assert companion.request(get, {})["payload"] == before
        assert other.request(get, {})["payload"] == other_before
        assert other.request(peer_hours, peer)["payload"] == published_before
        assert sum(event["type"] == "business_hours_changed" for event in companion.pending) == prior_events
        reopened = ServerApplication(clock=lambda: now, **storage)
        assert reopened.state.account_features == before_features
        assert reopened.business_hours.get("u_alice") == before
        accepted = owner.request(update, request)
        assert accepted["type"] == "business_hours_response"
        saved = accepted["payload"]
        assert saved == {**request, "revision": before["revision"] + 1, "premium": True}
        assert companion.request(get, {})["payload"] == saved
        assert sum(event["type"] == "business_hours_changed" for event in companion.pending) == prior_events + 1
        published = other.request(peer_hours, peer)["payload"]
        assert published["available"] and published["timezone"] == saved["timezone"]
        assert published["week"] == saved["week"]
        stale = owner.request(update, request)
        assert stale["type"] == "error" and stale["payload"]["code"] == "business_hours_conflict"
        no_op = dict(request, revision=saved["revision"])
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("No-op must not save")):
            assert owner.request(update, no_op)["payload"] == saved
        assert companion.request(get, {})["payload"] == saved
        assert sum(event["type"] == "business_hours_changed" for event in companion.pending) == prior_events + 1
        restored = ServerApplication(clock=lambda: now, **storage)
        assert restored.business_hours.get("u_alice") == saved
        assert restored.state.account_features.get("u_bob") == before_features.get("u_bob")
        assert other.request(get, {})["payload"] == other_before
    return {
        "passed": True, "storage": storage_name, "mode": mode, "concurrent": concurrent,
        "snapshot_blocked_through_rollback": concurrent,
        "failure_error": "unknown", "features_rolled_back": True,
        "failed_change_not_durable": True, "retry_durable": True,
        "stale_revision_rejected": True, "no_op_does_not_save_or_publish": True,
        "other_owner_retained": True, "eligibility_denial_retained": True,
        "success_only_changed_event": True, "peer_publication_preserved": True,
        "boundary": "Actual authenticated owned TCP/storage with original-style eligibility/fixed-clock fixtures, explicit pre-write fault/barrier and independent original snapshot. Same-process reopens. Original catalog/readiness/DST/normalization/disable/block checks retained separately; physicalPG/distinct process/Core/native evidence separate. No purchase or real entitlement change.",
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    cases = []
    verify_catalog_readiness()
    with tempfile.TemporaryDirectory(prefix="telegram-business-hours-") as directory:
        verify(db_file=str(Path(directory) / "hours.sqlite"))
        print("[ok ] SQLite weekly schedule, time zones, DST, conflict, rollback and restart")
        verify(state_file=str(Path(directory) / "hours.json"))
        print("[ok ] JSON weekly schedule, time zones, DST, conflict, rollback and restart")
        for storage_name in ("json", "sqlite"):
            key = "state_file" if storage_name == "json" else "db_file"
            for mode in ("enable", "schedule"):
                for concurrent in (False, True):
                    name = f"failure-{storage_name}-{mode}-{int(concurrent)}"
                    storage = {key: str(Path(directory) / name)}
                    cases.append(verify_failure_transaction(storage, mode, concurrent, storage_name))
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(json.dumps({
            "passed": True, "original_storage_scenarios": 2,
            "original_catalog_readiness_check": True, "cases": cases,
            "boundary": "Original verify_catalog_readiness and verify unchanged. Eight new actualTCP enable/schedule serial/concurrent JSON/SQLite snapshot rollback/retry/reopen cases, original-style owned eligibility/fixed-clock and explicit pre-write fault/barrier. No purchase or real entitlement change; physicalPG/distinct process/Core/native evidence separate.",
        }, indent=2), encoding="utf-8")
