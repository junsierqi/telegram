"""Run the portable account SDK regression against owned TCP and SQLite state."""

from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import local_server
from server.server.app import ServerApplication


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    args = parser.parse_args()
    binary = args.binary.resolve()
    if not binary.is_file():
        parser.error("--binary must name an existing account_session_test executable")

    with tempfile.TemporaryDirectory(prefix="account-session-sdk-") as directory:
        app = ServerApplication(db_file=str(Path(directory) / "service.sqlite"))
        with local_server(app) as endpoint:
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
    print("[ok] Portable account SDK with real owned TCP and temporary SQLite")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
