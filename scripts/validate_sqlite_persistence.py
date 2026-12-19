"""Validator for C4a SQLite durable persistence boundary."""
from __future__ import annotations

import base64
import sys
import tempfile
import sqlite3
from unittest.mock import patch
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from server.server.app import ServerApplication  # noqa: E402
from server.server.protocol import MessageType, make_envelope  # noqa: E402
from server.server.state import InMemoryState  # noqa: E402


def _login(app: ServerApplication, username: str, password: str, device_id: str, seq: int) -> dict:
    response = app.dispatch(
        {
            **make_envelope(MessageType.LOGIN_REQUEST, correlation_id=f"login_{seq}", sequence=seq),
            "payload": {"username": username, "password": password, "device_id": device_id},
        }
    )
    assert response["type"] == "login_response", response
    return response["payload"]


def _send_message(app: ServerApplication, session: dict, text: str, seq: int) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                MessageType.MESSAGE_SEND,
                correlation_id=f"send_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": {"conversation_id": "conv_alice_bob", "text": text},
        }
    )


def _send_attachment(app: ServerApplication, session: dict, content: bytes, seq: int) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                MessageType.MESSAGE_SEND_ATTACHMENT,
                correlation_id=f"att_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": {
                "conversation_id": "conv_alice_bob",
                "caption": "sqlite attachment",
                "filename": "sqlite.bin",
                "mime_type": "application/octet-stream",
                "content_b64": base64.b64encode(content).decode("ascii"),
                "size_bytes": len(content),
            },
        }
    )


def _fetch_attachment(app: ServerApplication, session: dict, attachment_id: str, seq: int) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                MessageType.ATTACHMENT_FETCH_REQUEST,
                correlation_id=f"fetch_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": {"attachment_id": attachment_id},
        }
    )


def _add_contact(app: ServerApplication, session: dict, target_user_id: str, seq: int) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                MessageType.CONTACT_ADD,
                correlation_id=f"contact_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": {"target_user_id": target_user_id},
        }
    )


def _remote_invite(app: ServerApplication, session: dict, seq: int) -> dict:
    return app.dispatch(
        {
            **make_envelope(
                MessageType.REMOTE_INVITE,
                correlation_id=f"remote_{seq}",
                session_id=session["session_id"],
                actor_user_id=session["user_id"],
                sequence=seq,
            ),
            "payload": {
                "requester_device_id": "dev_alice_win",
                "target_device_id": "dev_bob_win",
            },
        }
    )


def test_sqlite_persists_core_state() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        db_file = str(Path(tmp) / "runtime.sqlite")
        blob_dir = str(Path(tmp) / "blobs")
        app = ServerApplication(db_file=db_file, attachment_dir=blob_dir)
        alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
        bob = _login(app, "bob", "bob_pw", "dev_bob_win", 2)
        _send_message(app, alice, "sqlite survives", 3)
        _add_contact(app, alice, "u_bob", 4)
        remote = _remote_invite(app, alice, 5)
        assert remote["type"] == "remote_session_state", remote
        body = b"sqlite-bytes"
        attached = _send_attachment(app, alice, body, 6)
        attachment_id = attached["payload"]["attachment_id"]

        app2 = ServerApplication(db_file=db_file, attachment_dir=blob_dir)
        assert alice["session_id"] in app2.state.sessions
        assert bob["session_id"] in app2.state.sessions
        assert "u_bob" in app2.state.contacts["u_alice"]
        assert any(m["text"] == "sqlite survives" for m in app2.state.conversations["conv_alice_bob"].messages)
        assert any(r.state == "awaiting_approval" for r in app2.state.remote_sessions.values())

        alice2 = _login(app2, "alice", "alice_pw", "dev_alice_win", 7)
        fetched = _fetch_attachment(app2, alice2, attachment_id, 8)
        assert fetched["type"] == "attachment_fetch_response", fetched
        assert base64.b64decode(fetched["payload"]["content_b64"]) == body
        del app2
        del app


def test_json_mode_still_works() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        state_file = str(Path(tmp) / "runtime.json")
        app = ServerApplication(state_file=state_file)
        alice = _login(app, "alice", "alice_pw", "dev_alice_win", 1)
        _send_message(app, alice, "json still works", 2)
        app2 = ServerApplication(state_file=state_file)
        assert any(m["text"] == "json still works" for m in app2.state.conversations["conv_alice_bob"].messages)
        del app2
        del app


def test_snapshot_failure_preserves_prior_state():
    with tempfile.TemporaryDirectory(prefix="snapshot-failure-") as tmp:
        json_path = Path(tmp) / "runtime.json"
        app = ServerApplication(state_file=str(json_path))
        app.state.users["u_alice"].display_name = "Saved Before Failure"
        app.state.save_runtime_state()
        app.state.users["u_alice"].display_name = "Uncommitted Update"
        with patch("server.server.state.os.replace", side_effect=OSError("fixture replacement failure")):
            try:
                app.state.save_runtime_state()
            except OSError:
                pass
            else:
                raise AssertionError("JSON replacement failure swallowed")
        assert ServerApplication(state_file=str(json_path)).state.users["u_alice"].display_name == "Saved Before Failure"
        assert list(Path(tmp).glob(".runtime.json.*.tmp")) == []

        sqlite_path = Path(tmp) / "state.sqlite"
        app = ServerApplication(db_file=str(sqlite_path))
        app.state.users["u_alice"].display_name = "Saved Before Failure"
        app.state.save_runtime_state()
        app.state.users["u_alice"].display_name = None
        try:
            app.state.save_runtime_state()
        except sqlite3.IntegrityError:
            pass
        else:
            raise AssertionError("Fixture did not violate the SQLite constraint")
        assert ServerApplication(db_file=str(sqlite_path)).state.users["u_alice"].display_name == "Saved Before Failure"


