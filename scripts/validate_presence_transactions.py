"""Check heartbeat rollback, durable retry and concurrent snapshot publication.

TCP and JSON/SQLite reload use the actual service. Persistence failures and
cache transport are controlled fixtures; this does not measure commit latency.
"""
from __future__ import annotations

import sys
import tempfile
import threading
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


if __name__ == "__main__":
    raise SystemExit(main())
