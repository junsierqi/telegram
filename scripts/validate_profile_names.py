"""Verify canonical self profile parts through actual TCP and optional Qt-free SDK."""
from __future__ import annotations

import argparse
from copy import deepcopy
from contextlib import nullcontext
from dataclasses import asdict
import json
import subprocess
import sys
import threading
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_user_names import seed_user_names_fixture
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.state import UserRecord
from server.server.repositories import POSTGRES_SCHEMA_VERSION, PostgresStateRepository

PARTS = MessageType.PROFILE_NAME_PARTS_UPDATE_REQUEST


def paths(directory: Path, store: str) -> dict:
    return {"state_file": str(directory / "service.json")} if store == "json" else (
        {"db_file": str(directory / "service.sqlite3")} if store == "sqlite" else {})


def run_sdk(binary: Path, address: tuple, directory: Path, cases: list, name: str) -> None:
    source = directory / (name + ".json")
    source.write_text(json.dumps(cases, ensure_ascii=False), encoding="utf-8")
    result = subprocess.run([str(binary.resolve()), address[0], str(address[1]), str(source), "profile-names"],
        capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=35)
    (directory / (name + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
    assert result.returncode == 0, (name, result.stdout, result.stderr)


def check_store(directory: Path, store: str, binary: Path | None) -> dict:
    directory.mkdir(parents=True, exist_ok=False)
    app = ServerApplication(**paths(directory, store))
    seed_user_names_fixture(app.state)
    save = app.state.save_runtime_state
    writes = []

    def saving():
        writes.append(1)
        save()

    with patch.object(app.state, "save_runtime_state", saving), local_server(app) as address:
        with Peer(address) as owner, Peer(address) as bob:
            owner.login("alice")
            bob.login("bob")

            def get():
                result = owner.request(MessageType.PROFILE_GET_REQUEST, {})
                assert result["type"] == "profile_response"
                return result["payload"]

            def update(first, last):
                return owner.request(PARTS, {"first_name": first, "last_name": last})

            assert get()["supports_name_parts"] and get()["first_name"] is None and get()["last_name"] is None
            before = deepcopy(app.state.conversations["conv_alice_bob"])
            start = len(writes)
            result = update("Mary Jane", "Watson")
            assert result["type"] == "profile_response" and result["payload"]["display_name"] == "Mary Jane Watson"
            assert len(writes) == start + 1
            version = app.state.conversations["conv_alice_bob"].change_seq
            assert version == before.change_seq + 1
            result = update("Mary", "Jane Watson")
            assert result["payload"]["first_name"] == "Mary" and len(writes) == start + 2
            assert app.state.conversations["conv_alice_bob"].change_seq == version
            update("Mary", "Jane Watson")
            owner.request(MessageType.PROFILE_UPDATE_REQUEST, {"display_name": "Mary Jane Watson"})
            assert len(writes) == start + 2 and get()["first_name"] == "Mary"
            for first, last in [("A" * 33, "B" * 33), ("中" * 64, "文" * 64), ("😀" * 64, "🚀" * 64),
                                ("Only First", ""), ("Café 中文", "Family Multi Word")]:
                result = update(first, last)
                assert result["type"] == "profile_response", result
                assert (get()["first_name"], get()["last_name"]) == (first, last)
            previous = get()
            invalid = [{"first_name": "", "last_name": "Last"}, {"first_name": "A" * 65, "last_name": ""},
                {"first_name": "A", "last_name": "B" * 65}, {"first_name": " A", "last_name": "B"},
                {"first_name": "A", "last_name": "B "}, {"first_name": "A\nB", "last_name": ""},
                {"first_name": "A\x7f", "last_name": ""}, {"first_name": "A\x85", "last_name": ""},
                {"first_name": None, "last_name": ""}, {"first_name": True, "last_name": ""},
                {"first_name": "A"}, {"first_name": "A", "last_name": "", "owner_user_id": "u_bob"}]
            for payload in invalid:
                count = len(writes)
                assert owner.request(PARTS, payload)["type"] == "error"
                assert get() == previous and len(writes) == count
            assert owner.request(MessageType.PROFILE_UPDATE_REQUEST, {"display_name": "Z" * 65})["type"] == "error"
            assert app.state.users["u_bob"].display_name == "Bob"
            conversation = deepcopy(app.state.conversations["conv_alice_bob"])
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned profile name save fault")):
                assert update("Rollback", "Name")["type"] == "error"
            assert get() == previous and app.state.conversations["conv_alice_bob"] == conversation
            owner.request(MessageType.PROFILE_UPDATE_REQUEST, {"display_name": "Legacy Rename"})
            assert get()["first_name"] is None and get()["last_name"] is None
            if binary:
                run_sdk(binary, address, directory, [
                    {"mode": "get", "unknown": True},
                    {"first_name": "Mary Jane", "last_name": "Watson Parker"},
                    {"mode": "get", "first_name": "Mary Jane", "last_name": "Watson Parker"},
                    {"first_name": "😀" * 64, "last_name": "🚀" * 64},
                    {"first_name": "Only First", "last_name": ""},
                    {"first_name": "", "last_name": "Last", "expected_error": "invalid_input_payload"},
                    {"first_name": "A" * 65, "last_name": "", "expected_error": "invalid_input_payload"},
                    {"mode": "legacy", "display_name": "Legacy SDK", "unknown": True},
                ], "sdk-round-trip")
            update("Mary Jane", "Watson Parker")
            # Witness the transaction lock with competing real service updates and immutable responses.
            barrier = threading.Barrier(3)
            results, errors = [], []

            def rename(first):
                try:
                    barrier.wait(5)
                    updates = []
                    snapshot = app.auth_service.update_name_parts("u_alice", first, "Family",
                        related_update=app.chat_service.user_name_update("u_alice", updates))
                    results.append((snapshot, first))
                except BaseException as error:
                    errors.append(repr(error))

            threads = [threading.Thread(target=rename, args=(first,)) for first in ("Writer One", "Writer Two")]
            for thread in threads:
                thread.start()
            barrier.wait(5)
            for thread in threads:
                thread.join(10)
                assert not thread.is_alive(), "Canonical name update lock did not finish"
            assert not errors and len(results) == 2
            assert all(snapshot.first_name == first and snapshot.display_name == first + " Family"
                       for snapshot, first in results)
            update("Persisted Multiword First", "Persisted Multiword Last")
            assert app.account_lifecycle_service.archive_metadata("u_alice")["profile"]["first_name"] == "Persisted Multiword First"
    if store != "memory":
        # A distinct Python interpreter loads the actual durable record.
        code = ("import json; from server.server.app import ServerApplication; "
            + "a=ServerApplication(**" + repr(paths(directory, store)) + "); "
            + "u=a.state.users['u_alice']; print(json.dumps([u.first_name,u.last_name,u.display_name]))")
        result = subprocess.run([sys.executable, "-c", code], cwd=ROOT, capture_output=True, text=True, timeout=25)
        assert result.returncode == 0, result.stderr
        assert json.loads(result.stdout) == ["Persisted Multiword First", "Persisted Multiword Last",
                                            "Persisted Multiword First Persisted Multiword Last"]
    # New stored fields reject partial, overlong and mismatched pairs rather than guessing.
    for extra in [{"first_name": "First"}, {"first_name": "First", "last_name": "Last"},
                  {"first_name": "A" * 65, "last_name": ""}]:
        try:
            UserRecord("bad", "bad", "unused", "Legacy", **extra)
        except ValueError:
            pass
        else:
            raise AssertionError("Malformed stored name pair accepted")
    return {"store": store, "actual_tcp": True, "invalid_payloads": len(invalid),
            "rollback": True, "immutable_concurrent_responses": True, "sdk": bool(binary),
            "distinct_process_reload": store != "memory"}


def sdk_boundaries(directory: Path, binary: Path) -> int:
    directory.mkdir()
    app = ServerApplication()
    dispatch = app.dispatch
    count = 0
    faults = ["capability-string", "missing-last", "half-null", "wrong-name", "empty-first",
              "long-first", "control-first", "wrong-user", "wrong-actor", "wrong-session", "wrong-type"]
    for mode in ("get", "parts"):
        for fault in faults:
            def malformed(message, **kwargs):
                response = dispatch(message, **kwargs)
                if response["type"] != "profile_response":
                    return response
                fields = response["payload"]
                if fault == "capability-string":
                    fields["supports_name_parts"] = "true"
                elif fault == "missing-last":
                    fields.pop("last_name", None)
                elif fault == "half-null":
                    fields["last_name"] = None
                elif fault == "wrong-name":
                    fields["display_name"] = "Unrelated"
                elif fault == "empty-first":
                    fields["first_name"] = ""
                elif fault == "long-first":
                    fields["first_name"] = "A" * 65
                elif fault == "control-first":
                    fields["first_name"] = "Bad\nName"
                elif fault == "wrong-user":
                    fields["user_id"] = "u_bob"
                elif fault == "wrong-actor":
                    response["actor_user_id"] = "u_bob"
                elif fault == "wrong-session":
                    response["session_id"] = "wrong"
                elif fault == "wrong-type":
                    response["type"] = "unrelated_response"
                return response

            app.auth_service.update_name_parts("u_alice", "SDK First", "SDK Last")
            with patch.object(app, "dispatch", malformed), local_server(app) as address:
                run_sdk(binary, address, directory, [{"mode": mode, "first_name": "SDK First",
                    "last_name": "SDK Last", "expected_error": "bad_response"}], mode + "-" + fault)
            count += 1
    def legacy(message, **kwargs):
        response = dispatch(message, **kwargs)
        if response["type"] == "profile_response":
            for key in ("supports_name_parts", "first_name", "last_name"):
                response["payload"].pop(key, None)
        return response

    with patch.object(app, "dispatch", legacy), local_server(app) as address:
        run_sdk(binary, address, directory, [{"mode": "get", "supported": False},
            {"mode": "legacy", "display_name": "Older Provider", "supported": False},
            {"first_name": "No", "last_name": "Fallback", "expected_error": "bad_response"}], "legacy-provider")
    return count


def postgres_mapping_fixture() -> dict:
    """Capture actual adapter SQL/parameters/row mapping; never execute PostgreSQL."""
    user = UserRecord("u_fixture", "fixture", "unused", "Mary Jane Watson Parker",
                      first_name="Mary Jane", last_name="Watson Parker")
    class Cursor:
        def __init__(self):
            self.calls = []
            self.query = ""

        def execute(self, sql, params=None):
            self.query = " ".join(sql.split())
            self.calls.append((self.query, params, False))

        def executemany(self, sql, rows):
            self.calls.append((" ".join(sql.split()), list(rows), True))

        def fetchone(self):
            return (POSTGRES_SCHEMA_VERSION - 1,) if "MAX(version)" in self.query else None

        def fetchall(self):
            if "FROM users" not in self.query:
                return []
            assert self.query.endswith("first_name, last_name FROM users")
            return [(user.user_id, user.username, user.password_hash, user.display_name, user.two_fa_secret,
                user.avatar_attachment_id, user.email, user.bio, user.profile_username, "[]",
                user.profile_photo_revision, user.personal_channel_id, user.personal_channel_revision,
                user.first_name, user.last_name)]

    cursor = Cursor()
    class Connection:
        def cursor(self):
            return nullcontext(cursor)

    repository = PostgresStateRepository("unused-owned-name-parts-cursor-fixture")
    with patch.object(repository, "_connect", side_effect=lambda: nullcontext(Connection())):
        repository.save({"users": [asdict(user)]})
        bulk = [rows for sql, rows, many in cursor.calls if many and sql.startswith("INSERT INTO users")]
        assert bulk[-1][0][-2:] == (user.first_name, user.last_name) and len(bulk[-1][0]) == 15
        restored = UserRecord(**repository.load()["users"][0])
        assert (restored.first_name, restored.last_name, restored.display_name) == (
            user.first_name, user.last_name, user.display_name)
        for supplied in (True, False):
            record = asdict(user)
            if not supplied:
                record.pop("first_name")
                record.pop("last_name")
            original = deepcopy(record)
            repository.upsert_user(record)
            sql, params, _ = cursor.calls[-1]
            assert record == original and params["has_name_parts"] is supplied
            assert params["first_name"] == (user.first_name if supplied else None)
            assert "WHEN users.display_name = EXCLUDED.display_name THEN users.first_name ELSE NULL END" in sql
            assert "WHEN users.display_name = EXCLUDED.display_name THEN users.last_name ELSE NULL END" in sql
        for parts in [{"first_name": "Half"}, {"first_name": "Wrong", "last_name": "Name"}]:
            try:
                repository.upsert_user({"user_id": "u_fixture", "display_name": "Original", **parts})
            except ValueError:
                pass
            else:
                raise AssertionError("PG partial/mismatched explicit name fields were accepted")
    for name in ("first_name", "last_name"):
        assert any("ALTER TABLE users ADD COLUMN IF NOT EXISTS " + name + " TEXT" in sql
                   for sql, _, _ in cursor.calls)
    assert any("INSERT INTO schema_migrations" in sql and params[0] == POSTGRES_SCHEMA_VERSION
               for sql, params, _ in cursor.calls)
    return {"fixture_only": True, "bulk_load_upsert_migration": True, "live_postgres": "unverified"}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--binary", type=Path)
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    results = [check_store(args.evidence_dir / store, store, args.binary) for store in ("memory", "json", "sqlite")]
    malformed = sdk_boundaries(args.evidence_dir / "sdk-boundaries", args.binary) if args.binary else 0
    (args.evidence_dir / "proof.json").write_text(
        json.dumps({"results": results, "malformed_sdk": malformed, "postgres_mapping": postgres_mapping_fixture(), "ok": True}, indent=2), encoding="utf-8")
    print("[ok] profile name parts: actual TCP3stores, exact boundaries,64each, legacy, rollback/concurrency/reload")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
