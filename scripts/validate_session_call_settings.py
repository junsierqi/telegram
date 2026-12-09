"""Verify current-authorization incoming-call eligibility over real local TCP."""
from __future__ import annotations

import json
import sqlite3
import sys
from contextlib import ExitStack, closing
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any
from unittest.mock import MagicMock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.repositories import PostgresStateRepository
from server.server.state import SessionRecord


def settings(peer: Peer, disabled: bool | None = None) -> dict[str, Any]:
    kind = (MessageType.SESSION_CALL_SETTINGS_GET_REQUEST if disabled is None
            else MessageType.SESSION_CALL_SETTINGS_UPDATE_REQUEST)
    result = peer.request(kind, {} if disabled is None else {"calls_disabled": disabled})
    assert result["type"] == "session_call_settings", result.get("type")
    assert set(result["payload"]) == {"calls_disabled"}
    assert type(result["payload"]["calls_disabled"]) is bool
    if disabled is not None:
        assert result["payload"]["calls_disabled"] == disabled
    return result["payload"]


def pending(peer: Peer) -> list[dict[str, Any]]:
    result = peer.request(MessageType.CALL_PENDING_REQUEST, {})
    assert result["type"] == "call_pending"
    return result["payload"]["calls"]


def call_action(peer: Peer, action: str, call_id: str) -> dict[str, Any]:
    return peer.request(MessageType(f"call_{action}_request"), {"call_id": call_id})


def assert_error(result: dict[str, Any], code: str) -> None:
    assert result["type"] == "error" and result["payload"]["code"] == code


def verify(storage: dict[str, Path]) -> None:
    app = ServerApplication(**storage)
    identities: list[tuple[str, str, bool]] = []
    with ExitStack() as stack:
        endpoint = stack.enter_context(local_server(app))
        alice, bob, mirror, other = [stack.enter_context(Peer(endpoint)) for _ in range(4)]
        alice.login("alice")
        bob.login("bob")
        mirror.login("bob")  # Same device ID, different authorization.
        response = other.request(MessageType.LOGIN_REQUEST, {
            "username": "bob", "password": "bob_pw", "device_id": "calls-policy-other",
        })
        assert response["type"] == "login_response"
        other.credential = response["payload"]["session_id"]
        other.actor = response["payload"]["user_id"]
        assert bob.credential != mirror.credential
        assert settings(bob) == settings(mirror) == settings(other) == {"calls_disabled": False}
        settings(bob, True)
        settings(bob, True)
        assert settings(mirror) == settings(other) == {"calls_disabled": False}

        for malformed in ({}, {"calls_disabled": None}, {"calls_disabled": 0},
                          {"calls_disabled": "false"}, {"calls_disabled": []},
                          {"calls_disabled": False, "session_id": mirror.credential},
                          {"calls_disabled": False, "device_id": "connection-fixture-bob"}, []):
            assert_error(bob.request(MessageType.SESSION_CALL_SETTINGS_UPDATE_REQUEST, malformed),
                         "invalid_input_payload")
        assert_error(bob.request(MessageType.SESSION_CALL_SETTINGS_GET_REQUEST, {"extra": True}),
                     "invalid_input_payload")
        assert_error(bob.request(MessageType.SESSION_CALL_SETTINGS_GET_REQUEST, {}, actor=alice.actor),
                     "session_actor_mismatch")
        assert_error(bob.request(MessageType.SESSION_CALL_SETTINGS_UPDATE_REQUEST,
                                 {"calls_disabled": False}, credential="invalid-owned-session"),
                     "invalid_session")
        assert settings(bob)["calls_disabled"] and not settings(mirror)["calls_disabled"]

        def ring(caller: Peer, callee: Peer, device: str = "") -> str:
            result = caller.request(MessageType.CALL_INVITE_REQUEST, {
                "callee_user_id": callee.actor, "callee_device_id": device, "kind": "audio",
            })
            assert result["type"] == "call_state"
            return result["payload"]["call_id"]

        first = ring(alice, bob, "connection-fixture-bob")
        assert not pending(bob) and not pending(other)
        assert [call["call_id"] for call in pending(mirror)] == [first]
        assert not any(event["type"] == "call_state" and event["payload"]["call_id"] == first
                       and event["payload"]["state"] == "ringing" for event in bob.pending)
        assert any(event["type"] == "call_state" and event["payload"]["call_id"] == first
                   and event["payload"]["state"] == "ringing" for event in mirror.pending)
        assert_error(call_action(bob, "accept", first), "call_participant_denied")
        assert [call["call_id"] for call in pending(mirror)] == [first]
        assert call_action(mirror, "accept", first)["payload"]["state"] == "accepted"
        settings(mirror, True)
        assert call_action(mirror, "get", first)["payload"]["state"] == "accepted"
        assert call_action(alice, "end", first)["payload"]["state"] == "ended"
        pending(bob)  # Response barrier drains preceding actual push frames.
        assert any(event["type"] == "call_state" and event["payload"]["call_id"] == first
                   and event["payload"]["state"] == "ended" for event in bob.pending)

        settings(bob, False)
        second = ring(alice, bob)
        assert [call["call_id"] for call in pending(bob)] == [second]
        assert not pending(mirror)
        assert [call["call_id"] for call in pending(other)] == [second]
        assert call_action(bob, "accept", second)["payload"]["state"] == "accepted"
        settings(bob, True)
        assert call_action(bob, "get", second)["payload"]["state"] == "accepted"
        assert call_action(alice, "end", second)["payload"]["state"] == "ended"

        outgoing = ring(bob, alice)
        assert [call["call_id"] for call in pending(alice)] == [outgoing]
        assert call_action(alice, "accept", outgoing)["payload"]["state"] == "accepted"
        assert call_action(bob, "end", outgoing)["payload"]["state"] == "ended"
        identities = [(peer.credential, peer.actor, disabled)
                      for peer, disabled in ((bob, True), (mirror, True), (other, False))]

    with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned storage failure")):
        try:
            app.session_call_settings_service.update(identities[0][0], identities[0][1], False)
        except ServiceError as exc:
            assert exc.code == ErrorCode.UNKNOWN
        else:
            raise AssertionError("Storage failure did not reject update")
    assert app.state.sessions[identities[0][0]].calls_disabled

    reloaded = ServerApplication(**storage)
    with local_server(reloaded) as endpoint, Peer(endpoint) as resumed:
        for credential, actor, disabled in identities:
            resumed.credential, resumed.actor = credential, actor
            assert settings(resumed) == {"calls_disabled": disabled}
        resumed.login("bob")
        assert settings(resumed) == {"calls_disabled": False}
        old_credential, old_actor, _ = identities[0]
        resumed.credential, resumed.actor = old_credential, old_actor
        assert settings(resumed)["calls_disabled"]
        response = resumed.request(MessageType.SESSION_END_REQUEST, {})
        assert response["type"] == "session_end_response"
        assert_error(resumed.request(MessageType.SESSION_CALL_SETTINGS_GET_REQUEST, {}), "invalid_session")


