"""Verify pending conference replacement through the Qt-free core and real TCP."""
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
from scripts.call_transport_fixture import drop_first_conference_decline_reply
from scripts.validate_connection_resume import local_server
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import ErrorCode, ServiceError


def verify(binary: Path, **storage) -> None:
    app = ServerApplication(**storage)
    invitations = app.conference_service.invitations
    decline = invitations.decline
    failures = []
    dropped = []
    initialize = ThreadedControlPlaneServer.__init__

    def serve(server, *args, **kwargs):
        initialize(server, *args, **kwargs)
        dropped.append(drop_first_conference_decline_reply(server, actor_user_id="u_alice"))

    def decline_once(actor, session_id, invitation_id, reason):
        if actor == "u_alice" and not failures:
            failures.append(invitation_id)
            raise ServiceError(ErrorCode.UNKNOWN, "Could not decline the current call. Try again.")
        return decline(actor, session_id, invitation_id, reason)

    invitations.decline = decline_once
    with ExitStack() as cleanup:
        cleanup.enter_context(patch.object(ThreadedControlPlaneServer, "__init__", serve))
        endpoint = cleanup.enter_context(local_server(app))
        subprocess.run([str(binary.resolve()), "--conference-invitation-replacement", str(endpoint[1])],
                       check=True, timeout=60)
    assert dropped and failures == dropped[0] and len(failures) == 1
    assert not app.state.conference_rooms
    assert len(app.state.conferences) == 3
    assert all(record.ended for record in app.state.conferences.values())
    restored = ServerApplication(**storage)
    assert not restored.state.conference_rooms
    assert all(record.ended for record in restored.state.conferences.values())


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY"))
    args = parser.parse_args()
    if args.binary:
        with TemporaryDirectory(prefix="conference-invitation-replacement-") as directory:
            verify(args.binary, db_file=str(Path(directory) / "service.sqlite"))
            verify(args.binary, state_file=str(Path(directory) / "service.json"))
    else:
        print("[skip] conference invitation replacement requires a built core_service_chain_test")
