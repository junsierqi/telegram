"""Live durable deletion receipts, account scope and actual service restart."""
from __future__ import annotations

from pathlib import Path
import sys
import tempfile
import threading
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server, process_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.call_history_receipts import FEATURE_KEY, RECEIPT_TTL_MS


def create(caller, callee):
    reply = caller.request(MessageType.CALL_INVITE_REQUEST, {
        "callee_user_id": callee.actor, "kind": "audio",
    })
    assert reply["type"] == "call_state", "Receipt fixture could not create a call"
    identifier = reply["payload"]["call_id"]
    assert caller.request(MessageType.CALL_END_REQUEST, {"call_id": identifier})["type"] == "call_state"
    return identifier


def remove(peer, identifiers, request_id, *, everyone=False):
    return peer.request(MessageType.CALL_HISTORY_DELETE_REQUEST, {
        "call_ids": identifiers, "request_id": request_id, "for_everyone": everyone,
    })


def verify_receipts(**storage) -> None:
    app = ServerApplication(**storage)
    first = "a" * 32
    shared = "c" * 32
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        identifiers = [create(alice, bob) for _ in range(3)]
        original = dict(app.state.call_history)
        for invalid in (True, [], "bad/request", "x" * 129):
            assert remove(alice, identifiers[:2], invalid)["type"] == "error"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned receipt failure")):
            assert remove(alice, identifiers[:2], first)["payload"]["code"] == "unknown"
        assert app.state.call_history == original, "Failed persistence changed history"
        assert FEATURE_KEY not in app.state.account_features.get(alice.actor, {}), "Failed persistence retained a receipt"
        reply = remove(alice, identifiers[:2], first)
        assert reply["type"] == "call_history_changed" and reply["payload"]["request_id"] == first
        saved = dict(app.state.call_history)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("replay must not write")):
            replay = remove(alice, list(reversed(identifiers[:2])), first)
            assert replay["type"] == "call_history_changed"
        assert app.state.call_history == saved, "A receipt replay changed history again"
        assert remove(alice, identifiers[:2], first, everyone=True)["payload"]["code"] == "invalid_input_payload"
        assert remove(alice, [identifiers[2]], first)["payload"]["code"] == "invalid_input_payload"
        assert remove(bob, identifiers[:2], first)["type"] == "call_history_changed", "An account reused another's receipt"
        assert remove(alice, [identifiers[2]], shared, everyone=True)["type"] == "call_history_changed"
        assert not app.state.call_history

    restored = ServerApplication(**storage)
    with local_server(restored) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        assert remove(alice, identifiers[:2], first)["type"] == "call_history_changed"
        assert remove(bob, identifiers[:2], first)["type"] == "call_history_changed"
        assert remove(alice, [identifiers[2]], shared, everyone=True)["type"] == "call_history_changed"
        assert not restored.state.call_history
    print("[ok] durable deletion receipts, rollback, canonical selection, account scope and restart")


def verify_process_restart(directory: Path) -> None:
    nonce = "process-restart-receipt"
    with process_server(directory) as (address, original_pid):
        with Peer(address) as alice, Peer(address) as bob:
            alice.login("alice")
            bob.login("bob")
            credential, actor = alice.credential, alice.actor
            identifiers = [create(alice, bob) for _ in range(2)]
            assert remove(alice, identifiers, nonce, everyone=True)["type"] == "call_history_changed"
    with process_server(directory) as (address, restarted_pid):
        assert original_pid != restarted_pid
        with Peer(address) as alice:
            alice.credential, alice.actor = credential, actor
            reply = remove(alice, identifiers, nonce, everyone=True)
            assert reply["type"] == "call_history_changed", "The actual service restart lost a receipt"
            assert reply["payload"]["removed_call_ids"] == identifiers
    print("[ok] actual Python process restart retained a fully shared-deletion receipt")


def verify_receipt_bounds() -> None:
    now = 100.0
    app = ServerApplication(clock=lambda: now)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        first = create(alice, bob)
        assert remove(alice, [first], "first-receipt")["type"] == "call_history_changed"
        second = create(alice, bob)
        with patch("server.server.services.call_history_receipts.MAX_RECEIPTS_PER_ACCOUNT", 1):
            limited = remove(alice, [second], "second-receipt")
            assert limited["payload"]["code"] == "rate_limited"
            assert app.call_session_service._history_visible(app.state.call_history[second], alice.actor)
            now += RECEIPT_TTL_MS / 1000 + 1
            alice.login("alice")
            bob.login("bob")
            assert remove(alice, [first], "first-receipt")["payload"]["code"] == "unknown_call"
            assert remove(alice, [second], "second-receipt")["type"] == "call_history_changed"
        entries = app.state.account_features[alice.actor][FEATURE_KEY]
        assert set(entries) == {"second-receipt"}, "Expired receipts were retained in a new commit"
    print("[ok] bounded replay window/capacity, expired-receipt refusal and pruning")


def verify_snapshot_isolation(database: Path | None = None, **storage) -> None:
    if database is not None:
        storage["db_file"] = str(database)
    app = ServerApplication(**storage)
    ready = threading.Event()
    release = threading.Event()
    observer_done = threading.Event()
    errors = []
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        identifiers = [create(alice, bob) for _ in range(2)]
        original_save = app.state.save_runtime_state

        def fail_after_mutation():
            ready.set()
            assert release.wait(3), "The staged mutation was not released"
            raise OSError("owned rollback barrier")

        def mutate():
            try:
                assert remove(alice, identifiers, "snapshot-isolation")["type"] == "error"
            except Exception as error:
                errors.append(type(error).__name__)

        def save_other_domain():
            try:
                original_save()
            except Exception as error:
                errors.append(type(error).__name__)
            finally:
                observer_done.set()

        with patch.object(app.state, "save_runtime_state", side_effect=fail_after_mutation):
            producer = threading.Thread(target=mutate, daemon=True)
            producer.start()
            assert ready.wait(3), "The call deletion did not reach its save barrier"
            observer = threading.Thread(target=save_other_domain, daemon=True)
            observer.start()
            leaked_before_rollback = observer_done.wait(.2)
            release.set()
            producer.join(5)
            observer.join(5)
        assert not producer.is_alive() and not observer.is_alive() and not errors
        assert not leaked_before_rollback, "A concurrent snapshot saved an uncommitted call deletion"
    restored = ServerApplication(**storage)
    assert set(restored.state.call_history) == set(identifiers), "Rollback left deleted durable records"
    assert FEATURE_KEY not in restored.state.account_features.get("u_alice", {})
    print("[ok] concurrent full snapshots waited for call deletion commit or rollback")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="call-history-receipts-") as directory:
        root = Path(directory)
        verify_receipts(db_file=str(root / "service.sqlite3"))
        verify_receipts(state_file=str(root / "service.json"))
        verify_process_restart(root)
        verify_receipt_bounds()
        verify_snapshot_isolation(root / "isolation.sqlite3")
