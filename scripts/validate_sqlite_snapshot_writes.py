"""Verify snapshot write reduction, original SQL constraints and atomic durable reload."""

from __future__ import annotations

import argparse
import json
import os
import sqlite3
import subprocess
import sys
import tempfile
from contextlib import closing
from copy import deepcopy
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from server.server import state as state_module


def database_rows(path: Path) -> dict[str, list[tuple]]:
    with closing(sqlite3.connect(path)) as connection:
        tables = [row[0] for row in connection.execute(
            "SELECT name FROM sqlite_schema WHERE type='table' ORDER BY name"
        )]
        return {table: sorted(connection.execute(
            'SELECT * FROM "' + table.replace('"', '""') + '"'
        ).fetchall(), key=repr) for table in tables}


def verify_state(path: Path, *, no_op_only: bool) -> dict:
    original_connection = state_module._ClosingConnection
    saves = []
    fail_settings = False

    class Connection(original_connection):
        def executemany(self, statement, parameters, *args, **kwargs):
            if fail_settings and (statement.strip().startswith("INSERT INTO account_settings")
                                  or statement.strip().startswith('UPDATE "account_settings"')):
                raise sqlite3.OperationalError("Owned snapshot insertion failure")
            return super().executemany(statement, parameters, *args, **kwargs)

        def __exit__(self, *args):
            changes = self.total_changes
            try:
                return super().__exit__(*args)
            finally:
                saves.append(changes)

    state_module._ClosingConnection = Connection
    try:
        state = state_module.InMemoryState(db_file=str(path))
        owner, target = list(state.users)[:2]
        state.contact_aliases.setdefault(owner, {})[target] = "Original alias"
        state.account_settings[owner] = {"who_can_add_to_groups": "contacts"}
        state.save_runtime_state()
        before = database_rows(path)
        saves.clear()
        state.save_runtime_state()
        state.save_runtime_state()
        assert saves == [0, 0], f"Unchanged snapshots rewrote rows: {saves}"
        assert database_rows(path) == before
        if no_op_only:
            return {"no_op_changed_rows": saves}

        saves.clear()
        state.account_settings[owner]["who_can_add_to_groups"] = "everybody"
        state.save_runtime_state()
        assert len(saves) == 1 and 0 < saves[0] <= 2, f"Single settings change rewrote unrelated rows: {saves}"
        single_change_rows = saves[0]
        changed = database_rows(path)
        assert {name for name in before if before[name] != changed[name]} == {"account_settings"}

        aliases = deepcopy(state.contact_aliases)
        settings = deepcopy(state.account_settings)
        state.contact_aliases[owner][target] = "Rejected alias"
        state.account_settings[owner]["who_can_add_to_groups"] = "nobody"
        fail_settings = True
        try:
            state.save_runtime_state()
        except sqlite3.OperationalError as error:
            assert str(error) == "Owned snapshot insertion failure"
        else:
            raise AssertionError("Failed snapshot was acknowledged as durable")
        assert database_rows(path) == changed, "SQL fault partially committed an earlier table"
        fail_settings = False
        # Domain services own memory rollback; State must retain SQL rollback.
        state.contact_aliases = aliases
        state.account_settings = settings
        saves.clear()
        state.save_runtime_state()
        assert saves == [0], "Failed transaction left a stale committed-row memo"
        state.contact_aliases[owner][target] = "Accepted alias"
        state.save_runtime_state()
        assert 0 < saves[-1] <= 2

        with closing(sqlite3.connect(path)) as external, external:
            external.execute("UPDATE contact_aliases SET display_name = ? WHERE owner_user_id = ?",
                             ("External stale edit", owner))
        state.save_runtime_state()
        assert state_module.InMemoryState(db_file=str(path), seed_defaults=False).contact_aliases == state.contact_aliases
        program = """import json, os, sys
from server.server.state import InMemoryState
s = InMemoryState(db_file=sys.argv[1], seed_defaults=False)
print(json.dumps({'pid': os.getpid(), 'alias': s.contact_aliases[sys.argv[2]][sys.argv[3]],
                  'settings': s.account_settings[sys.argv[2]]}))
"""
        result = subprocess.run([sys.executable, "-c", program, str(path), owner, target],
                                cwd=ROOT, capture_output=True, text=True, check=True)
        loaded = json.loads(result.stdout)
        assert loaded["pid"] != os.getpid() and loaded["alias"] == "Accepted alias"
        assert loaded["settings"] == state.account_settings[owner]
        return {"no_op_changed_rows": [0, 0], "single_change_rows": single_change_rows,
                "atomic_fault_retry": True, "external_edit_reconciled": True,
                "reloaded_process": loaded["pid"]}
    finally:
        state_module._ClosingConnection = original_connection


