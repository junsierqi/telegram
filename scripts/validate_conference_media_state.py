"""Check session-scoped conference media preferences over the real control plane."""
from __future__ import annotations

import argparse
from contextlib import ExitStack
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server
from scripts.call_transport_fixture import drop_first_conference_media_state_reply
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType


def verify(**storage) -> None:
    app = ServerApplication(call_relay_endpoint="127.0.0.1:1", **storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as owner_mirror, \
            Peer(endpoint) as bob, Peer(endpoint) as bob_mirror:
        for peer, name in ((alice, "alice"), (owner_mirror, "alice"), (bob, "bob"), (bob_mirror, "bob")):
            peer.login(name)

        def request(peer, operation, **payload):
            return peer.request(MessageType("conference_" + operation + "_request"), payload)

        def state(peer, operation, **payload):
            response = request(peer, operation, **payload)
            assert response["type"] == "conference_state", (
                response["type"], response.get("payload", {}).get("code")
            )
            assert response["payload"]["media_state_supported"] is True
            return response["payload"]

        def member(snapshot, user):
            return next(row for row in snapshot["participants"] if row["user_id"] == user)

        room = state(alice, "create", title="Ordered media state", invited_user_ids=[bob.actor])
        identity = {"conference_id": room["conference_id"]}
        state(bob, "join", **identity)
        initial = member(room, alice.actor)
        assert not initial["media_state_known"] and initial["media_sequence"] == 0
        route = request(alice, "rendezvous", **identity)["payload"]

        for peer in (owner_mirror, bob_mirror):
            denied = request(
                peer, "media_state", **identity,
                media_sequence=1, muted=True, camera_enabled=False,
            )
            assert denied["type"] == "error" and denied["payload"]["code"] == "call_participant_denied"
        for sequence in (None, True, 0, -1, 1.5, "1", [], 1 << 53):
            invalid = request(
                alice, "media_state", **identity,
                media_sequence=sequence, muted=True, camera_enabled=False,
            )
            assert invalid["type"] == "error" and invalid["payload"]["code"] == "invalid_input_payload"
        for muted, camera in ((None, False), (1, False), ("true", False), (False, None), (False, 1)):
            invalid = request(
                alice, "media_state", **identity,
                media_sequence=1, muted=muted, camera_enabled=camera,
            )
            assert invalid["type"] == "error" and invalid["payload"]["code"] == "invalid_input_payload"

        first = state(alice, "media_state", **identity, media_sequence=1, muted=True, camera_enabled=False)
        assert member(first, alice.actor)["muted"] and member(first, alice.actor)["media_state_known"]
        replay = state(
            alice, "media_state", **identity, media_sequence=1, muted=True, camera_enabled=False,
        )
        assert replay == first
        second = state(alice, "media_state", **identity, media_sequence=2, muted=False, camera_enabled=True)
        for sequence in (1, 2):
            stale = request(
                alice, "media_state", **identity,
                media_sequence=sequence, muted=True, camera_enabled=False,
            )
            assert stale["type"] == "error" and stale["payload"]["code"] == "invalid_input_payload"
        readback = state(bob, "get", **identity)
        active = member(readback, alice.actor)
        assert active["media_sequence"] == 2 and not active["muted"] and active["camera_enabled"]
        assert readback["revision"] == room["revision"]
        assert request(alice, "rendezvous", **identity)["payload"] == route
        encoded = json.dumps(readback)
        assert all(peer.credential not in encoded for peer in (alice, bob, owner_mirror, bob_mirror))

        state(bob, "media_state", **identity, media_sequence=9, muted=True, camera_enabled=True)
        state(bob, "leave", **identity)
        rejoined = state(bob_mirror, "join", **identity)
        assert not member(rejoined, bob.actor)["media_state_known"]
        assert member(rejoined, bob.actor)["media_sequence"] == 0
        denied = request(bob, "media_state", **identity, media_sequence=10, muted=False, camera_enabled=False)
        assert denied["type"] == "error" and denied["payload"]["code"] == "call_participant_denied"
        state(bob_mirror, "media_state", **identity, media_sequence=1, muted=False, camera_enabled=False)
        state(alice, "end", **identity, revision=room["revision"])
        live = state(alice, "create", title="Transient restart media state", invited_user_ids=[])
        state(alice, "media_state", conference_id=live["conference_id"], media_sequence=1,
              muted=True, camera_enabled=True)
        assert app.state.conference_rooms[live["conference_id"]].members[alice.actor].muted
    restored = ServerApplication(**storage)
    assert not restored.state.conference_rooms and not restored.state.conference_media_routes
    assert restored.state.conferences[room["conference_id"]].ended
    assert not restored.state.conferences[live["conference_id"]].ended
    print("[ok] ordered own-session media updates, replay, permission checks, "
          "stable routes and restart cleanup")


def verify_typed(binary: Path, **storage) -> None:
    app = ServerApplication(**storage)
    initialize = ThreadedControlPlaneServer.__init__
    dropped = []
    corrupted = []
    legacy = []
    dispatch = app.dispatch

    def serve(server, *args, **kwargs):
        initialize(server, *args, **kwargs)
        dropped.append(drop_first_conference_media_state_reply(server, title="Typed media state"))

    def corrupt_once(message, **kwargs):
        response = dispatch(message, **kwargs)
        body = response.get("payload", {})
        if (message.get("type") == "conference_get_request"
                and body.get("title") == "Typed media state"
                and message.get("actor_user_id") == "u_alice"):
            own = next((row for row in body.get("participants", ()) if row["user_id"] == "u_alice"), None)
            if own and own["media_sequence"] == 2:
                if not corrupted:
                    own["muted"] = "invalid"
                    corrupted.append(True)
                elif not legacy:
                    body.pop("media_state_supported")
                    for participant in body["participants"]:
                        for key in ("media_sequence", "media_state_known", "muted", "camera_enabled"):
                            participant.pop(key)
                    legacy.append(True)
        return response

    app.dispatch = corrupt_once
    with ExitStack() as cleanup:
        cleanup.enter_context(patch.object(ThreadedControlPlaneServer, "__init__", serve))
        endpoint = cleanup.enter_context(local_server(app))
        subprocess.run(
            [str(binary.resolve()), "--conference-media-state", str(endpoint[1])],
            check=True, timeout=60,
        )
    assert dropped and len(dropped[0]) == 1 and corrupted == [True] and legacy == [True]
    assert not app.state.conference_rooms


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY"))
    args = parser.parse_args()
    with TemporaryDirectory(prefix="conference-media-state-") as directory:
        verify(db_file=str(Path(directory) / "service.sqlite"))
        verify(state_file=str(Path(directory) / "service.json"))
        if args.binary:
            verify_typed(args.binary, db_file=str(Path(directory) / "typed.sqlite"))
            verify_typed(args.binary, state_file=str(Path(directory) / "typed.json"))
