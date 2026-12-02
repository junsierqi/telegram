"""Exercise private conference ringing over owned authenticated TCP sessions."""
from __future__ import annotations

import json
import argparse
import os
import subprocess
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.state import InMemoryState


def verify(**storage) -> None:
    app = ServerApplication(**storage)
    app.auth_service.register(
        username="conference_guest", password="conference_guest_pw",
        display_name="Conference Guest", device_id="conference-guest-bootstrap",
    )
    now = [app.clock()]
    app.conference_service.invitations._clock = lambda: now[0]
    with patch("server.server.control_plane.ThreadedControlPlaneServer.service_actions", lambda _: None), \
            local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, \
            Peer(endpoint) as mirror, Peer(endpoint) as outsider:
        alice.login("alice")
        bob.login("bob")
        outsider.login("conference_guest")
        login = mirror.request(MessageType.LOGIN_REQUEST, {
            "username": "bob", "password": "bob_pw", "device_id": "connection-fixture-bob",
        })
        mirror.actor = login["payload"]["user_id"]
        mirror.credential = login["payload"]["session_id"]

        def request(peer, operation, expected, **payload):
            response = peer.request(MessageType(f"conference_{operation}_request"), payload)
            assert response["type"] == expected, response
            return response["payload"]

        def pending(peer=bob):
            return request(peer, "invitations", "conference_invitations")["invitations"]

        def create(**extra):
            return request(alice, "create", "conference_state", title="Invitation fixture",
                           invited_user_ids=[bob.actor], **extra)

        def status(invitation, peer=bob):
            return request(peer, "invitation_get", "conference_invitation",
                           invitation_id=invitation["invitation_id"])

        failed = request(alice, "create", "error", title="Invalid video selection",
                         invited_user_ids=[bob.actor], video_user_ids=[outsider.actor])
        assert failed["code"] == "invalid_registration_payload", failed
        assert not app.state.conferences and not pending()
        with patch.object(InMemoryState, "save_runtime_state", side_effect=OSError("owned save failure")):
            failed = request(alice, "create", "error", title="Failed durable create",
                             invited_user_ids=[bob.actor])
            assert failed["code"] == "unknown", failed
        assert not app.state.conferences and not pending()

        summary_room = request(alice, "create", "conference_state", title="Participant summary fixture",
                               invited_user_ids=[bob.actor, outsider.actor])
        summary, = pending()
        assert summary["other_participants"] == [
            {"user_id": alice.actor, "display_name": "Alice"},
            {"user_id": outsider.actor, "display_name": "Conference Guest"},
        ]
        outsider_summary, = pending(outsider)
        assert outsider_summary["other_participants"] == [
            {"user_id": alice.actor, "display_name": "Alice"},
            {"user_id": bob.actor, "display_name": "Bob"},
        ]
        assert len(summary_room["participants"]) == 1, "Reading summary joined the receiver"
        assert all(set(participant) == {"user_id", "display_name"}
                   for participant in summary["other_participants"])
        request(alice, "end", "conference_state", conference_id=summary_room["conference_id"],
                revision=summary_room["revision"])
        assert not pending() and not pending(outsider)

        room = create(video_user_ids=[bob.actor])
        invitation, = pending()
        assert invitation["video"] and invitation["state"] == "ringing"
        assert room["pending_invited_user_ids"] == [bob.actor]
        assert [member["user_id"] for member in room["participants"]] == [alice.actor]
        assert pending(mirror)[0]["invitation_id"] == invitation["invitation_id"]
        assert not pending(outsider)
        restarted = ServerApplication(**storage)
        assert room["conference_id"] in restarted.state.conferences
        assert not restarted.state.conference_invitations and not restarted.state.conference_rooms
        for operation in ("invitation_get", "invitation_accept", "invitation_decline"):
            denied = request(outsider, operation, "error", invitation_id=invitation["invitation_id"])
            assert denied["code"] == "call_participant_denied", denied
        joined = request(bob, "invitation_accept", "conference_state",
                         invitation_id=invitation["invitation_id"])
        assert len(joined["participants"]) == 2 and not joined["pending_invited_user_ids"]
        assert status(invitation)["accepted_here"]
        assert not status(invitation, mirror)["accepted_here"]
        accepted = [event["payload"] for event in mirror.pending
                    if event["type"] == "conference_invitation" and event["payload"]["state"] == "accepted"]
        assert accepted and not any(event["accepted_here"] for event in accepted)
        denied = request(mirror, "invitation_accept", "error", invitation_id=invitation["invitation_id"])
        assert denied["code"] == "call_not_ringing", denied
        request(bob, "invitation_accept", "conference_state", invitation_id=invitation["invitation_id"])
        assert not pending()

        for reason in ("declined", "busy"):
            create()
            invitation, = pending()
            declined = request(bob, "invitation_decline", "conference_invitation",
                               invitation_id=invitation["invitation_id"], reason=reason)
            assert declined["state"] == "declined" and declined["detail"] == reason
            assert not pending()

        room = create()
        invitation, = pending()
        request(alice, "end", "conference_state", conference_id=room["conference_id"],
                revision=room["revision"])
        assert status(invitation)["state"] == "canceled"
        create()
        invitation, = pending()
        now[0] += 46
        app.expire_ringing_calls()
        assert status(invitation)["state"] == "missed" and not pending()

        room = create()
        invitation, = pending()
        request(alice, "leave", "conference_state", conference_id=room["conference_id"])
        app.expire_ringing_calls()
        assert status(invitation)["state"] == "canceled"

        room = create()
        invitation, = pending()
        with app.state.calls_lock:
            session = app.state.sessions.pop(alice.credential)
            app.expire_ringing_calls()
            app.state.sessions[alice.credential] = session
        assert status(invitation)["state"] == "canceled"

        room = create()
        invitation, = pending()
        blocked = bob.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": alice.actor})
        assert blocked["type"] == "block_user_ack", blocked
        app.expire_ringing_calls()
        assert status(invitation)["state"] == "canceled"
        unblocked = bob.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": alice.actor})
        assert unblocked["type"] == "block_user_ack", unblocked

        room = create()
        invitation, = pending()
        request(bob, "join", "conference_state", conference_id=room["conference_id"])
        assert status(invitation)["state"] == "accepted"
        for peer in (alice, bob, mirror):
            for event in peer.pending:
                if event["type"] == "conference_invitation":
                    wire = json.dumps(event["payload"])
                    assert alice.credential not in wire and bob.credential not in wire
                    assert "session_id" not in wire and "link_token" not in wire

        create()
        invitation, = pending()
        original_save = InMemoryState.save_runtime_state

        def fail_removal(state):
            if alice.actor not in state.users:
                raise OSError("owned staged deletion failure")
            return original_save(state)

        with patch.object(InMemoryState, "save_runtime_state", fail_removal):
            failed = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
            assert failed["type"] == "error", failed
        assert status(invitation)["state"] == "ringing"
        bob.pending.clear()
        deleted = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
        assert deleted["type"] == "account_delete_response", deleted
        assert "canceled_conference_invitations" not in deleted["payload"]
        assert not pending() and not app.state.conference_invitations
        assert any(event["type"] == "conference_invitation"
                   and event["payload"]["invitation_id"] == invitation["invitation_id"]
                   and event["payload"]["detail"] == "participant_account_removed" for event in bob.pending)
    restarted = ServerApplication(**storage)
    assert not restarted.state.conference_invitations
    print("[ok] conference ringing, exact-session acceptance, decline, timeout and deletion rollback")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY"))
    args = parser.parse_args()
    with TemporaryDirectory(prefix="conference-invitations-") as directory:
        verify(state_file=str(Path(directory) / "state.json"))
        verify(db_file=str(Path(directory) / "state.sqlite"))
        if args.binary:
            app = ServerApplication(db_file=str(Path(directory) / "core.sqlite"))
            with local_server(app) as endpoint:
                subprocess.run([str(args.binary.resolve()), "--conference-invitations", str(endpoint[1])],
                               check=True, timeout=60)
