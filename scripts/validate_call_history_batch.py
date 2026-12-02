"""Owned TCP fixtures for atomic grouped call-history deletion."""
from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import CallHistoryChangedPayload, MessageType, make_response
from server.server.state import CallHistoryRecord


def verify_batch(**storage) -> None:
    now = 100.0
    app = ServerApplication(clock=lambda: now, **storage)
    app.auth_service.register(username="batch_stranger", password="batch_stranger_pw",
                              display_name="Stranger", device_id="batch-history-fixture")

    def history(peer):
        reply = peer.request(MessageType.CALL_HISTORY_LIST_REQUEST, {"limit": 100})
        assert reply["type"] == "call_history_response", "History read failed"
        return [row["call_id"] for row in reply["payload"]["entries"]]

    def create(caller, callee):
        nonlocal now
        now += 1
        reply = caller.request(MessageType.CALL_INVITE_REQUEST, {
            "callee_user_id": callee.actor, "kind": "audio",
        })
        assert reply["type"] == "call_state", "Owned call creation failed"
        identifier = reply["payload"]["call_id"]
        reply = caller.request(MessageType.CALL_END_REQUEST, {"call_id": identifier})
        assert reply["type"] == "call_state", "Owned call completion failed"
        return identifier

    def delete(peer, identifiers, **extra):
        return peer.request(MessageType.CALL_HISTORY_DELETE_REQUEST, {
            "call_ids": identifiers, **extra,
        })

    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob, \
            Peer(address) as stranger, Peer(address) as mirror:
        alice.login("alice")
        bob.login("bob")
        stranger.login("batch_stranger")
        mirror.login("alice")
        own = [create(alice, bob) for _ in range(3)]
        foreign = create(bob, stranger)
        original = dict(app.state.call_history)
        for invalid in ([], "not-a-list", [True], [own[0], own[0]], ["x"] * 10_001,
                        ["x" * 129], ["\u00e9" * 65]):
            reply = delete(alice, invalid)
            assert reply["type"] == "error", "An invalid batch was accepted"
            assert reply["payload"]["code"] == "invalid_registration_payload"
            assert app.state.call_history == original, "Invalid input changed call history"
        assert delete(alice, ["\u00e9" * 64])["payload"]["code"] == "unknown_call"
        for extra in ({"call_id": own[0]}, {"delete_all": True}, {"for_everyone": 1}):
            assert delete(alice, own[:2], **extra)["type"] == "error"
        assert delete(alice, [own[0], foreign])["payload"]["code"] == "unknown_call"
        assert delete(stranger, own[:2])["payload"]["code"] == "unknown_call"
        assert app.state.call_history == original, "Mixed authorization partially deleted a batch"
        for everyone in (False, True):
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned write failure")):
                assert delete(alice, own[:2], for_everyone=everyone)["payload"]["code"] == "unknown"
            assert app.state.call_history == original, "A failed batch did not roll back every record"
        reply = delete(alice, own[:2])
        assert reply["type"] == "call_history_changed"
        assert reply["payload"]["removed_call_ids"] == own[:2]
        assert history(alice) == [own[2]]
        assert set(history(bob)) == set(own + [foreign]), "Account-only deletion changed a peer's history"
        assert delete(alice, [own[2]], for_everyone=True)["payload"]["removed_call_ids"] == [own[2]]
        assert set(history(bob)) == {own[0], own[1], foreign}
        assert history(mirror) == []
        assert history(stranger) == [foreign]
        assert any(event["type"] == "call_history_changed"
                   and event["payload"]["removed_call_ids"] == own[:2] for event in mirror.pending)
        assert not any(event["type"] == "call_history_changed"
                       and set(event["payload"]["removed_call_ids"]) & set(own)
                       for event in stranger.pending), "Private deletion leaked to an unrelated account"

    restored = ServerApplication(**storage)
    with local_server(restored) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        assert history(alice) == []
        assert set(history(bob)) == {own[0], own[1], foreign}
    print("[ok] atomic grouped deletion, permission/selector checks, rollback, private pushes and restart")


def verify_typed_batch(binary: Path, **storage) -> None:
    app = ServerApplication(**storage)
    for index in range(3):
        identifier = f"typed_history_{index}"
        app.state.call_history[identifier] = CallHistoryRecord(
            identifier, "u_alice", "u_bob", "audio", "ended", 1000 + index,
            1000 + index, 2000 + index,
        )
    app.state.save_runtime_state()
    dispatch = app.dispatch
    attempts = []

    def incomplete_once(message, **options):
        if (message.get("type") == "call_history_delete_request"
                and message.get("payload", {}).get("call_ids")):
            attempts.append(message["payload"].get("request_id", ""))
            if len(attempts) == 1:
                return make_response(
                    MessageType.CALL_HISTORY_CHANGED,
                    correlation_id=message["correlation_id"], session_id=message["session_id"],
                    actor_user_id=message["actor_user_id"],
                    payload=CallHistoryChangedPayload(message["payload"]["call_ids"][:1]),
                ).to_dict()
        return dispatch(message, **options)

    app.dispatch = incomplete_once
    with local_server(app) as address:
        result = subprocess.run([str(binary.resolve()), "--call-history-batch", str(address[1])],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=30)
        assert result.returncode == 0, "The typed batch/partial-ACK fixture failed"
        assert len(attempts) == 2 and attempts[0] and attempts[0] == attempts[1]
        assert len(app.call_session_service.list_history("u_alice", "", 100).entries) == 1
        assert len(app.call_session_service.list_history("u_bob", "", 100).entries) == 3
    restored = ServerApplication(**storage)
    assert len(restored.call_session_service.list_history("u_alice", "", 100).entries) == 1
    print("[ok] actual C++ provider rejected partial ACK and verified atomic durable deletion")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    args = parser.parse_args()
    if args.binary and not args.binary.is_file():
        parser.error("--binary must be a built shared-core integration executable")
    with tempfile.TemporaryDirectory(prefix="call-history-batch-") as directory:
        verify_batch(db_file=str(Path(directory) / "service.sqlite3"))
        verify_batch(state_file=str(Path(directory) / "service.json"))
        if args.binary:
            verify_typed_batch(args.binary, db_file=str(Path(directory) / "typed.sqlite3"))
