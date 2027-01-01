"""Verify existing privacy rule and public-avatar snapshot transactions over TCP."""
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

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import AVATAR_FIXTURE
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T
from server.server.state import AvatarBlobRecord


def _definition(app: ServerApplication, route: str) -> dict:
    definitions = {
        "message": {"service": app.chat_service.message_privacy,
            "get": T.MESSAGE_PRIVACY_GET_REQUEST, "update": T.MESSAGE_PRIVACY_UPDATE_REQUEST,
            "key": "message_privacy", "response": "message_privacy_response", "changed": "message_privacy_changed",
            "conflict": "message_privacy_conflict", "restricted": "contacts_or_premium", "lists": False, "premium": True},
        "voice": {"service": app.voice_privacy,
            "get": T.VOICE_PRIVACY_GET_REQUEST, "update": T.VOICE_PRIVACY_SET_REQUEST,
            "key": "voice_privacy", "response": "voice_privacy_response", "changed": "voice_privacy_changed",
            "conflict": "voice_privacy_conflict", "restricted": "nobody", "lists": True, "premium": True},
        "presence": {"service": app.presence_service.privacy,
            "get": T.PRESENCE_PRIVACY_GET_REQUEST, "update": T.PRESENCE_PRIVACY_UPDATE_REQUEST,
            "key": "presence_privacy", "response": "presence_privacy_response", "changed": "presence_privacy_changed",
            "conflict": "presence_privacy_conflict", "restricted": "nobody", "lists": True, "premium": False},
        "calls": {"service": app.call_session_service.privacy,
            "get": T.CALL_PRIVACY_GET_REQUEST, "update": T.CALL_PRIVACY_UPDATE_REQUEST,
            "key": "call_privacy", "response": "call_privacy_response", "changed": "call_privacy_changed",
            "conflict": "call_privacy_conflict", "restricted": "nobody", "lists": True, "premium": False},
        "forward": {"service": app.chat_service.forward_privacy,
            "get": T.FORWARD_PRIVACY_GET_REQUEST, "update": T.FORWARD_PRIVACY_UPDATE_REQUEST,
            "key": "forward_privacy", "response": "forward_privacy_response", "changed": "forward_privacy_changed",
            "conflict": "forward_privacy_conflict", "restricted": "nobody", "lists": True, "premium": False},
        "photo": {"service": app.chat_service.profile_photo_privacy,
            "get": T.PROFILE_PHOTO_PRIVACY_GET_REQUEST, "update": T.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST,
            "key": "profile_photo_privacy", "response": "profile_photo_privacy_response", "changed": "profile_photo_privacy_changed",
            "conflict": "profile_photo_privacy_conflict", "restricted": "nobody", "lists": True, "premium": False},
        "bio": {"service": app.chat_service.profile_bio_privacy,
            "get": T.PROFILE_BIO_PRIVACY_GET_REQUEST, "update": T.PROFILE_BIO_PRIVACY_UPDATE_REQUEST,
            "key": "profile_bio_privacy", "response": "profile_bio_privacy_response", "changed": "profile_bio_privacy_changed",
            "conflict": "profile_bio_privacy_conflict", "restricted": "nobody", "lists": True, "premium": False},
    }
    if route == "photo_public":
        return {**definitions["photo"], "outer_avatar": True}
    assert route in definitions
    return {**definitions[route], "outer_avatar": False}


def _request(definition: dict, revision: int, audience: str) -> dict:
    result = {"revision": revision, "audience": audience}
    if definition["lists"]:
        result.update(always=[], never=[])
    return result


