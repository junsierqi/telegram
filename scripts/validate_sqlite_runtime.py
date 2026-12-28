"""Verify the owned SQLite runtime and durable transactions in fresh processes."""

from __future__ import annotations

import argparse
import json
import sqlite3
import subprocess
import sys
import tempfile
from contextlib import closing
from pathlib import Path

from prepare_sqlite_runtime import child_environment, verify_runtime


def durable_checks(directory: Path) -> dict:
    database = directory / "runtime.sqlite3"
    with closing(sqlite3.connect(database)) as connection:
        assert connection.execute("PRAGMA journal_mode").fetchone()[0] == "delete"
        assert connection.execute("PRAGMA synchronous").fetchone()[0] == 2
        connection.execute("CREATE TABLE receipts (id TEXT PRIMARY KEY, body TEXT NOT NULL)")
        connection.execute("INSERT INTO receipts VALUES ('original', 'durable')")
        connection.commit()
        try:
            with connection:
                connection.execute("INSERT INTO receipts VALUES ('rollback', 'temporary')")
                connection.execute("INSERT INTO receipts VALUES ('original', 'duplicate')")
        except sqlite3.IntegrityError:
            pass
        else:
            raise AssertionError("Original uniqueness constraint was bypassed")
        assert connection.execute("SELECT COUNT(*) FROM receipts").fetchone()[0] == 1
    child = r'''
import os, sqlite3, sys
connection = sqlite3.connect(sys.argv[1])
assert connection.execute("PRAGMA journal_mode").fetchone()[0] == "delete"
assert connection.execute("PRAGMA synchronous").fetchone()[0] == 2
connection.execute("BEGIN IMMEDIATE")
connection.execute("INSERT INTO receipts VALUES (?, ?)", (sys.argv[2], "original body"))
if sys.argv[2] == "after-commit":
    connection.commit()
os._exit(73)
'''
    for stage in ("before-commit", "after-commit"):
        result = subprocess.run(
            [sys.executable, "-I", "-c", child, str(database), stage],
            env=child_environment(), capture_output=True, text=True, timeout=60,
        )
        assert result.returncode == 73, (stage, result.returncode, result.stderr)
        with closing(sqlite3.connect(database)) as connection:
            rows = dict(connection.execute("SELECT id, body FROM receipts"))
            assert rows.get("original") == "durable"
            assert "rollback" not in rows and "before-commit" not in rows
            assert ("after-commit" in rows) == (stage == "after-commit")
            assert connection.execute("PRAGMA integrity_check").fetchone()[0] == "ok"
    backup = directory / "backup.sqlite3"
    with closing(sqlite3.connect(database)) as source:
        with closing(sqlite3.connect(backup)) as destination:
            source.backup(destination)
            assert destination.execute("PRAGMA integrity_check").fetchone()[0] == "ok"
            assert dict(destination.execute("SELECT id, body FROM receipts")) == rows
    # On Windows this also demonstrates that no connection still owns the original handle.
    renamed = directory / "closed.sqlite3"
    database.rename(renamed)
    renamed.unlink()
    backup.unlink()
    return dict(journal="delete", synchronous=2, crash_before_commit="rolled-back",
                crash_after_commit="durable", constraints="preserved", backup="identical",
                integrity="ok", handles="closed")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    if sys.platform != "win32":
        raise SystemExit("Managed runtime verification requires Windows")
    actual = verify_runtime(Path(sys.prefix).resolve())
    assert Path(actual["python"]) == Path(sys.executable).resolve()
    assert sqlite3.sqlite_version == actual["sqlite"]
    assert actual["process_identity_verified"] and actual["ssl_imported"]
    with tempfile.TemporaryDirectory(prefix="telegram-sqlite-runtime-") as temporary:
        checks = durable_checks(Path(temporary))
    proof = dict(runtime=actual, durability=checks, passed=True)
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=False)
        (args.evidence_dir / "proof.json").write_text(
            json.dumps(proof, indent=2) + "\n", encoding="utf-8",
        )
    print(json.dumps(proof, indent=2))


if __name__ == "__main__":
    main()
