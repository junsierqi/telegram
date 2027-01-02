"""Check existing account preference and group invitation durable boundaries."""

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

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T


def verify_failure_transaction(
    storage: dict[str, str], route: str, mode: str, concurrent: bool, storage_name: str,
) -> dict:
    """Preserve the complete account snapshot through a failed existing update."""
    assert route in ("group_invite", "account_preferences")
    assert mode in ("restrict", "relax")
    now = datetime(2026, 1, 15, tzinfo=timezone.utc).timestamp()
    app = ServerApplication(clock=lambda: now, **storage)
    group = route == "group_invite"
    message = T.GROUP_INVITE_PRIVACY_UPDATE_REQUEST if group else T.ACCOUNT_SETTINGS_UPDATE_REQUEST
    baseline_enabled = mode == "restrict"
    baseline = {"audience": "everybody" if baseline_enabled else "nobody"} if group else {
        "notifications_enabled": baseline_enabled,
        "message_preview_enabled": baseline_enabled,
    }
    request = {
        "audience": "nobody" if baseline_enabled else "everybody",
        "always_allow_user_ids": ["u_bob"] if baseline_enabled else [],
        "never_allow_user_ids": [] if baseline_enabled else ["u_bob"],
    } if group else {
        "notifications_enabled": not baseline_enabled,
        "message_preview_enabled": not baseline_enabled,
    }
    with (
        local_server(app) as endpoint,
        Peer(endpoint) as owner,
        Peer(endpoint) as companion,
        Peer(endpoint) as other,
    ):
        owner.login("alice")
        companion.login("alice")
        other.login("bob")
        assert owner.request(T.PROFILE_BIO_PRIVACY_UPDATE_REQUEST, {
            "revision": 0, "audience": "everybody", "always": [], "never": [],
        })["type"] == "profile_bio_privacy_response"
        assert other.request(T.GROUP_INVITE_PRIVACY_UPDATE_REQUEST, {
            "audience": "contacts", "always_allow_user_ids": ["u_alice"],
        })["type"] == "account_settings_response"
        assert owner.request(message, baseline)["type"] == "account_settings_response"
        before = owner.request(T.ACCOUNT_SETTINGS_GET_REQUEST, {})["payload"]
        rules = owner.request(T.NOTIFICATION_RULES_GET_REQUEST, {})["payload"]
        other_before = other.request(T.ACCOUNT_SETTINGS_GET_REQUEST, {})["payload"]
        companion.request(T.ACCOUNT_SETTINGS_GET_REQUEST, {})
        companion.pending.clear()
        settings = deepcopy(app.state.account_settings)
        features = deepcopy(app.state.account_features)
        blobs = deepcopy(app.state.avatar_blobs)
        original_save = app.state.save_runtime_state
        entered, release, started, done = (threading.Event() for _ in range(4))
        results, errors = [], []

        def fail_save():
            staged = app.state.account_settings["u_alice"]
            if group:
                assert staged["who_can_add_to_groups"] == request["audience"]
            else:
                assert staged["notifications_enabled"] == request["notifications_enabled"]
                assert staged["notification_rules"]["revision"] == rules["revision"] + 1
            entered.set()
            if not release.wait(10):
                raise RuntimeError("Owned legacy account failure barrier expired")
            raise OSError("Owned legacy account pre-write failure")

        def update():
            try:
                results.append(owner.request(message, request))
            except Exception as exc:  # noqa: BLE001 - Propagate worker failures to the caller.
                errors.append(exc)

        def snapshot():
            started.set()
            try:
                original_save()
            except Exception as exc:  # noqa: BLE001 - Propagate worker failures to the caller.
                errors.append(exc)
            finally:
                done.set()

        worker = threading.Thread(target=update, name="owned-account-update")
        writer = threading.Thread(target=snapshot, name="owned-account-snapshot")
        with patch.object(app.state, "save_runtime_state", side_effect=fail_save):
            worker.start()
            try:
                assert entered.wait(10)
                if concurrent:
                    writer.start()
                    assert started.wait(10)
                    assert not done.wait(0.2), "Independent snapshot crossed a failed legacy account update"
            finally:
                release.set()
                worker.join(10)
                if writer.ident is not None:
                    writer.join(10)
        assert not worker.is_alive() and not writer.is_alive() and not errors, errors
        assert len(results) == 1 and results[0]["type"] == "error"
        assert results[0]["payload"]["code"] == "unknown"
        assert app.state.account_settings == settings
        assert app.state.account_features == features and app.state.avatar_blobs == blobs
        assert owner.request(T.ACCOUNT_SETTINGS_GET_REQUEST, {})["payload"] == before
        assert companion.request(T.NOTIFICATION_RULES_GET_REQUEST, {})["payload"] == rules
        assert not any(frame["type"] == "notification_rules_changed" for frame in companion.pending)
        restored = ServerApplication(clock=lambda: now, **storage)
        assert restored.state.account_settings == settings
        assert restored.state.account_features == features and restored.state.avatar_blobs == blobs
        accepted = owner.request(message, request)
        assert accepted["type"] == "account_settings_response"
        saved = accepted["payload"]
        if group:
            assert saved["who_can_add_to_groups"] == request["audience"]
            assert saved["group_invite_always_allow_user_ids"] == request["always_allow_user_ids"]
            assert saved["group_invite_never_allow_user_ids"] == request["never_allow_user_ids"]
        else:
            assert saved["notifications_enabled"] == request["notifications_enabled"]
            assert saved["message_preview_enabled"] == request["message_preview_enabled"]
        committed_rules = companion.request(T.NOTIFICATION_RULES_GET_REQUEST, {})["payload"]
        assert committed_rules["revision"] == rules["revision"] + (0 if group else 1)
        assert sum(frame["type"] == "notification_rules_changed" for frame in companion.pending) == (0 if group else 1)
        committed = deepcopy(app.state.account_settings)
        assert committed["u_bob"] == settings["u_bob"]
        assert committed["u_alice"]["profile_bio_privacy"] == settings["u_alice"]["profile_bio_privacy"]
        assert other.request(T.ACCOUNT_SETTINGS_GET_REQUEST, {})["payload"] == other_before
        # These legacy requests still save identical values; no new no-op contract is introduced.
        with patch.object(app.state, "save_runtime_state", wraps=original_save) as saved_again:
            assert owner.request(message, request)["payload"] == saved
        assert saved_again.call_count == 1
        assert companion.request(T.NOTIFICATION_RULES_GET_REQUEST, {})["payload"] == committed_rules
        assert sum(frame["type"] == "notification_rules_changed" for frame in companion.pending) == (0 if group else 1)
        assert app.state.account_settings == committed
        restored = ServerApplication(clock=lambda: now, **storage)
        assert restored.state.account_settings == committed
        assert restored.state.account_features == features and restored.state.avatar_blobs == blobs
    return {
        "passed": True, "route": route, "mode": mode, "concurrent": concurrent,
        "storage": storage_name, "snapshot_blocked_through_rollback": concurrent,
        "whole_settings_features_blobs_preserved": True, "failed_change_not_durable": True,
        "other_rule_and_account_retained": True, "retry_durable": True,
        "legacy_repeat_save_retained": True, "notification_revision_and_success_only_hint": True,
        "boundary": "Actual owned authenticated TCP/storage and fixed-clock/pre-write barrier. Same-process reopen only; original effect programs/physicalPG/distinct processes/Core/native separate. Existing legacy repeat-save behavior retained, no new revision or policy contract.",
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    rows = []
    with tempfile.TemporaryDirectory(prefix="owned-account-transactions-") as directory:
        for route in ("group_invite", "account_preferences"):
            for storage_name in ("json", "sqlite"):
                key = "state_file" if storage_name == "json" else "db_file"
                for mode in ("restrict", "relax"):
                    for concurrent in (False, True):
                        label = f"{route}-{storage_name}-{mode}-{int(concurrent)}"
                        rows.append(verify_failure_transaction(
                            {key: str(Path(directory) / label)}, route, mode, concurrent, storage_name,
                        ))
                        print("[ok] legacy account transaction", label, flush=True)
    assert len(rows) == 16
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(
            json.dumps({"passed": True, "cases": rows}, indent=2), encoding="utf-8",
        )
