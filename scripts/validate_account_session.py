"""Run the portable account SDK regression against owned TCP and SQLite state."""

from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import local_server
from server.server.app import ServerApplication
from server.server.state import _ClosingConnection


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--schema-delay-ms", type=int, default=0,
                        help="Owned post-startup schema delay fixture; SDK timeout stays unchanged")
    args = parser.parse_args()
    binary = args.binary.resolve()
    if not binary.is_file():
        parser.error("--binary must name an existing account_session_test executable")
    if not 0 <= args.schema_delay_ms <= 10000:
        parser.error("--schema-delay-ms must be between 0 and 10000")

    schema_calls = []
    execute = _ClosingConnection.executescript

    def delayed_schema(connection, sql):
        schema_calls.append(1)
        time.sleep(args.schema_delay_ms / 1000)
        return execute(connection, sql)

    with tempfile.TemporaryDirectory(prefix="account-session-sdk-") as directory:
        app = ServerApplication(db_file=str(Path(directory) / "service.sqlite"))
        with patch.object(_ClosingConnection, "executescript", delayed_schema), local_server(app) as endpoint:
            try:
                result = subprocess.run(
                    [str(binary), endpoint[0], str(endpoint[1])],
                    cwd=ROOT, timeout=90, check=False,
                )
            except subprocess.TimeoutExpired:
                print("[FAIL] Account SDK regression exceeded its owned process deadline", file=sys.stderr)
                return 1
            except OSError:
                print("[FAIL] Account SDK regression executable could not start", file=sys.stderr)
                return 1
    if result.returncode:
        return result.returncode
    if schema_calls:
        print(f"[FAIL] Account requests repeated SQLite schema preparation {len(schema_calls)} times", file=sys.stderr)
        return 1
    print(f"[ok] Zero runtime schema scripts; owned schema delay fixture {args.schema_delay_ms}ms")
    print("[ok] Portable account SDK with real owned TCP and temporary SQLite")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
