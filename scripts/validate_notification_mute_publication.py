"""Verify pending mute writes never leak into notification delivery policy."""

from __future__ import annotations

import sys
import tempfile
import threading
import time
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_conversation_flag_transactions import ObservedLock
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError

CONVERSATION_ID = "conv_alice_bob"


def check_lock_order() -> None:
    app = ServerApplication()
    preferences = ObservedLock(app.state.conversation_preferences_lock, "mute-preference-contender")
    errors: list[Exception] = []

    def change_mute() -> None:
        try:
            app.block_mute_service.set_mute("u_bob", CONVERSATION_ID, -1)
        except (AssertionError, RuntimeError, ValueError, OSError, ServiceError) as error:
            errors.append(error)

    # call_history_mutation owns this domain before attempting account settings.
    # A writer waiting here must leave account settings available to its owner.
    with patch.object(app.state, "conversation_preferences_lock", preferences):
        worker = threading.Thread(target=change_mute, name="mute-preference-contender", daemon=True)
        account_available = False
        try:
            with preferences:
                worker.start()
                assert preferences.attempted.wait(5) and preferences.blocked.is_set()
                account_available = app.state.account_settings_lock.acquire(blocking=False)
                if account_available:
                    app.state.account_settings_lock.release()
        finally:
            if worker.ident is not None:
                worker.join(5)
        assert not worker.is_alive() and not errors, errors
    assert account_available, "Mute writer inverted the established preference/account lock order"


def check_publication(storage: dict[str, str], fail_save: bool, through_rpc: bool) -> None:
    app = ServerApplication(**storage)
    conversation = app.state.conversations[CONVERSATION_ID]
    app.block_mute_service.set_mute("u_bob", CONVERSATION_ID, -1)
    domain = ObservedLock(app.state.account_settings_lock, "mute-policy-reader")
    staged = threading.Event()
    release = threading.Event()
    responses: list[dict] = []
    policies: list[tuple[bool, bool, bool, str]] = []
    errors: list[Exception] = []
    save = app.state.save_runtime_state

    def controlled_save() -> None:
        staged.set()
        if not release.wait(5):
            raise RuntimeError("Owned mute save barrier was not released")
        if fail_save:
            raise OSError("Owned refused mute save")
        save()

    with local_server(app) as endpoint, Peer(endpoint) as bob:
        bob.login("bob")

        def writer() -> None:
            try:
                if through_rpc:
                    responses.append(bob.request(MessageType.CONVERSATION_MUTE_UPDATE_REQUEST, {
                        "conversation_id": CONVERSATION_ID, "muted_until_ms": 0,
                    }))
                else:
                    app.block_mute_service.set_mute("u_bob", CONVERSATION_ID, 0)
            except (AssertionError, RuntimeError, ValueError, OSError, ServiceError) as error:
                errors.append(error)

        def reader() -> None:
            try:
                policies.append(app.notification_rules.delivery_policy(
                    "u_bob", conversation, int(time.time() * 1000)))
            except (AssertionError, RuntimeError, ValueError, OSError, ServiceError) as error:
                errors.append(error)

        with (
            patch.object(app.state, "account_settings_lock", domain),
            patch.object(app.state, "save_runtime_state", controlled_save),
        ):
            writing = threading.Thread(target=writer, name="mute-policy-writer", daemon=True)
            reading = threading.Thread(target=reader, name="mute-policy-reader", daemon=True)
            writing.start()
            try:
                assert staged.wait(5), "Actual mutation did not reach durable save"
                reading.start()
                assert domain.attempted.wait(5), "Policy reader did not attempt its real lock"
                isolated = domain.blocked.is_set()
            finally:
                release.set()
                writing.join(5)
                if reading.ident is not None:
                    reading.join(5)
            assert not writing.is_alive() and not reading.is_alive(), "Mute policy workers did not finish"
        assert isolated, "Delivery policy entered uncommitted mute state"
        if through_rpc:
            assert not errors and len(responses) == 1, errors
            response = responses[0]
            if fail_save:
                assert response["type"] == "error" and response["payload"]["code"] == "unknown", response
            else:
                assert response["type"] == "conversation_mute_update_response", response
                assert response["preferences_state"]["muted_until_ms"] == 0
        elif fail_save:
            assert len(errors) == 1 and isinstance(errors[0], ServiceError), errors
            assert errors[0].code == ErrorCode.UNKNOWN, errors
        else:
            assert not errors, errors
        assert len(policies) == 1 and policies[0][0] == (not fail_save), policies
        expected = -1 if fail_save else 0
        restored = ServerApplication(**storage)
        assert app.block_mute_service.get_mute("u_bob", CONVERSATION_ID) == expected
        assert restored.block_mute_service.get_mute("u_bob", CONVERSATION_ID) == expected
        assert restored.notification_rules.delivery_policy(
            "u_bob", restored.state.conversations[CONVERSATION_ID], int(time.time() * 1000),
        )[0] == (not fail_save)
        key = ("u_bob", CONVERSATION_ID)
        expected_version = app.state.conversation_preference_versions[key]
        assert expected_version == (1 if fail_save else 2)
        assert restored.state.conversation_preference_versions[key] == expected_version
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("No-op must not save")) as no_save:
            assert app.block_mute_service.set_mute("u_bob", CONVERSATION_ID, expected) == expected
            no_save.assert_not_called()
        assert app.state.conversation_preference_versions[key] == expected_version
        assert app.block_mute_service.get_mute("u_alice", CONVERSATION_ID) == 0


def main() -> int:
    check_lock_order()
    print("[ok] fixture-only actual mute writer preserves preference/account lock order", flush=True)
    with tempfile.TemporaryDirectory(prefix="notification-mute-publication-") as temporary:
        for name, option, suffix in (("JSON", "state_file", "json"), ("SQLite", "db_file", "sqlite3")):
            for fail_save in (False, True):
                for through_rpc in (False, True):
                    path = Path(temporary) / f"{name}-{fail_save}-{through_rpc}.{suffix}"
                    check_publication({option: str(path)}, fail_save, through_rpc)
                    print(f"[ok] {name} {'TCP' if through_rpc else 'service'} "
                          f"{'rollback' if fail_save else 'commit'} excludes pending mute policy reads and reloads", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
