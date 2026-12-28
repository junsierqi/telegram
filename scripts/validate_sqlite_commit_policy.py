"""Check service SQLite durability, portable backups and guarded legacy access."""
from __future__ import annotations

import argparse
from contextlib import closing
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from server.server import state as state_module


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def database_files(database: Path) -> dict[str, str]:
    return {path.name: digest(path) for path in database.parent.glob(database.name + "*")
            if path.is_file()}


def check(directory: Path, evidence: Path) -> dict:
    database = directory / "state.sqlite3"
    state = state_module.InMemoryState(db_file=str(database))
    state.contact_aliases = {"u_alice": {"u_bob": "original durable alias"}}
    state.save_runtime_state()
    eligible = (sqlite3.sqlite_version_info >= (3, 51, 3)
                and hasattr(sqlite3.Connection, "setconfig")
                and hasattr(sqlite3, "SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE"))
    with state._connect_sqlite() as connection:
        mode = connection.execute("PRAGMA journal_mode").fetchone()[0]
        synchronous = connection.execute("PRAGMA synchronous").fetchone()[0]
        assert mode == ("wal" if eligible else "delete")
        assert synchronous >= 2
        assert connection.execute("PRAGMA foreign_keys").fetchone()[0] == 1
        if eligible:
            assert connection.getconfig(sqlite3.SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE)
            assert connection.execute("PRAGMA wal_autocheckpoint").fetchone()[0] == 1000
    child = r'''
import os,sys
from pathlib import Path
sys.path.insert(0,sys.argv[1])
from server.server import state as module
state=module.InMemoryState(db_file=sys.argv[2],seed_defaults=False)
original=module._ClosingConnection
class CrashConnection(original):
    def __exit__(self,*args):
        if sys.argv[3]=="before-commit": os._exit(73)
        super().__exit__(*args)
        os._exit(73)
module._ClosingConnection=CrashConnection
state.contact_aliases["u_alice"]["u_bob"]=sys.argv[3]
state.save_runtime_state()
raise AssertionError("Crash boundary was not exercised")
'''
    crashes = []
    for stage in ("before-commit", "after-commit"):
        result = subprocess.run([sys.executable, "-I", "-c", child, str(ROOT), str(database), stage],
                                capture_output=True, text=True, timeout=60)
        (evidence / (stage + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 73, (stage, result.returncode)
        restored = state_module.InMemoryState(db_file=str(database), seed_defaults=False)
        expected = "original durable alias" if stage == "before-commit" else "after-commit"
        assert restored.contact_aliases["u_alice"]["u_bob"] == expected
        crashes.append({"stage": stage, "exit": result.returncode, "durability": "preserved"})
    with restored._connect_sqlite() as connection:
        assert connection.execute("PRAGMA integrity_check").fetchone()[0] == "ok"
    backup = directory / "portable.sqlite3"
    with restored._connect_sqlite() as source:
        with closing(sqlite3.connect(backup)) as destination:
            source.backup(destination)
            assert destination.execute("PRAGMA journal_mode=DELETE").fetchone()[0] == "delete"
    with backup.open("rb") as stream:
        assert stream.read(20)[18:20] == b"\x01\x01"
    legacy_copy = directory / "legacy-export.sqlite3"
    shutil.copy2(backup, legacy_copy)
    legacy = Path(sys.base_prefix) / ("python.exe" if os.name == "nt" else "bin/python3")
    legacy_result = None
    if legacy.is_file() and legacy.resolve() != Path(sys.executable).resolve():
        program = r'''
import json,sqlite3,sys
from pathlib import Path
from unittest.mock import patch
sys.path.insert(0,sys.argv[1])
from server.server.state import InMemoryState
result={"sqlite":sqlite3.sqlite_version,"unsafe_wal_opened":False}
if sqlite3.sqlite_version_info<(3,51,3):
    if sys.argv[4]=="wal":
        with patch("server.server.state.sqlite3.connect") as connect:
            try: InMemoryState(db_file=sys.argv[2],seed_defaults=False)
            except sqlite3.DatabaseError: pass
            else: raise AssertionError("Old engine admitted WAL state")
            connect.assert_not_called()
        result["wal_refused_before_connect"]=True
    with sqlite3.connect(sys.argv[3]) as connection:
        assert connection.execute("PRAGMA journal_mode").fetchone()[0]=="delete"
    state=InMemoryState(db_file=sys.argv[3],seed_defaults=False)
    assert state.contact_aliases["u_alice"]["u_bob"]=="after-commit"
    result["portable_delete_restored"]=True
else:
    result["legacy_probe_not_applicable"]=True
print(json.dumps(result))
'''
        before = database_files(database)
        result = subprocess.run([str(legacy), "-I", "-c", program, str(ROOT), str(database),
                                 str(legacy_copy), mode], capture_output=True, text=True, timeout=60)
        (evidence / "base-engine.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, result.returncode
        assert database_files(database) == before
        legacy_result = json.loads(result.stdout)
    current = state_module.InMemoryState(db_file=str(backup), seed_defaults=False)
    assert current.contact_aliases == restored.contact_aliases
    # Labelled version/header fixture; the actual old SQLite engine never opens WAL.
    invalid = directory / "old-engine-wal.sqlite3"
    header = bytearray(100)
    header[:16] = b"SQLite format 3\x00"
    header[18:20] = b"\x02\x02"
    invalid.write_bytes(header)
    before = database_files(invalid)
    with patch.object(sqlite3, "sqlite_version_info", (3, 51, 2)):
        with patch.object(sqlite3, "connect") as connect:
            try:
                state_module.InMemoryState(db_file=str(invalid), seed_defaults=False)
            except sqlite3.DatabaseError:
                pass
            else:
                raise AssertionError("Unsupported WAL version was admitted")
            connect.assert_not_called()
    assert database_files(invalid) == before
    fallback_file = directory / "fresh-legacy.sqlite3"
    with patch.object(sqlite3, "sqlite_version_info", (3, 51, 2)):
        fallback = state_module.InMemoryState(db_file=str(fallback_file))
        fallback.save_runtime_state()
        with fallback._connect_sqlite() as connection:
            assert connection.execute("PRAGMA journal_mode").fetchone()[0] == "delete"
            assert connection.execute("PRAGMA synchronous").fetchone()[0] >= 2
            assert connection.execute("PRAGMA foreign_keys").fetchone()[0] == 1
    renamed = []
    for path in list(directory.iterdir()):
        if path.is_file():
            destination = path.with_name("closed-" + path.name)
            path.rename(destination)
            renamed.append(destination.name)
    return {"passed": True, "sqlite": sqlite3.sqlite_version, "mode": mode,
            "synchronous": synchronous, "foreign_keys": 1, "crashes": crashes,
            "sqlite_backup_complete": True, "portable_delete_restore": True,
            "base_engine": legacy_result, "legacy_guard_fixture": "refused-before-connect",
            "fresh_legacy_fixture": "delete", "closed_handles_renamed": len(renamed),
            "boundary": "Actual State policy/crash/backup/current and available base DELETE restore. "
                        "Version/header simulations are fixture-only. No unsafe old-engine WAL open, "
                        "main-only WAL copy, universal timing or full native/hosted acceptance claim."}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="sqlite-commit-policy-evidence-") as fallback:
        evidence = args.evidence_dir or Path(fallback) / "evidence"
        evidence.mkdir(parents=True, exist_ok=False)
        with tempfile.TemporaryDirectory(prefix="sqlite-commit-policy-data-") as temporary:
            proof = check(Path(temporary), evidence)
        (evidence / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
        print(json.dumps(proof, indent=2))


if __name__ == "__main__":
    main()
