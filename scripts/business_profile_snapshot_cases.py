"""Owned real TCP/storage failure cases for the existing Business profile fields."""
from __future__ import annotations

import threading
from copy import deepcopy
from datetime import datetime, timezone
from unittest.mock import patch

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify_failure_transaction(
    storage: dict[str, str], feature: str, mode: str, concurrent: bool, storage_name: str,
) -> dict:
    """Check one admitted field through real RPCs and an independent original save."""
    assert feature in ("intro", "location") and mode in ("set", "reset")
    now = datetime(2026, 1, 15, tzinfo=timezone.utc).timestamp()
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    if feature == "intro":
        service = app.business_intro
        get = MessageType.BUSINESS_INTRO_GET_REQUEST
        update = MessageType.BUSINESS_INTRO_UPDATE_REQUEST
        response_type, event_type = "business_intro_response", "business_intro_changed"
        profile_key, conflict = "business_intro", "business_intro_conflict"
        configured = {"title": "Owned introduction", "description": "Temporary fixture", "greeting_icon": ""}
        cleared = {"title": "", "description": "", "greeting_icon": ""}
        published_configured = {"title": configured["title"], "description": configured["description"]}
    else:
        service = app.business_location
        get = MessageType.BUSINESS_LOCATION_GET_REQUEST
        update = MessageType.BUSINESS_LOCATION_UPDATE_REQUEST
        response_type, event_type = "business_location_response", "business_location_changed"
        profile_key, conflict = "business_location", "business_location_conflict"
        configured = {"address": "Owned test location", "latitude_e6": 1000000, "longitude_e6": 2000000}
        cleared = {"address": "", "latitude_e6": None, "longitude_e6": None}
        published_configured = dict(configured)
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    peer = {"conversation_id": "conv_alice_bob"}
    with (
        local_server(app) as endpoint,
        Peer(endpoint) as owner,
        Peer(endpoint) as companion,
        Peer(endpoint) as other,
    ):
        owner.login("alice")
        companion.login("alice")
        other.login("bob")
        denied = other.request(update, {**configured, "revision": 0})
        assert denied["type"] == "error" and denied["payload"]["code"] == "conversation_permission_denied"
        if mode == "reset":
            assert owner.request(update, {**configured, "revision": 0})["type"] == response_type
        # Save the other existing profile field through its real API first.
        if feature == "intro":
            unrelated = owner.request(MessageType.BUSINESS_LOCATION_UPDATE_REQUEST, {
                "address": "Other owned field", "latitude_e6": None,
                "longitude_e6": None, "revision": 0,
            })
            assert unrelated["type"] == "business_location_response"
        else:
            unrelated = owner.request(MessageType.BUSINESS_INTRO_UPDATE_REQUEST, {
                "title": "Other owned field", "description": "Preserved fixture",
                "greeting_icon": "", "revision": 0,
            })
            assert unrelated["type"] == "business_intro_response"
        before = owner.request(get, {})["payload"]
        assert companion.request(get, {})["payload"] == before
        other_before = other.request(get, {})["payload"]
        before_features = deepcopy(app.state.account_features)
        published_before = other.request(details, peer)["payload"][profile_key]
        assert published_before == (published_configured if mode == "reset" else {})
        prior_events = sum(event["type"] == event_type for event in companion.pending)
        values = configured if mode == "set" else cleared
        request = {**values, "revision": before["revision"]}
        original_save, original_update = app.state.save_runtime_state, service.update
        context = threading.local()
        entered, release = threading.Event(), threading.Event()
        snapshot_started, snapshot_done = threading.Event(), threading.Event()
        results, errors = [], []

        def marked_update(*args, **kwargs):
            context.profile = True
            try:
                return original_update(*args, **kwargs)
            finally:
                context.profile = False

        def fail_save():
            if getattr(context, "profile", False):
                assert app.state.account_features["u_alice"][profile_key]["revision"] == before["revision"] + 1
                entered.set()
                if not release.wait(10):
                    raise RuntimeError("Owned business-profile pre-write barrier expired")
                raise OSError("Owned business-profile pre-write failure")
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

        worker = threading.Thread(target=submit, name="owned-business-profile-update")
        snapshot_worker = threading.Thread(target=save_independent_snapshot, name="owned-business-profile-snapshot")
        with (
            patch.object(service, "update", side_effect=marked_update),
            patch.object(app.state, "save_runtime_state", side_effect=fail_save),
        ):
            worker.start()
            try:
                assert entered.wait(10), "Business profile update did not reach owned failure point"
                if concurrent:
                    snapshot_worker.start()
                    assert snapshot_started.wait(10)
                    assert not snapshot_done.wait(0.2), (
                        "Independent snapshot crossed a staged failed business-profile mutation"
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
        assert other.request(details, peer)["payload"][profile_key] == published_before
        assert sum(event["type"] == event_type for event in companion.pending) == prior_events
        reopened = ServerApplication(clock=lambda: now, **storage)
        assert reopened.state.account_features == before_features
        assert getattr(reopened, profile_key).get("u_alice") == before
        accepted = owner.request(update, request)
        assert accepted["type"] == response_type
        saved = accepted["payload"]
        assert saved == {**before, **values, "revision": before["revision"] + 1}
        assert companion.request(get, {})["payload"] == saved
        assert sum(event["type"] == event_type for event in companion.pending) == prior_events + 1
        published = published_configured if mode == "set" else {}
        assert other.request(details, peer)["payload"][profile_key] == published
        stale = owner.request(update, request)
        assert stale["type"] == "error" and stale["payload"]["code"] == conflict
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("No-op must not save")):
            assert owner.request(update, dict(request, revision=saved["revision"]))["payload"] == saved
        assert companion.request(get, {})["payload"] == saved
        assert sum(event["type"] == event_type for event in companion.pending) == prior_events + 1
        restored = ServerApplication(clock=lambda: now, **storage)
        assert getattr(restored, profile_key).get("u_alice") == saved
        expected_features = deepcopy(before_features)
        expected_features["u_alice"][profile_key] = {**values, "revision": before["revision"] + 1}
        assert restored.state.account_features == expected_features
        assert restored.state.account_features.get("u_bob") == before_features.get("u_bob")
        assert other.request(get, {})["payload"] == other_before
    return {
        "passed": True, "feature": feature, "storage": storage_name, "mode": mode,
        "concurrent": concurrent, "snapshot_blocked_through_rollback": concurrent,
        "failure_error": "unknown", "features_rolled_back": True,
        "failed_change_not_durable": True, "retry_durable": True,
        "stale_revision_rejected": True, "no_op_does_not_save_or_publish": True,
        "other_owner_retained": True, "other_profile_field_retained": True, "eligibility_denial_retained": True,
        "success_only_changed_event": True, "peer_publication_preserved": True,
        "boundary": "One existing Business profile field, actual authenticated owned TCP/storage with original-style eligibility/fixed-clock and explicit pre-write fault/barrier/independent original save. Same-process reopens. Original field-specific Unicode/coordinate/catalog/block/reset checks remain separate; physicalPG/distinct process/Core/native evidence separate. No purchase or real entitlement mutation.",
    }