def verify_legacy_snapshot(directory: Path) -> None:
    app = ServerApplication()
    identity = app.auth_service.login("bob", "bob_pw", "legacy-call-device")
    payload = app.state._runtime_payload()
    for session in payload["sessions"]:
        session.pop("calls_disabled")
    path = directory / "legacy.json"
    path.write_text(json.dumps(payload), encoding="utf-8")
    reloaded = ServerApplication(state_file=path)
    assert not reloaded.state.sessions[identity["session_id"]].calls_disabled
    sqlite_path = directory / "legacy.sqlite"
    legacy = ServerApplication(db_file=sqlite_path)
    legacy_identity = legacy.auth_service.login("bob", "bob_pw", "legacy-sqlite-device")
    with closing(sqlite3.connect(sqlite_path)) as connection, connection:
        connection.execute("ALTER TABLE sessions DROP COLUMN calls_disabled")
    migrated = ServerApplication(db_file=sqlite_path)
    assert not migrated.state.sessions[legacy_identity["session_id"]].calls_disabled
    migrated.session_call_settings_service.update(legacy_identity["session_id"], legacy_identity["user_id"], True)
    assert ServerApplication(db_file=sqlite_path).state.sessions[legacy_identity["session_id"]].calls_disabled
    try:
        SessionRecord("invalid", "bob", "device", calls_disabled="false")
    except ValueError:
        pass
    else:
        raise AssertionError("Malformed persisted eligibility was silently enabled")


def verify_postgres_adapter() -> None:
    # SQL adapter contract only; these recording cursors do not execute PostgreSQL.
    cursor = MagicMock()
    cursor.__enter__.return_value = cursor
    connection = MagicMock()
    connection.__enter__.return_value = connection
    connection.cursor.return_value = cursor
    repository = PostgresStateRepository("unused-owned-recording-adapter")

    def one() -> tuple[Any, ...] | None:
        query = cursor.execute.call_args.args[0]
        if "MAX(version)" in query:
            return (39,)
        if "SELECT payload FROM runtime_snapshots" in query:
            return ("{}",)
        return None

    def rows() -> list[tuple[Any, ...]]:
        query = cursor.execute.call_args.args[0]
        if "FROM sessions" in query:
            return [("session", "owner", "device", 0.0, True)]
        return []

    cursor.fetchone.side_effect = one
    cursor.fetchall.side_effect = rows
    with patch.object(repository, "_connect", return_value=connection):
        repository.upsert_session({"session_id": "session", "user_id": "owner",
                                   "device_id": "device", "last_seen_at": 0.0})
        sql, values = cursor.execute.call_args.args
        assert "calls_disabled" in sql and values["calls_disabled"] is False
        repository.save({"sessions": [{"session_id": "session", "user_id": "owner",
                                       "device_id": "device", "calls_disabled": True}]})
        inserts = [call for call in cursor.executemany.call_args_list
                   if "INSERT INTO sessions" in call.args[0]]
        assert len(inserts) == 1 and inserts[0].args[1] == [("session", "owner", "device", 0.0, True)]
        restored = repository.load()
        assert restored is not None and restored["sessions"][0]["calls_disabled"] is True
        assert any("ALTER TABLE sessions ADD COLUMN IF NOT EXISTS calls_disabled" in call.args[0]
                   for call in cursor.execute.call_args_list)
    print("[ok] recording PostgreSQL adapter schema/upsert/snapshot/load contract; not live SQL")


def main() -> None:
    verify_postgres_adapter()
    with TemporaryDirectory(prefix="session-call-settings-") as temporary:
        directory = Path(temporary)
        for storage in ({"state_file": directory / "calls.json"}, {"db_file": directory / "calls.sqlite"}):
            verify(storage)
            print("[ok] real TCP current-session call eligibility, isolation, admission and durable reload",
                  next(iter(storage)))
        verify_legacy_snapshot(directory)
        print("[ok] legacy session defaults and malformed persisted value rejection")
    print("[boundary] Fresh service instances, not independent process restart; PostgreSQL live migration"
          " requires an explicitly disposable database. SDK and desktop binding are the next feature slice.")


if __name__ == "__main__":
    main()
