"""Verify shared C++ call replacement against an owned durable TCP service."""
from __future__ import annotations

import argparse
from contextlib import ExitStack
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import local_server
from scripts.call_transport_fixture import drop_first_call_reply
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.app import ServerApplication
from server.server.state import InMemoryState


def verify(binary: Path, *, fail_storage: bool, **storage) -> None:
    app = ServerApplication(**storage)
    save = InMemoryState.save_runtime_state
    failures = []

    def save_runtime(state):
        if fail_storage and state.call_history:
            failures.append(True)
            raise OSError("owned call replacement persistence failure")
        return save(state)

    dropped = []
    original_init = ThreadedControlPlaneServer.__init__

    def initialize(server, *args, **kwargs):
        original_init(server, *args, **kwargs)
        if not fail_storage:
            dropped.append(drop_first_call_reply(server, state="canceled"))

    with ExitStack() as cleanup:
        cleanup.enter_context(patch.object(InMemoryState, "save_runtime_state", save_runtime))
        cleanup.enter_context(patch.object(ThreadedControlPlaneServer, "__init__", initialize))
        endpoint = cleanup.enter_context(local_server(app))
        mode = "--call-replacement-failure" if fail_storage else "--call-replacement"
        subprocess.run([str(binary.resolve()), mode, str(endpoint[1])], check=True, timeout=60)
    if fail_storage:
        assert failures and not app.state.call_history
        assert len(app.state.calls) == 1 and next(iter(app.state.calls.values())).state == "accepted"
    else:
        assert dropped and len(dropped[0]) == 1
        assert len(app.state.call_history) == 3
        restored = ServerApplication(**storage)
        assert len(restored.state.call_history) == 3


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY"))
    args = parser.parse_args()
    if args.binary:
        with TemporaryDirectory(prefix="call-replacement-") as directory:
            for fail_storage in (False, True):
                suffix = "failed" if fail_storage else "normal"
                verify(args.binary, fail_storage=fail_storage,
                       db_file=str(Path(directory) / (suffix + ".sqlite")))
                verify(args.binary, fail_storage=fail_storage,
                       state_file=str(Path(directory) / (suffix + ".json")))
    else:
        print("[skip] shared call replacement requires a built core_service_chain_test")
