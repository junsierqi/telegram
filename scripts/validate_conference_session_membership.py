"""Verify exact-login conference membership and existing-member recovery."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as owner_mirror, \
            Peer(endpoint) as bob, Peer(endpoint) as guest_mirror:
        alice.login("alice")
        owner_mirror.login("alice")
        bob.login("bob")
        guest_mirror.login("bob")

        def request(peer, operation, **payload):
            return peer.request(MessageType("conference_" + operation + "_request"), payload)

        def state(peer, operation, **payload):
            response = request(peer, operation, **payload)
            assert response["type"] == "conference_state", response
            assert type(response["payload"]["member_here"]) is bool
            encoded = json.dumps(response["payload"])
            assert all(other.credential not in encoded for other in (alice, bob, owner_mirror, guest_mirror))
            return response["payload"]

        def membership(peer, conference_id):
            response = request(peer, "membership", conference_id=conference_id)
            assert response["type"] == "conference_membership", response
            assert set(response["payload"]) == {"conference_id", "member_here"}
            assert response["payload"]["conference_id"] == conference_id
            return response["payload"]["member_here"]

        assert not membership(bob, "conference_unknown")
        for invalid in ([], "", "x" * 129):
            response = request(bob, "membership", conference_id=invalid)
            assert response["type"] == "error" and response["payload"]["code"] == "invalid_input_payload"
        room = state(alice, "create", title="Session membership fixture", invited_user_ids=[])
        identity = {"conference_id": room["conference_id"]}
        token = room["link_token"]
        assert room["member_here"] and not state(owner_mirror, "get", **identity)["member_here"]
        joined = state(bob, "join", **identity, link_token=token)
        assert joined["member_here"] and not state(guest_mirror, "get", **identity)["member_here"]
        assert membership(alice, room["conference_id"]) and membership(bob, room["conference_id"])
        assert not membership(owner_mirror, room["conference_id"])
        assert not membership(guest_mirror, room["conference_id"])
        deadline = app.state.conference_rooms[room["conference_id"]].member_deadlines_ms[bob.actor]
        clock = app.conference_service._membership_clock
        with patch.object(app.conference_service, "_membership_clock", lambda: clock() + 1):
            assert membership(bob, room["conference_id"])
        assert app.state.conference_rooms[room["conference_id"]].member_deadlines_ms[bob.actor] == deadline

        revoked = state(alice, "revoke_link", **identity, revision=room["revision"])
        assert revoked["member_here"] and not revoked["link_available"]
        recovered = state(bob, "join", **identity, link_token=token)
        assert recovered["member_here"] and len(recovered["participants"]) == 2
        denied = request(guest_mirror, "join", **identity, link_token=token)
        assert denied["type"] == "error" and denied["payload"]["code"] == "call_participant_denied"
        assert not state(bob, "leave", **identity)["member_here"]
        assert not membership(bob, room["conference_id"])
        denied = request(bob, "join", **identity, link_token=token)
        assert denied["type"] == "error" and denied["payload"]["code"] == "call_participant_denied"
        rotated = state(alice, "rotate_link", **identity, revision=revoked["revision"])
        assert state(guest_mirror, "join", **identity, link_token=rotated["link_token"])["member_here"]
        assert not state(bob, "get", **identity)["member_here"]
        denied = request(bob, "leave", **identity)
        assert denied["type"] == "error" and denied["payload"]["code"] == "call_participant_denied"
        for peer in (owner_mirror, bob):
            updates = [event["payload"] for event in peer.pending if event["type"] == "conference_state"]
            assert updates and not updates[-1]["member_here"]
            if peer is owner_mirror:
                assert not any(event["member_here"] for event in updates)
        final_revision = state(alice, "revoke_link", **identity, revision=rotated["revision"])["revision"]
        clock = app.conference_service._membership_clock
        with patch.object(app.conference_service, "_membership_clock", lambda: clock() + 46):
            assert not membership(guest_mirror, room["conference_id"])
            denied = request(guest_mirror, "join", **identity, link_token="")
            assert denied["type"] == "error" and denied["payload"]["code"] == "call_participant_denied"
        ended = state(alice, "end", **identity, revision=final_revision)
        assert ended["ended"] and not ended["member_here"]
        assert not membership(alice, room["conference_id"])
        assert not state(owner_mirror, "get", **identity)["member_here"]
    restored = ServerApplication(**storage)
    assert not restored.state.conference_rooms
    print("[ok] exact-login conference membership, personalized pushes and revoked-link member recovery")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY"))
    args = parser.parse_args()
    with TemporaryDirectory(prefix="conference-session-") as directory:
        verify(db_file=str(Path(directory) / "state.sqlite"))
        verify(state_file=str(Path(directory) / "state.json"))
        if args.binary:
            app = ServerApplication(db_file=str(Path(directory) / "core.sqlite"))
            with local_server(app) as endpoint:
                subprocess.run([str(args.binary.resolve()), "--conference-session-membership", str(endpoint[1])],
                               check=True, timeout=60)
