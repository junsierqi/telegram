"""Run the existing backup check only in a fresh database on an opted-in owned instance."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time
from typing import Any, Callable
import uuid


ROOT = Path(__file__).resolve().parent.parent
DSN_ENV = "TELEGRAM_TEST_PG_DSN"
DATABASE_PREFIX = "telegram_backup_"
LOOPBACK_HOSTS = {"127.0.0.1", "::1", "localhost"}
MAX_OUTPUT_CHARACTERS = 1024 * 1024


def target_parameters(dsn: str) -> dict[str, str]:
    from psycopg.conninfo import conninfo_to_dict

    if not dsn:
        raise ValueError("An explicit owned PostgreSQL DSN is required")
    try:
        parameters = conninfo_to_dict(dsn)
    except Exception:
        raise ValueError("A valid explicit PostgreSQL connection string is required") from None
    if parameters.get("host") not in LOOPBACK_HOSTS:
        raise ValueError("The owned test instance must use an explicit loopback host")
    if parameters.get("hostaddr") and parameters["hostaddr"] not in LOOPBACK_HOSTS - {"localhost"}:
        raise ValueError("The owned test instance must use a loopback host address")
    if any(not parameters.get(key) for key in ("port", "dbname", "user")):
        raise ValueError("The owned test DSN must specify port, parent database and user")
    # Explicit addressing avoids inheriting an unrelated PGHOSTADDR from the caller.
    parameters["hostaddr"] = parameters.get("hostaddr") or (
        "::1" if parameters["host"] == "::1" else "127.0.0.1"
    )
    return parameters


def redact(text: str, private_values: list[str]) -> str:
    for value in sorted({value for value in private_values if value}, key=len, reverse=True):
        text = text.replace(value, "<credential>")
    return re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", text)


def verify_owned_backup(
    dsn: str,
    evidence: Path,
    *,
    owned_instance: bool,
    connector: Callable[..., Any] | None = None,
    runner: Callable[..., Any] | None = None,
) -> dict[str, Any]:
    if owned_instance is not True:
        raise ValueError("Explicit owned-instance opt-in is required")
    parameters = target_parameters(dsn)
    import psycopg
    from psycopg import sql
    from psycopg.conninfo import make_conninfo

    injected = connector is not None or runner is not None
    connect = connector or psycopg.connect
    run = runner or subprocess.run
    evidence.mkdir(parents=True, exist_ok=False)
    database = DATABASE_PREFIX + uuid.uuid4().hex
    assert database != parameters["dbname"]
    parent_dsn = make_conninfo(**parameters)
    child_dsn = make_conninfo(**{**parameters, "dbname": database})
    private_values = [dsn, parent_dsn, child_dsn, parameters.get("password", "")]
    connection = None
    created_oid = None
    created = False
    dropped = False
    child_started = False
    child_exit = None
    child_output = ""
    timed_out = False
    marker_present = False
    errors = []
    server = None
    started = time.monotonic()
    try:
        connection = connect(parent_dsn, autocommit=True, connect_timeout=10)
        row = connection.execute(
            "SELECT current_database(), current_user, current_setting('server_version_num')::integer"
        ).fetchone()
        server = {"database": row[0], "user": row[1], "version_num": row[2]}
        if row[0] != parameters["dbname"]:
            raise RuntimeError("Owned parent database identity did not match the explicit target")
        connection.execute(sql.SQL("CREATE DATABASE {} TEMPLATE template0").format(sql.Identifier(database)))
        created = True
        row = connection.execute("SELECT oid FROM pg_database WHERE datname = %s", (database,)).fetchone()
        if not row or not isinstance(row[0], int) or row[0] <= 0:
            raise RuntimeError("Created fixture database identity could not be captured")
        created_oid = row[0]
        environment = {
            key: value for key, value in os.environ.items()
            if not key.upper().startswith(("TELEGRAM_", "PG"))
        }
        environment.update({DSN_ENV: child_dsn, "PYTHONIOENCODING": "utf-8"})
        result = run(
            [sys.executable, str(ROOT / "scripts/validate_postgres_backup_restore.py")],
            cwd=ROOT, env=environment, capture_output=True, text=True, encoding="utf-8",
            errors="replace", timeout=120, check=False,
            creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
        )
        child_started = True
        child_exit = result.returncode
        child_output = result.stdout + result.stderr
        marker_present = "[ok ] backup_restore_round_trip" in child_output and "passed 1/1" in child_output
        if child_exit != 0 or not marker_present:
            errors.append("Original backup check did not complete with both its success marker and zero exit")
    except subprocess.TimeoutExpired as error:
        child_started = True
        timed_out = True
        values = (error.stdout, error.stderr)
        child_output = "".join(
            value.decode("utf-8", errors="replace") if isinstance(value, bytes) else value or ""
            for value in values
        )
        errors.append("Original owned backup check exceeded its 120-second fixture deadline")
    except Exception as error:
        errors.append(type(error).__name__ + ": " + str(error))
    finally:
        if connection is not None:
            try:
                if created_oid is not None:
                    row = connection.execute(
                        "SELECT oid FROM pg_database WHERE datname = %s", (database,)
                    ).fetchone()
                    if not row or row[0] != created_oid:
                        raise RuntimeError("Fixture database identity changed; refusing to drop it")
                    connection.execute(sql.SQL("DROP DATABASE {}").format(sql.Identifier(database)))
                    dropped = True
            except Exception as error:
                errors.append("Cleanup " + type(error).__name__ + ": " + str(error))
            finally:
                try:
                    connection.close()
                except Exception as error:
                    errors.append("Connection close " + type(error).__name__ + ": " + str(error))
    output = redact(child_output, private_values)
    output_truncated = len(output) > MAX_OUTPUT_CHARACTERS
    if output_truncated:
        output = output[:MAX_OUTPUT_CHARACTERS]
        errors.append("Original backup output exceeded the bounded evidence limit")
    (evidence / "original-backup.log").write_text(output, encoding="utf-8", newline="\n")
    proof = {
        "passed": child_exit == 0 and marker_present and dropped and not errors,
        "physical_postgresql": not injected and child_started and server is not None,
        "injected_fixture": injected,
        "server": server,
        "parent_database": parameters["dbname"],
        "created_database": database,
        "created_oid": created_oid,
        "created": created,
        "dropped": dropped,
        "child_exit": child_exit,
        "child_started": child_started,
        "child_timeout_seconds": 120,
        "child_timed_out": timed_out,
        "original_success_marker": marker_present,
        "output_truncated": output_truncated,
        "errors": [redact(value, private_values) for value in errors],
        "seconds": time.monotonic() - started,
        "boundary": "Only the uniquely created database receives the unchanged legacy backup check. "
        "Parent identity is queried but its snapshot is never saved or pruned. Cleanup requires the "
        "captured created OID and never force-drops connections. Injected units are not physical acceptance.",
    }
    (evidence / "proof.json").write_text(
        json.dumps(proof, indent=2) + "\n", encoding="utf-8", newline="\n"
    )
    return proof


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--owned-instance", action="store_true", required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    dsn = os.environ.get(DSN_ENV, "")
    if not dsn:
        parser.error("TELEGRAM_TEST_PG_DSN must explicitly name an owned loopback test instance")
    try:
        proof = verify_owned_backup(dsn, args.evidence_dir, owned_instance=args.owned_instance)
    except ValueError as error:
        parser.error(str(error))
    if proof["passed"] and proof["physical_postgresql"]:
        print("[ok] original PostgreSQL backup/restore on fresh owned database; created identity cleaned")
        return 0
    print("[FAIL] owned PostgreSQL backup/restore; see redacted evidence")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
