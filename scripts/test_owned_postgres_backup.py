"""Ownership and failure contracts for the destructive backup fixture wrapper."""
from __future__ import annotations

import contextlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts import _sweep_validators as sweep
from scripts import validate_owned_postgres_backup as owned


DSN = "postgresql://fixture:private_fixture_password@127.0.0.1:5432/owned_parent"
SUCCESS = "[ok ] backup_restore_round_trip\npassed 1/1\n"


class FakeConnection:
    def __init__(self, *, fail_create=False, replaced=False):
        self.fail_create = fail_create
        self.replaced = replaced
        self.queries = []
        self.oid_reads = 0
        self.row = None
        self.closed = False

    def execute(self, query, parameters=None):
        text = query if isinstance(query, str) else query.as_string()
        self.queries.append((text, parameters))
        if text.startswith("SELECT current_database()"):
            self.row = ("owned_parent", "fixture", 160016)
        elif text.startswith("CREATE DATABASE"):
            if self.fail_create:
                raise RuntimeError("owned create rejected")
        elif text.startswith("SELECT oid"):
            self.oid_reads += 1
            self.row = (102 if self.replaced and self.oid_reads > 1 else 101,)
        return self

    def fetchone(self):
        return self.row

    def close(self):
        self.closed = True


class OwnedBackupTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="owned-backup-contract-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)

    def run_fixture(self, connection, *, exit_code=0, output=SUCCESS):
        captured = {}

        def runner(command, **arguments):
            captured.update(command=command, arguments=arguments)
            return subprocess.CompletedProcess(command, exit_code, output, "")

        result = owned.verify_owned_backup(
            DSN, self.root / "evidence", owned_instance=True,
            connector=lambda *args, **kwargs: connection, runner=runner,
        )
        return result, captured

    def test_opt_in_precedes_driver_or_connection(self):
        with self.assertRaises(ValueError):
            owned.verify_owned_backup(DSN, self.root / "evidence", owned_instance=False)
        self.assertFalse((self.root / "evidence").exists())

    def test_cli_has_no_default_database(self):
        environment = {key: value for key, value in os.environ.items() if key != owned.DSN_ENV}
        result = subprocess.run(
            [sys.executable, str(Path(owned.__file__)), "--owned-instance", "--evidence-dir", str(self.root / "evidence")],
            env=environment, capture_output=True, text=True, check=False, timeout=15,
        )
        self.assertEqual(result.returncode, 2)
        self.assertIn("must explicitly name", result.stderr)
        self.assertFalse((self.root / "evidence").exists())

    def test_nonloopback_and_partial_targets_are_rejected(self):
        for dsn in (DSN.replace("127.0.0.1", "192.0.2.1"),
                    "host=127.0.0.1 dbname=owned_parent user=fixture"):
            with self.subTest(target=dsn.split("@")[-1]), self.assertRaises(ValueError):
                owned.target_parameters(dsn)

    def test_fresh_child_target_and_cleanup_are_not_physical_proof(self):
        from psycopg.conninfo import conninfo_to_dict

        connection = FakeConnection()
        result, captured = self.run_fixture(connection)
        self.assertTrue(result["passed"])
        self.assertTrue(result["injected_fixture"])
        self.assertFalse(result["physical_postgresql"])
        self.assertTrue(connection.closed)
        child = conninfo_to_dict(captured["arguments"]["env"][owned.DSN_ENV])
        self.assertTrue(child["dbname"].startswith(owned.DATABASE_PREFIX))
        self.assertNotEqual(child["dbname"], "owned_parent")
        self.assertEqual(result["created_database"], child["dbname"])
        self.assertEqual(result["created_oid"], 101)
        self.assertEqual(captured["arguments"]["timeout"], 120)
        self.assertTrue(any(query.startswith("DROP DATABASE") for query, _ in connection.queries))
        self.assertFalse(any("DROP DATABASE \"owned_parent\"" in query for query, _ in connection.queries))

    def test_failed_child_remains_failure_but_owned_database_is_cleaned(self):
        connection = FakeConnection()
        result, _ = self.run_fixture(connection, exit_code=7, output="fixture failure")
        self.assertFalse(result["passed"])
        self.assertEqual(result["child_exit"], 7)
        self.assertTrue(result["dropped"])

    def test_failed_create_cannot_drop_any_database(self):
        connection = FakeConnection(fail_create=True)
        result, _ = self.run_fixture(connection)
        self.assertFalse(result["passed"])
        self.assertFalse(result["created"])
        self.assertFalse(result["dropped"])
        self.assertFalse(any(query.startswith("DROP DATABASE") for query, _ in connection.queries))

    def test_changed_identity_refuses_drop(self):
        connection = FakeConnection(replaced=True)
        result, _ = self.run_fixture(connection)
        self.assertFalse(result["passed"])
        self.assertFalse(result["dropped"])
        self.assertTrue(any("identity changed" in error for error in result["errors"]))
        self.assertFalse(any(query.startswith("DROP DATABASE") for query, _ in connection.queries))

    def test_zero_without_original_marker_is_rejected(self):
        result, _ = self.run_fixture(FakeConnection(), output="unrelated success")
        self.assertFalse(result["passed"])
        self.assertEqual(result["child_exit"], 0)
        self.assertFalse(result["original_success_marker"])

    def test_private_connection_values_and_sessions_are_redacted(self):
        result, _ = self.run_fixture(
            FakeConnection(), output=SUCCESS + DSN + " private_fixture_password sess_private_value"
        )
        self.assertTrue(result["passed"])
        output = (self.root / "evidence/original-backup.log").read_text()
        self.assertNotIn(DSN, output)
        self.assertNotIn("private_fixture_password", output)
        self.assertNotIn("sess_private_value", output)

    def test_generic_sweep_never_implicitly_enters_the_owned_database(self):
        (self.root / "empty-build").mkdir()
        plan = self.root / "plan.json"
        with contextlib.redirect_stdout(io.StringIO()):
            result = sweep.main([
                "--only", "validate_owned_postgres_backup.py", "--build-dir", str(self.root / "empty-build"),
                "--evidence-root", str(self.root / "uncreated-evidence"), "--plan-json", str(plan),
            ])
        self.assertEqual(result, 0)
        rows = json.loads(plan.read_text())
        self.assertEqual(len(rows), 1)
        self.assertIn("SKIP_EXTERNAL", rows[0]["skip"])
        self.assertFalse((self.root / "uncreated-evidence").exists())

    def test_oversized_output_cannot_be_an_unbounded_success(self):
        result, _ = self.run_fixture(
            FakeConnection(), output=SUCCESS + "x" * owned.MAX_OUTPUT_CHARACTERS
        )
        self.assertFalse(result["passed"])
        self.assertTrue(result["output_truncated"])
        self.assertLessEqual(
            len((self.root / "evidence/original-backup.log").read_text()), owned.MAX_OUTPUT_CHARACTERS
        )


if __name__ == "__main__":
    unittest.main()