def test_saved_empty_snapshot_does_not_seed_accounts():
    with tempfile.TemporaryDirectory(prefix="empty-snapshot-") as tmp:
        for storage in ({"db_file": str(Path(tmp) / "empty.sqlite")},
                        {"state_file": str(Path(tmp) / "empty.json")}):
            initial = ServerApplication(**storage, seed_defaults=False)
            assert not initial.state.users and not initial.state.devices
            initial.state.save_runtime_state()

            restored = ServerApplication(**storage)
            assert not restored.state.users and not restored.state.devices
            assert not restored.state.sessions and not restored.state.conversations


def test_schema_prepared_before_requests():
    with tempfile.TemporaryDirectory(prefix="sqlite-startup-") as tmp:
        path = Path(tmp) / "service.sqlite"
        app = ServerApplication(db_file=str(path))
        with app.state._connect_sqlite() as conn:
            assert conn.execute("SELECT name FROM sqlite_master WHERE name = 'sessions'").fetchone()
        with patch.object(app.state, "_ensure_sqlite_schema", side_effect=AssertionError("request repeated schema preparation")):
            session = _login(app, "alice", "alice_pw", "startup-device", 1)
            response = _send_message(app, session, "no request schema work", 2)
            assert response["type"] == "message_deliver", response
            app.state.save_runtime_state()
        restored = ServerApplication(db_file=str(path))
        assert session["session_id"] in restored.state.sessions
        assert any(message["text"] == "no request schema work"
                   for message in restored.state.conversations["conv_alice_bob"].messages)


def test_legacy_schema_migrated_at_startup():
    with tempfile.TemporaryDirectory(prefix="sqlite-legacy-") as tmp:
        path = Path(tmp) / "legacy.sqlite"
        user = ServerApplication().state.users["u_alice"]
        conn = sqlite3.connect(path)
        try:
            conn.execute("CREATE TABLE users (user_id TEXT PRIMARY KEY, username TEXT NOT NULL, "
                         "password_hash TEXT NOT NULL, display_name TEXT NOT NULL)")
            conn.execute("INSERT INTO users VALUES (?, ?, ?, ?)",
                         (user.user_id, user.username, user.password_hash, "Legacy Alice"))
            conn.commit()
        finally:
            conn.close()
        app = ServerApplication(db_file=str(path))
        assert set(app.state.users) == {"u_alice"}
        assert app.state.users["u_alice"].display_name == "Legacy Alice"
        with patch.object(app.state, "_ensure_sqlite_schema", side_effect=AssertionError("migration deferred to login")):
            session = _login(app, "alice", "alice_pw", "legacy-device", 1)
        assert session["session_id"] in ServerApplication(db_file=str(path)).state.sessions


def test_missing_database_recreated_on_save():
    with tempfile.TemporaryDirectory(prefix="sqlite-recreate-") as tmp:
        path = Path(tmp) / "service.sqlite"
        app = ServerApplication(db_file=str(path))
        session = _login(app, "alice", "alice_pw", "recreate-device", 1)
        _send_message(app, session, "survives recreation", 2)
        path.unlink()
        app.state.save_runtime_state()
        restored = ServerApplication(db_file=str(path))
        assert session["session_id"] in restored.state.sessions
        assert any(message["text"] == "survives recreation"
                   for message in restored.state.conversations["conv_alice_bob"].messages)


def test_schema_failure_surfaces_and_retry_migrates():
    with tempfile.TemporaryDirectory(prefix="sqlite-init-failure-") as tmp:
        path = Path(tmp) / "service.sqlite"
        with patch.object(InMemoryState, "_ensure_sqlite_schema", side_effect=sqlite3.OperationalError("fixture schema failure")):
            try:
                ServerApplication(db_file=str(path))
            except sqlite3.OperationalError:
                pass
            else:
                raise AssertionError("Schema initialization failure swallowed")
        app = ServerApplication(db_file=str(path))
        session = _login(app, "alice", "alice_pw", "retry-device", 1)
        assert session["session_id"] in ServerApplication(db_file=str(path)).state.sessions


SCENARIOS = [
    ("schema_prepared_before_requests", test_schema_prepared_before_requests),
    ("legacy_schema_migrated_at_startup", test_legacy_schema_migrated_at_startup),
    ("missing_database_recreated_on_save", test_missing_database_recreated_on_save),
    ("schema_failure_surfaces_and_retry_migrates", test_schema_failure_surfaces_and_retry_migrates),
    ("snapshot_failure_preserves_prior_state", test_snapshot_failure_preserves_prior_state),
    ("sqlite_persists_core_state", test_sqlite_persists_core_state),
    ("json_mode_still_works", test_json_mode_still_works),
    ("saved_empty_snapshot_does_not_seed_accounts", test_saved_empty_snapshot_does_not_seed_accounts),
]


def main() -> int:
    failures: list[str] = []
    for name, fn in SCENARIOS:
        try:
            fn()
            print(f"[ok ] {name}")
        except Exception as exc:
            failures.append(f"{name}: {exc}")
            print(f"[FAIL] {name}: {exc}")
    print(f"passed {len(SCENARIOS) - len(failures)}/{len(SCENARIOS)}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