def verify_bindings(path: Path) -> dict:
    from server.server.sqlite_snapshot import replace_snapshot_rows

    with closing(sqlite3.connect(path)) as connection, connection:
        connection.execute("CREATE TABLE entries (id TEXT PRIMARY KEY, value TEXT NOT NULL)")
        connection.execute("CREATE TABLE buffers (id TEXT PRIMARY KEY, data BLOB)")
        connection.commit()
        insert = "INSERT INTO entries (id, value) VALUES (?, ?)"
        named = "INSERT INTO entries (id, value) VALUES (:identifier, :payload)"
        connection.execute("BEGIN IMMEDIATE")
        replace_snapshot_rows(connection, insert, [("a", "A"), ("b", "B")])
        connection.commit()
        before = connection.total_changes
        untouched = connection.execute("SELECT rowid FROM entries WHERE id = 'b'").fetchone()[0]
        updated = connection.execute("SELECT rowid FROM entries WHERE id = 'a'").fetchone()[0]
        connection.execute("BEGIN IMMEDIATE")
        replace_snapshot_rows(connection, insert, [("b", "B"), ("a", "A")])
        connection.commit()
        assert connection.total_changes == before, "Reordered relational rows were rewritten"
        connection.execute("BEGIN IMMEDIATE")
        replace_snapshot_rows(connection, named, [
            {"identifier": "a", "payload": "A2", "ignored": True},
            {"identifier": "b", "payload": "B"},
        ])
        connection.commit()
        assert 0 < connection.total_changes - before <= 2
        assert connection.execute("SELECT rowid FROM entries WHERE id = 'b'").fetchone()[0] == untouched
        assert connection.execute("SELECT rowid FROM entries WHERE id = 'a'").fetchone()[0] == updated
        expected = connection.execute("SELECT * FROM entries ORDER BY id").fetchall()
        for statement, rows, failure in (
            (insert, [("a", "A2"), ("a", "A2")], sqlite3.IntegrityError),
            (named, [{"identifier": "a"}], sqlite3.ProgrammingError),
            (insert, [{"": "a"}], sqlite3.ProgrammingError),
        ):
            connection.execute("BEGIN IMMEDIATE")
            try:
                replace_snapshot_rows(connection, statement, rows)
            except failure:
                connection.rollback()
            else:
                raise AssertionError("Original SQLite constraint/binding error was hidden")
            assert connection.execute("SELECT * FROM entries ORDER BY id").fetchall() == expected
        connection.execute("BEGIN IMMEDIATE")
        replace_snapshot_rows(connection, insert, [(None, "same"), (None, "same")])
        connection.commit()
        assert connection.execute("SELECT COUNT(*) FROM entries").fetchone()[0] == 2
        before = connection.total_changes
        connection.execute("BEGIN IMMEDIATE")
        replace_snapshot_rows(connection, insert, [(None, "same"), (None, "same")])
        connection.commit()
        assert connection.total_changes == before, "Nullable duplicate multiplicity changed"
        connection.execute("BEGIN IMMEDIATE")
        replace_snapshot_rows(connection, "INSERT INTO buffers (id, data) VALUES (?, ?)",
                              [("buffer", bytearray(b"owned-data"))])
        connection.commit()
        assert connection.execute("SELECT data FROM buffers").fetchone()[0] == b"owned-data"
        connection.execute("BEGIN IMMEDIATE")
        replace_snapshot_rows(connection, insert, [])
        connection.commit()
        assert connection.execute("SELECT COUNT(*) FROM entries").fetchone()[0] == 0
    return {"named_bindings": True, "unchanged_rowid": True, "duplicate_constraints": True,
            "binding_errors": True, "nullable_multiplicity": True, "buffer_binding": True,
            "empty_snapshot": True}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--no-op-only", action="store_true")
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="sqlite-snapshot-writes-") as directory:
        root = Path(directory)
        report = {"state": verify_state(root / "state.sqlite3", no_op_only=args.no_op_only)}
        if not args.no_op_only:
            report["bindings"] = verify_bindings(root / "bindings.sqlite3")
        if args.evidence_dir:
            args.evidence_dir.mkdir(parents=True, exist_ok=False)
            (args.evidence_dir / "verification.json").write_text(
                json.dumps(report, indent=2) + "\n", encoding="utf-8"
            )
        print(json.dumps(report))


if __name__ == "__main__":
    main()
