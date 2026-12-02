"""Verify checked shared-core conference departure over owned real TCP services."""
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
from scripts.call_transport_fixture import drop_first_conference_departure_reply
from scripts.validate_connection_resume import local_server
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import ErrorCode, ServiceError


def verify(binary: Path, *, fail_leave: bool, **storage) -> None:
    app = ServerApplication(**storage)
    leave = app.conference_service.leave
    failures = []
    dropped = []
    initialize = ThreadedControlPlaneServer.__init__

    def serve(server, *args, **kwargs):
        initialize(server, *args, **kwargs)
        if not fail_leave:
            dropped.append(drop_first_conference_departure_reply(
                server, actor_user_id="u_bob", title="Conference replacement fixture"))

    def leave_once(actor, session_id, conference_id):
        if fail_leave and not failures and actor == "u_bob":
            failures.append(True)
            raise ServiceError(ErrorCode.UNKNOWN, "Could not leave the current call. Try again.")
        return leave(actor, session_id, conference_id)

    app.conference_service.leave = leave_once
    with ExitStack() as cleanup:
        cleanup.enter_context(patch.object(ThreadedControlPlaneServer, "__init__", serve))
        endpoint = cleanup.enter_context(local_server(app))
        mode = "--conference-replacement-failure" if fail_leave else "--conference-replacement"
        subprocess.run([str(binary.resolve()), mode, str(endpoint[1])], check=True, timeout=60)
    assert not app.state.conference_rooms
    assert len(app.state.conferences) == 1 and next(iter(app.state.conferences.values())).ended
    if fail_leave:
        assert failures == [True]
    else:
        assert dropped and len(dropped[0]) == 1
    restored = ServerApplication(**storage)
    assert not restored.state.conference_rooms and next(iter(restored.state.conferences.values())).ended


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY"))
    args = parser.parse_args()
    if args.binary:
        with TemporaryDirectory(prefix="conference-departure-") as directory:
            for fail_leave in (False, True):
                suffix = "failed" if fail_leave else "normal"
                verify(args.binary, fail_leave=fail_leave, db_file=str(Path(directory) / (suffix + ".sqlite")))
                verify(args.binary, fail_leave=fail_leave, state_file=str(Path(directory) / (suffix + ".json")))
    else:
        print("[skip] checked conference departure requires a built core_service_chain_test")