def verify_failure_transaction(
    storage: dict[str, str], route: str, mode: str, concurrent: bool, storage_name: str,
) -> dict:
    """Keep each admitted rule and outer avatar dependency unchanged on failed save."""
    assert mode in ("restrict", "relax")
    now = datetime(2026, 1, 15, tzinfo=timezone.utc).timestamp()
    app = ServerApplication(clock=lambda: now, **storage)
    definition = _definition(app, route)
    if definition["premium"]:
        app.state.account_features["u_alice"] = {"premium": True}
    service = definition["service"]
    get, update = definition["get"], definition["update"]
    outer_avatar = definition["outer_avatar"]
    with (
        local_server(app) as endpoint,
        Peer(endpoint) as owner,
        Peer(endpoint) as companion,
        Peer(endpoint) as other,
    ):
        owner.login("alice")
        companion.login("alice")
        other.login("bob")
        # Preserve another rule and another account through actual admitted APIs.
        other_rule = T.CALL_PRIVACY_UPDATE_REQUEST if route == "forward" else T.FORWARD_PRIVACY_UPDATE_REQUEST
        other_response = "call_privacy_response" if route == "forward" else "forward_privacy_response"
        assert owner.request(other_rule, {"revision": 0, "audience": "contacts", "always": [], "never": []})["type"] == other_response
        assert other.request(T.FORWARD_PRIVACY_UPDATE_REQUEST, {
            "revision": 0, "audience": "contacts", "always": [], "never": [],
        })["type"] == "forward_privacy_response"
        initial = owner.request(get, {})["payload"]
        baseline_audience = "everybody" if mode == "restrict" else definition["restricted"]
        prepare = _request(definition, initial["revision"], baseline_audience)
        if outer_avatar:
            prepare["public_photo_content_b64"] = AVATAR_FIXTURE
        assert owner.request(update, prepare)["type"] == definition["response"]
        before = owner.request(get, {})["payload"]
        assert before["audience"] == baseline_audience
        assert companion.request(get, {})["payload"] == before
        other_before = other.request(get, {})["payload"]
        before_settings = deepcopy(app.state.account_settings)
        before_features = deepcopy(app.state.account_features)
        before_blobs = deepcopy(app.state.avatar_blobs)
        old_public = before.get("public_avatar_attachment_id", "")
        prior_events = sum(event["type"] == definition["changed"] for event in companion.pending)
        wanted = definition["restricted"] if mode == "restrict" else "everybody"
        request = _request(definition, before["revision"], wanted)
        if outer_avatar:
            request["public_photo_content_b64"] = AVATAR_FIXTURE
        original_update, original_save = service.update, app.state.save_runtime_state
        context = threading.local()
        entered, release = threading.Event(), threading.Event()
        snapshot_started, snapshot_done = threading.Event(), threading.Event()
        results, errors = [], []

        def marked_update(*args, **kwargs):
            context.selected = True
            try:
                if outer_avatar:
                    # The wrapper has staged blobs but the parent guard is not entered yet.
                    assert old_public not in app.state.avatar_blobs
                    assert len(set(app.state.avatar_blobs) - set(before_blobs)) == 1
                    entered.set()
                    if not release.wait(10):
                        raise RuntimeError("Owned outer-avatar staging barrier expired")
                return original_update(*args, **kwargs)
            finally:
                context.selected = False

        def fail_save():
            if getattr(context, "selected", False):
                assert app.state.account_settings["u_alice"][definition["key"]]["revision"] == before["revision"] + 1
                if not outer_avatar:
                    entered.set()
                    if not release.wait(10):
                        raise RuntimeError("Owned privacy pre-write barrier expired")
                raise OSError("Owned privacy pre-write failure")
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

        worker = threading.Thread(target=submit, name="owned-privacy-update")
        snapshot_worker = threading.Thread(target=save_independent_snapshot, name="owned-privacy-snapshot")
        with (
            patch.object(service, "update", side_effect=marked_update),
            patch.object(app.state, "save_runtime_state", side_effect=fail_save),
        ):
            worker.start()
            try:
                assert entered.wait(10), "Privacy mutation did not reach owned failure point"
                if concurrent:
                    snapshot_worker.start()
                    assert snapshot_started.wait(10)
                    assert not snapshot_done.wait(0.2), (
                        "Independent snapshot crossed staged outer-avatar data" if outer_avatar else
                        "Independent snapshot crossed a staged failed privacy rule"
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
        assert app.state.account_features == before_features and app.state.avatar_blobs == before_blobs
        assert owner.request(get, {})["payload"] == before
        assert companion.request(get, {})["payload"] == before
        assert other.request(get, {})["payload"] == other_before
        assert sum(event["type"] == definition["changed"] for event in companion.pending) == prior_events
        reopened = ServerApplication(clock=lambda: now, **storage)
        assert reopened.state.account_settings == before_settings
        assert reopened.state.account_features == before_features and reopened.state.avatar_blobs == before_blobs
        accepted = owner.request(update, request)
        assert accepted["type"] == definition["response"]
        saved = accepted["payload"]
        expected = {**before, "audience": wanted, "revision": before["revision"] + 1}
        expected_blobs = deepcopy(before_blobs)
        if outer_avatar:
            new_public = saved["public_avatar_attachment_id"]
            assert new_public and new_public != old_public and new_public not in before_blobs
            expected["public_avatar_attachment_id"] = new_public
            expected_blobs.pop(old_public)
            expected_blobs[new_public] = AvatarBlobRecord(new_public, "u_alice", None, AVATAR_FIXTURE)
        assert saved == expected
        assert companion.request(get, {})["payload"] == saved
        assert sum(event["type"] == definition["changed"] for event in companion.pending) == prior_events + 1
        stale = owner.request(update, request)
        assert stale["type"] == "error" and stale["payload"]["code"] == definition["conflict"]
        # Supplying photo content is a replacement, so a true no-op omits it.
        no_op = _request(definition, saved["revision"], wanted)
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("No-op must not save")):
            assert owner.request(update, no_op)["payload"] == saved
        assert companion.request(get, {})["payload"] == saved
        assert sum(event["type"] == definition["changed"] for event in companion.pending) == prior_events + 1
        expected_settings = deepcopy(before_settings)
        stored = dict(expected)
        stored.pop("premium", None)
        expected_settings["u_alice"][definition["key"]] = stored
        assert app.state.account_settings == expected_settings
        assert app.state.avatar_blobs == expected_blobs and app.state.account_features == before_features
        restored = ServerApplication(clock=lambda: now, **storage)
        assert restored.state.account_settings == expected_settings
        assert restored.state.avatar_blobs == expected_blobs and restored.state.account_features == before_features
        assert other.request(get, {})["payload"] == other_before
    return {"passed": True, "route": route, "mode": mode, "concurrent": concurrent, "storage": storage_name,
        "snapshot_blocked_through_rollback": concurrent, "outer_avatar_boundary": outer_avatar,
        "failure_error": "unknown", "settings_rolled_back": True, "avatar_dependencies_preserved": True,
        "features_unchanged": True, "other_rule_and_account_retained": True, "failed_change_not_durable": True,
        "retry_durable": True, "stale_revision_rejected": True, "no_op_does_not_save_or_publish": True,
        "success_only_changed_event": True,
        "boundary": "Actual authenticated owned TCP/storage, original-style eligibility/fixed-clock and explicit pre-write/outer-staging fault/barrier plus independent original real save. Same-process reopen; old privacy-effect programs, physicalPG/distinct process/Core/native evidence separate. No purchase/real entitlement change or new privacy policy."}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    rows = []
    routes = ("message", "voice", "presence", "calls", "forward", "photo", "bio", "photo_public")
    with tempfile.TemporaryDirectory(prefix="owned-privacy-transactions-") as directory:
        for route in routes:
            for storage_name in ("json", "sqlite"):
                key = "state_file" if storage_name == "json" else "db_file"
                for mode in ("restrict", "relax"):
                    for concurrent in (False, True):
                        label = f"{route}-{storage_name}-{mode}-{int(concurrent)}"
                        rows.append(verify_failure_transaction(
                            {key: str(Path(directory) / label)}, route, mode, concurrent, storage_name))
                        print("[ok] privacy transaction", label, flush=True)
    assert len(rows) == 64
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(json.dumps({"passed": True, "cases": rows,
            "boundary": "Eight existing privacy routes, restrict/relax serial/concurrent JSON/SQLite64 cases. Owned eligibility/fixed-clock/pre-write and outer-avatar-stage controls; no original program/effect/PG/process/Core/GUI/fullstage pass inferred here."}, indent=2), encoding="utf-8")
    print("[ok] 64 owned real privacy rule and outer-avatar snapshot transactions", flush=True)
