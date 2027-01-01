"""Check account birthdays, optional years and recipient privacy over live TCP."""
import argparse
import json
import sys
import threading
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    app = ServerApplication(**storage)
    get = MessageType.BIRTHDAY_GET_REQUEST
    update = MessageType.BIRTHDAY_UPDATE_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    address = {"conversation_id": "conv_alice_bob"}
    date = {"day": 29, "month": 2, "year": 0}
    request = {"revision": 0, "date": date}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as companion:
        alice.login("alice")
        bob.login("bob")
        companion.login("alice")
        assert alice.request(get, {})["payload"] == {"date": None, "audience": "contacts", "always": [], "never": [], "revision": 0}
        error(alice, update, {**request, "date": {**date, "year": 2001}}, "invalid_input_payload")
        error(alice, update, {**request, "date": {**date, "year": 2100}}, "invalid_input_payload")
        error(alice, update, {**request, "privacy": {"audience": "nobody", "always": ["u_bob"], "never": ["u_bob"]}},
              "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            error(alice, update, request, "unknown")
        assert not alice.request(get, {})["payload"]["date"]
        saved = alice.request(update, request)["payload"]
        assert saved["date"] == date and saved["revision"] == 1
        assert companion.request(get, {})["payload"] == saved
        assert any(event["type"] == "birthday_changed" and event["payload"] == saved for event in companion.pending)
        assert not bob.request(details, address)["payload"]["birthday"]
        app.contacts_service.add(owner_user_id="u_alice", target_user_id="u_bob")
        assert bob.request(details, address)["payload"]["birthday"] == date
        error(companion, update, request, "birthday_conflict")
        hidden = alice.request(update, {"revision": 1, "privacy": {"audience": "nobody"}})["payload"]
        assert hidden["date"] == date and not bob.request(details, address)["payload"]["birthday"]
        selected = alice.request(update, {"revision": 2, "privacy": {"audience": "nobody", "always": ["u_bob"]}})["payload"]
        assert bob.request(details, address)["payload"]["birthday"] == date
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"] == selected
        disallowed = {"audience": "everybody", "never": ["u_bob"]}
        assert alice.request(update, {"revision": 3, "privacy": disallowed})["payload"]["date"] == date
        assert not bob.request(details, address)["payload"]["birthday"]
        assert alice.request(update, {"revision": 4, "date": {}})["payload"]["date"] is None
        app.account_lifecycle_service.delete("u_bob", password="bob_pw")
        assert alice.request(get, {})["payload"] == {
            "date": None, "audience": "everybody", "always": [], "never": [], "revision": 6,
        }


def verify_failure_transaction(
    storage: dict[str, str], mode: str, concurrent: bool, storage_name: str,
) -> dict:
    """Exercise real RPC/storage with an explicit owned pre-write fault/barrier."""
    assert mode in ("date", "privacy")
    app = ServerApplication(**storage)
    get = MessageType.BIRTHDAY_GET_REQUEST
    update = MessageType.BIRTHDAY_UPDATE_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    own_date = {"day": 29, "month": 2, "year": 0}
    other_date = {"day": 3, "month": 4, "year": 0}
    with (
        local_server(app) as endpoint,
        Peer(endpoint) as owner,
        Peer(endpoint) as other,
        Peer(endpoint) as companion,
    ):
        owner.login("alice")
        other.login("bob")
        companion.login("alice")
        saved_other = other.request(update, {"revision": 0, "date": other_date})
        assert saved_other["type"] == "birthday_response"
        if mode == "privacy":
            initial = owner.request(update, {
                "revision": 0, "date": own_date, "privacy": {"audience": "nobody"},
            })
            assert initial["type"] == "birthday_response"
        before = owner.request(get, {})["payload"]
        assert companion.request(get, {})["payload"] == before
        before_settings = deepcopy(app.state.account_settings)
        published_before = other.request(details, {"conversation_id": "conv_alice_bob"})
        assert published_before["type"] == "peer_profile_details_response"
        assert published_before["payload"]["birthday"] is None
        prior_events = sum(event["type"] == "birthday_changed" for event in companion.pending)
        request = {"revision": before["revision"]}
        if mode == "date":
            request["date"] = own_date
        else:
            request["privacy"] = {"audience": "everybody", "always": [], "never": []}
        original_save = app.state.save_runtime_state
        original_update = app.birthday.update
        context = threading.local()
        entered, release = threading.Event(), threading.Event()
        snapshot_started, snapshot_done = threading.Event(), threading.Event()
        results, errors = [], []

        def marked_update(*args, **kwargs):
            context.birthday = True
            try:
                return original_update(*args, **kwargs)
            finally:
                context.birthday = False

        def fail_save():
            if getattr(context, "birthday", False):
                assert app.state.account_settings["u_alice"]["birthday"] != before
                entered.set()
                if not release.wait(10):
                    raise RuntimeError("Owned birthday pre-write barrier expired")
                raise OSError("Owned birthday pre-write failure")
            return original_save()

        def submit():
            try:
                results.append(owner.request(update, request))
            except Exception as exc:  # noqa: BLE001 - Propagate worker failure to the checking thread.
                errors.append(exc)

        def save_independent_snapshot():
            snapshot_started.set()
            try:
                original_save()
            except Exception as exc:  # noqa: BLE001 - Propagate worker failure to the checking thread.
                errors.append(exc)
            finally:
                snapshot_done.set()

        worker = threading.Thread(target=submit, name="owned-birthday-update")
        snapshot = threading.Thread(
            target=save_independent_snapshot, name="owned-birthday-snapshot",
        )
        with (
            patch.object(app.birthday, "update", side_effect=marked_update),
            patch.object(app.state, "save_runtime_state", side_effect=fail_save),
        ):
            worker.start()
            try:
                assert entered.wait(10), "Birthday update did not reach owned failure point"
                if concurrent:
                    snapshot.start()
                    assert snapshot_started.wait(10)
                    assert not snapshot_done.wait(0.2), (
                        "Independent snapshot crossed a staged failed birthday mutation"
                    )
            finally:
                release.set()
                worker.join(10)
                if snapshot.ident is not None:
                    snapshot.join(10)
            assert not worker.is_alive() and not snapshot.is_alive()
        assert not errors, errors
        assert len(results) == 1
        assert results[0]["type"] == "error" and results[0]["payload"]["code"] == "unknown"
        assert app.state.account_settings == before_settings
        assert owner.request(get, {})["payload"] == before
        assert companion.request(get, {})["payload"] == before
        assert sum(event["type"] == "birthday_changed" for event in companion.pending) == prior_events
        assert other.request(get, {})["payload"] == saved_other["payload"]
        assert other.request(details, {"conversation_id": "conv_alice_bob"})["payload"]["birthday"] is None
        reopened = ServerApplication(**storage)
        assert reopened.state.account_settings == before_settings
        assert reopened.birthday.get("u_alice") == before
        assert reopened.birthday.get("u_bob") == saved_other["payload"]
        assert reopened.birthday.published("u_alice", "u_bob") is None
        accepted = owner.request(update, request)
        assert accepted["type"] == "birthday_response"
        saved = accepted["payload"]
        assert saved["revision"] == before["revision"] + 1 and saved["date"] == own_date
        assert saved["audience"] == ("everybody" if mode == "privacy" else before["audience"])
        assert saved["always"] == before["always"] and saved["never"] == before["never"]
        assert companion.request(get, {})["payload"] == saved
        assert sum(event["type"] == "birthday_changed" for event in companion.pending) == prior_events + 1
        expected_visible = own_date if mode == "privacy" else None
        assert other.request(details, {"conversation_id": "conv_alice_bob"})["payload"]["birthday"] == expected_visible
        error(owner, update, request, "birthday_conflict")
        assert owner.request(get, {})["payload"] == saved
        assert companion.request(get, {})["payload"] == saved
        assert sum(event["type"] == "birthday_changed" for event in companion.pending) == prior_events + 1
        restored = ServerApplication(**storage)
        assert restored.birthday.get("u_alice") == saved
        assert restored.birthday.get("u_bob") == saved_other["payload"]
        assert restored.birthday.published("u_alice", "u_bob") == expected_visible
    return {
        "passed": True, "storage": storage_name, "mode": mode, "concurrent": concurrent,
        "snapshot_blocked_through_rollback": concurrent,
        "failure_error": "unknown", "settings_rolled_back": True,
        "failed_change_not_durable": True, "retry_durable": True,
        "stale_revision_rejected": True, "other_owner_retained": True,
        "success_only_changed_event": True, "visibility_preserved": True,
        "boundary": "Actual authenticated local TCP and real storage/reopen; owned pre-write fault/barrier and independent original snapshot. Reopen in this process, distinct-process evidence separate.",
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    cases = []
    with TemporaryDirectory(prefix="birthdays-") as tmp:
        verify(db_file=str(Path(tmp) / "birthdays.sqlite"))
        verify(state_file=str(Path(tmp) / "birthdays.json"))
        for storage_name in ("json", "sqlite"):
            key = "state_file" if storage_name == "json" else "db_file"
            for mode in ("date", "privacy"):
                for concurrent in (False, True):
                    name = f"failure-{storage_name}-{mode}-{int(concurrent)}"
                    storage = {key: str(Path(tmp) / name)}
                    cases.append(verify_failure_transaction(storage, mode, concurrent, storage_name))
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(json.dumps({
            "passed": True, "original_storage_scenarios": 2, "cases": cases,
            "boundary": "Original verify unchanged; eight new actual TCP date/privacy serial/concurrent JSON/SQLite rollback/retry/reopen cases. Explicit owned pre-write fault/barrier and independent original real snapshot; no external provider, separate process, PostgreSQL or GUI claim.",
        }, indent=2), encoding="utf-8")
    print("[ok] birthdays, optional year, privacy exceptions, atomic writes and restart")
