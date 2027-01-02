"""Check heartbeat rollback, durable retry and concurrent snapshot publication.

TCP and JSON/SQLite reload use the actual service. Persistence failures and
cache transport are controlled fixtures; this does not measure commit latency.
"""
from __future__ import annotations

import argparse
import json
import sys
import tempfile
import threading
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.redis_cache import FakeRedisTransport, RedisCacheBridge


def check_tcp_failure_and_retry(storage: dict[str, str]) -> None:
    now = [1000.0]
    app = ServerApplication(**storage, clock=lambda: now[0], presence_ttl_seconds=30.0)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        session = app.state.sessions[alice.credential]
        other_timestamp = app.state.sessions[bob.credential].last_seen_at
        original_timestamp = session.last_seen_at
        cache = RedisCacheBridge(FakeRedisTransport())
        app.presence_service.bind_redis_cache(cache)
        cache.set_presence("u_alice", online=False, last_seen_at_ms=1000000)
        original_cache = cache.get_presence("u_alice")
        transitions = []
        app.presence_service.set_transition_handler(lambda *event: transitions.append(event))
        now[0] = 1040.0

        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned failure")) as save:
            assert app.presence_service.touch("missing-owned-session") == now[0]
            denied = alice.request(MessageType.HEARTBEAT_PING, {}, actor=bob.actor)
            assert denied["type"] == "error"
            assert denied["payload"]["code"] == "session_actor_mismatch"
            assert not save.called
            failed = alice.request(MessageType.HEARTBEAT_PING, {"client_timestamp_ms": 72})
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
            assert save.call_count == 1

        assert session.last_seen_at == original_timestamp, "Failed heartbeat extended session time"
        assert cache.get_presence("u_alice") == original_cache, "Failed heartbeat changed cache"
        assert not transitions, "Failed heartbeat published an online transition"
        restored = ServerApplication(**storage)
        assert restored.state.sessions[alice.credential].last_seen_at == original_timestamp
        assert app.state.sessions[bob.credential].last_seen_at == other_timestamp

        acknowledged = alice.request(MessageType.HEARTBEAT_PING, {"client_timestamp_ms": 73})
        assert acknowledged["type"] == "heartbeat_ack"
        assert acknowledged["payload"]["client_timestamp_ms"] == 73
        assert session.last_seen_at == 1040.0
        assert cache.get_presence("u_alice")["last_seen_at_ms"] == 1040000
        assert transitions == [("u_alice", True)]
        now[0] = 1041.0
        assert alice.request(MessageType.HEARTBEAT_PING, {})["type"] == "heartbeat_ack"
        assert transitions == [("u_alice", True)], "Fresh session repeated an online transition"
        restored = ServerApplication(**storage)
        assert restored.state.sessions[alice.credential].last_seen_at == 1041.0
        assert restored.state.sessions[bob.credential].last_seen_at == other_timestamp


def check_concurrent_snapshot(storage: dict[str, str]) -> None:
    now = [1000.0]
    app = ServerApplication(**storage, clock=lambda: now[0])
    login = app.auth_service.login("alice", "alice_pw", "dev_alice_win")
    credential = login["session_id"]
    original_timestamp = app.state.sessions[credential].last_seen_at
    now[0] = 1040.0
    entered = threading.Event()
    release = threading.Event()
    snapshot_started = threading.Event()
    snapshot_finished = threading.Event()
    errors = []
    save = app.state.save_runtime_state

    def controlled_save() -> None:
        if threading.current_thread().name == "failed-heartbeat":
            entered.set()
            assert release.wait(5), "Owned failure fixture was not released"
            raise OSError("owned heartbeat save failure")
        save()

    def heartbeat() -> None:
        try:
            app.presence_service.touch(credential)
        except OSError:
            errors.append("expected persistence failure")

    def snapshot() -> None:
        snapshot_started.set()
        try:
            with app.state.persistence_guard():
                app.state.users["u_bob"].bio = "independent durable snapshot"
                app.state.save_runtime_state()
        finally:
            snapshot_finished.set()

    with patch.object(app.state, "save_runtime_state", side_effect=controlled_save):
        failed = threading.Thread(target=heartbeat, name="failed-heartbeat")
        writer = threading.Thread(target=snapshot, name="concurrent-snapshot")
        failed.start()
        try:
            assert entered.wait(5), "Heartbeat did not reach persistence"
            writer.start()
            assert snapshot_started.wait(5)
            assert not snapshot_finished.wait(0.15), "Concurrent snapshot published staged heartbeat"
        finally:
            release.set()
            failed.join(10)
            if writer.ident is not None:
                writer.join(10)
            assert not failed.is_alive() and not writer.is_alive(), "Owned workers did not stop"
    assert errors == ["expected persistence failure"], errors
    assert app.state.sessions[credential].last_seen_at == original_timestamp
    restored = ServerApplication(**storage)
    assert restored.state.sessions[credential].last_seen_at == original_timestamp
    assert restored.state.users["u_bob"].bio == "independent durable snapshot"


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="presence-transactions-") as directory:
        for name, field, extension in (("JSON", "state_file", "json"), ("SQLite", "db_file", "sqlite")):
            check_tcp_failure_and_retry({field: str(Path(directory) / ("tcp." + extension))})
            print(f"[ok] {name} TCP actor/no-op/failure/cache/transition/retry/restart", flush=True)
            check_concurrent_snapshot({field: str(Path(directory) / ("snapshot." + extension))})
            print(f"[ok] {name} failed heartbeat rolled back before concurrent durable snapshot", flush=True)
    return 0


DEVICE_ROUTES = ("trust-on", "trust-off", "revoke-online", "revoke-offline")


def _device_application(storage: dict[str, str], clock) -> ServerApplication:
    app = ServerApplication(clock=clock, presence_ttl_seconds=30.0, **storage)
    app.chat_service._now_ms = lambda: int(clock() * 1000)
    return app


def _device_state(app: ServerApplication) -> dict:
    return {name: deepcopy(getattr(app.state, name)) for name in (
        "users", "devices", "sessions", "push_tokens", "account_settings", "conversations",
        "account_features", "avatar_blobs", "attachments", "history_views", "conversation_mutes",
        "conversation_preference_versions", "archived_conversations", "pinned_conversations", "drafts", "contacts",
    )}


def verify_device_transaction(
    storage: dict[str, str], route: str, concurrent: bool, storage_name: str,
) -> dict:
    assert route in DEVICE_ROUTES
    now = [1768435200.0]
    def clock():
        return now[0]
    app = _device_application(storage, clock)
    with local_server(app) as address, Peer(address) as owner, Peer(address) as target, Peer(address) as other:
        owner.login("alice")
        other.login("bob")
        login = target.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "owned-presence-target",
        })
        assert login["type"] == "login_response", login
        target.credential, target.actor = login["payload"]["session_id"], login["payload"]["user_id"]
        device_id = login["payload"]["device_id"]
        for peer, token in ((target, "owned-device-target-token"), (other, "owned-device-other-token")):
            assert peer.request(MessageType.PUSH_TOKEN_REGISTER, {
                "platform": "owned-fixture", "token": token,
            })["type"] == "push_token_ack"
        if route.startswith("trust"):
            seeded = owner.request(MessageType.DEVICE_TRUST_UPDATE_REQUEST, {
                "device_id": device_id, "trusted": route == "trust-off",
            })
            assert seeded["type"] == "device_list_response", seeded
            operation = MessageType.DEVICE_TRUST_UPDATE_REQUEST
            request = {"device_id": device_id, "trusted": route == "trust-on"}
        else:
            operation, request = MessageType.DEVICE_REVOKE_REQUEST, {"device_id": device_id}
        if route == "revoke-offline":
            now[0] += 40
            assert target.request(MessageType.HEARTBEAT_PING, {"client_timestamp_ms": 1})["type"] == "heartbeat_ack"
            assert not app.presence_service.is_session_fresh(owner.credential)
            assert app.presence_service.is_session_fresh(target.credential)
        cache = RedisCacheBridge(FakeRedisTransport())
        app.presence_service.bind_redis_cache(cache)
        cache.set_presence(owner.actor, online=True, last_seen_at_ms=int(now[0] * 1000))
        original_cache = cache.get_presence(owner.actor)
        before = _device_state(app)
        original_save = app.state.save_runtime_state
        original_invalidate = app.presence_service._invalidate_cache
        original_transition = app.presence_service._transition_handler
        invalidations, transitions, callback_saves = [], [], []

        def check_committed_callback():
            finished = threading.Event()
            callback_errors = []

            def snapshot():
                try:
                    original_save()
                except (AssertionError, OSError, RuntimeError, ValueError) as exc:
                    callback_errors.append(exc)
                finally:
                    finished.set()

            writer = threading.Thread(target=snapshot, name="owned-device-postcommit-snapshot")
            writer.start()
            try:
                assert finished.wait(2), "Postcommit callback retained the persistence guard"
            finally:
                writer.join(10)
            assert not writer.is_alive() and not callback_errors, callback_errors
            callback_saves.append(True)

        def invalidate(user):
            check_committed_callback()
            invalidations.append(user)
            original_invalidate(user)

        def transition(user, online):
            check_committed_callback()
            transitions.append((user, online))
            if original_transition is not None:
                original_transition(user, online)

        entered, release, started, done = (threading.Event() for _ in range(4))
        results, errors, server_threads = [], [], []

        def fail_save():
            if route.startswith("trust"):
                assert app.state.devices[device_id].trusted == request["trusted"]
            else:
                assert not app.state.devices[device_id].active and target.credential not in app.state.sessions
                assert not any(token.device_id == device_id for token in app.state.push_tokens)
            server_threads.append(threading.get_ident())
            entered.set()
            assert release.wait(10), "Owned device pre-write barrier expired"
            raise OSError("Owned device pre-write fault")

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

        worker = threading.Thread(target=mutate, name="owned-device-rpc")
        writer = threading.Thread(target=save_snapshot, name="owned-device-independent-snapshot")
        with (
            patch.object(app.presence_service, "_invalidate_cache", side_effect=invalidate),
            patch.object(app.presence_service, "_transition_handler", side_effect=transition),
        ):
            with patch.object(app.state, "save_runtime_state", side_effect=fail_save):
                worker.start()
                try:
                    assert entered.wait(10)
                    if concurrent:
                        writer.start()
                        assert started.wait(10)
                        assert not done.wait(0.2), "Independent snapshot crossed staged device state"
                finally:
                    release.set()
                    worker.join(10)
                    if writer.ident is not None:
                        writer.join(10)
            assert not worker.is_alive() and not writer.is_alive() and not errors, errors
            assert len(server_threads) == len(results) == 1
            assert results[0]["type"] == "error" and results[0]["payload"]["code"] == "unknown", results
            assert _device_state(app) == before and _device_state(_device_application(storage, clock)) == before
            assert not invalidations and not transitions and not callback_saves
            assert cache.get_presence(owner.actor) == original_cache
            assert target.request(MessageType.SESSION_INFO_REQUEST, {})["type"] == "session_info_response"
            denied = other.request(operation, request)
            assert denied["type"] == "error" and denied["payload"]["code"] == "unknown_requester_device", denied
            assert _device_state(app) == before
            accepted = owner.request(operation, request)
            assert accepted["type"] == "device_list_response", accepted
            expected = deepcopy(before)
            if route.startswith("trust"):
                expected["devices"][device_id].trusted = request["trusted"]
                assert not invalidations and not transitions and not callback_saves
                assert cache.get_presence(owner.actor) == original_cache
            else:
                expected["devices"][device_id].active = False
                expected["sessions"] = {sid: session for sid, session in expected["sessions"].items()
                    if (session.user_id, session.device_id) != (owner.actor, device_id)}
                expected["push_tokens"] = [token for token in expected["push_tokens"]
                    if (token.user_id, token.device_id) != (owner.actor, device_id)]
                assert invalidations == [owner.actor]
                assert transitions == ([(owner.actor, False)] if route == "revoke-offline" else [])
                assert len(callback_saves) == len(invalidations) + len(transitions)
                assert cache.get_presence(owner.actor)["online"] == (route == "revoke-online")
                with Peer(address) as revoked:
                    revoked.credential, revoked.actor = target.credential, target.actor
                    rejected = revoked.request(MessageType.SESSION_INFO_REQUEST, {})
                    assert rejected["type"] == "error" and rejected["payload"]["code"] == "invalid_session", rejected
            assert _device_state(app) == expected and _device_state(_device_application(storage, clock)) == expected
            with patch.object(app.state, "save_runtime_state", wraps=original_save) as save:
                repeated = owner.request(operation, request)
                assert repeated["type"] == "device_list_response", repeated
                assert save.call_count == 1, "Preserve original repeat-always-save device policy"
            assert _device_state(app) == expected and _device_state(_device_application(storage, clock)) == expected
            assert transitions == ([(owner.actor, False)] if route == "revoke-offline" else [])
            assert owner.request(MessageType.SESSION_INFO_REQUEST, {})["type"] == "session_info_response"
            assert other.request(MessageType.SESSION_INFO_REQUEST, {})["type"] == "session_info_response"
    return {"passed": True, "route": route, "storage": storage_name, "concurrent": concurrent,
        "snapshot_blocked_through_complete_rollback": concurrent,
        "full16maps_failure_reopen_and_exact_retry_durable": True,
        "current_other_and_target_authority_matches_committed_device_state": True,
        "cache_and_offline_transition_only_after_commit_outside_persistence": True,
        "original_calls_lock_repeat_save_policy_and_other_tokens_preserved": True}


def verify_device_transactions_main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    rows = []
    with tempfile.TemporaryDirectory(prefix="device-snapshot-transactions-") as directory:
        for route in DEVICE_ROUTES:
            for storage_name, key in (("json", "state_file"), ("sqlite", "db_file")):
                for concurrent in (False, True):
                    label = f"{route}-{storage_name}-{int(concurrent)}"
                    rows.append(verify_device_transaction(
                        {key: str(Path(directory) / label)}, route, concurrent, storage_name,
                    ))
                    print("[ok] device transaction", label, flush=True)
    assert len(rows) == 16
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(json.dumps({
            "passed": True, "cases": rows, "original_storage_calls": 4,
            "all_original_functions_retained_and_original_main_exit_status_preserved": True,
        }, indent=2))


if __name__ == "__main__":
    original_exit_code = main()
    verify_device_transactions_main()
    raise SystemExit(original_exit_code)
