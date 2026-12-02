"""Exercise conference control over real TCP with JSON/SQLite/PostgreSQL storage."""
from __future__ import annotations

import json
import sys
from dataclasses import asdict
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage) -> None:
    app = ServerApplication(**storage)
    app.auth_service.register(
        username="conference_guest", password="conference_guest_pw",
        display_name="Conference Guest", device_id="conference-guest-bootstrap",
    )

    def request(peer, operation, **payload):
        response = peer.request(MessageType(f"conference_{operation}_request"), payload)
        assert response["type"] == "conference_state", response
        assert response["payload"]["media_available"] is False
        return response["payload"]

    def denied(peer, operation, code, **payload):
        response = peer.request(MessageType(f"conference_{operation}_request"), payload)
        assert response["type"] == "error" and response["payload"]["code"] == code, response

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, \
            Peer(endpoint) as guest, Peer(endpoint) as second:
        alice.login("alice")
        bob.login("bob")
        guest.login("conference_guest")
        reply = second.request(MessageType.LOGIN_REQUEST, {
            "username": "bob", "password": "bob_pw", "device_id": "conference-bob-second",
        })
        second.credential = reply["payload"]["session_id"]
        second.actor = reply["payload"]["user_id"]
        create = {"title": "Team call", "invited_user_ids": [bob.actor]}
        for malformed in (None, "bob", [bob.actor, bob.actor], [alice.actor], [None], [False]):
            denied(alice, "create", "invalid_registration_payload", **{**create, "invited_user_ids": malformed})
        denied(alice, "create", "unknown_user", **{**create, "invited_user_ids": ["missing"]})
        for title in (False, "x" * 129, "control\n"):
            denied(alice, "create", "invalid_registration_payload", **{**create, "title": title})
        denied(alice, "create", "invalid_registration_payload", **create, join_creator="false")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned create failure")):
            denied(alice, "create", "unknown", **create)
        assert not app.state.conferences and not app.state.conference_rooms
        room = request(alice, "create", **create)
        conference_id, token = room["conference_id"], room["link_token"]
        target = {"conference_id": conference_id}
        assert len(token) >= 43 and room["participants"][0]["user_id"] == alice.actor
        assert token not in json.dumps(asdict(app.state.conferences[conference_id]))
        export = alice.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})
        assert export["type"] == "account_export_response", export
        exported = export["payload"]["conferences"]
        assert len(exported) == 1 and exported[0]["conference_id"] == conference_id
        assert "link_hash" not in exported[0] and token not in json.dumps(exported)
        view = request(bob, "get", **target)
        assert "link_token" not in view
        assert any(event["type"] == "conference_state" and "link_token" not in event["payload"]
                   for event in bob.pending)
        denied(guest, "get", "call_participant_denied", **target)
        denied(guest, "join", "call_participant_denied", **target, link_token="wrong")
        denied(guest, "join", "call_participant_denied", **target, link_token=None)
        room = request(bob, "join", **target)
        assert len(room["participants"]) == 2
        assert request(bob, "join", **target) == room
        bob.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": guest.actor})
        denied(guest, "join", "blocked_by_recipient", **target, link_token=token)
        bob.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": guest.actor})
        denied(second, "join", "call_participant_denied", **target)
        denied(second, "leave", "call_participant_denied", **target)
        room = request(guest, "join", **target, link_token=token)
        assert {member["user_id"] for member in room["participants"]} == {
            alice.actor, bob.actor, guest.actor,
        }
        denied(bob, "end", "call_participant_denied", **target, revision=1)
        denied(alice, "revoke_link", "invalid_registration_payload", **target, revision=True)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned revoke failure")):
            denied(alice, "revoke_link", "unknown", **target, revision=1)
        assert request(alice, "get", **target)["link_available"]
        request(guest, "leave", **target)
        room = request(alice, "revoke_link", **target, revision=1)
        assert not room["link_available"] and room["revision"] == 2
        denied(guest, "join", "call_participant_denied", **target, link_token=token)
        denied(alice, "end", "invalid_registration_payload", **target, revision=1)
        request(bob, "leave", **target)
        request(second, "join", **target)
        # Revoking the exact device session removes live membership, even if
        # the same account remains logged in on another device.
        app.presence_service.revoke_device(bob.actor, bob.credential, "conference-bob-second")
        assert all(member["user_id"] != bob.actor for member in request(alice, "get", **target)["participants"])
        request(bob, "join", **target)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned end failure")):
            denied(alice, "end", "unknown", **target, revision=2)
        assert len(request(alice, "get", **target)["participants"]) == 2
        # Keep a second usable link to verify restart independently of revocation.
        active = request(alice, "create", title="Restart call", invited_user_ids=[], join_creator=False)
        assert active["participants"] == []
        active_target = {"conference_id": active["conference_id"]}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned rotation failure")):
            denied(alice, "rotate_link", "unknown", **active_target, revision=1)
        rotated = request(alice, "rotate_link", **active_target, revision=1)
        assert rotated["revision"] == 2 and rotated["link_token"] != active["link_token"]
        denied(guest, "join", "call_participant_denied", **active_target, link_token=active["link_token"])
        denied(bob, "rotate_link", "call_participant_denied", **active_target, revision=2)
        active = rotated
        alice.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": guest.actor})
        denied(guest, "join", "blocked_by_recipient", conference_id=active["conference_id"],
               link_token=active["link_token"])
        alice.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": guest.actor})
        bob.request(MessageType.CALL_PRIVACY_UPDATE_REQUEST, {"audience": "nobody", "revision": 0})
        denied(alice, "create", "calls_restricted", **create)
        ended = request(alice, "end", **target, revision=2)
        assert ended["ended"] and ended["participants"] == [] and ended["revision"] == 3
        denied(bob, "join", "call_already_terminal", **target)

    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as guest:
        alice.login("alice")
        bob.login("bob")
        guest.login("conference_guest")
        ended = request(alice, "get", **target)
        assert ended["ended"] and ended["revision"] == 3
        active_target = {"conference_id": active["conference_id"]}
        assert request(alice, "get", **active_target)["participants"] == []
        assert request(guest, "join", **active_target, link_token=active["link_token"])["participants"]
        # Account deletion rolls back conference metadata and live membership
        # when storage fails, and removes owned invitations on successful retry.
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned delete failure")):
            failure = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
            assert failure["type"] == "error", failure
        assert request(guest, "get", **active_target)["participants"]
        success = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
        assert success["type"] == "account_delete_response", success
        denied(guest, "get", "unknown_call", **active_target)
        assert not app.state.conferences and not app.state.conference_rooms
    restarted = ServerApplication(**storage)
    assert not restarted.state.conferences


if __name__ == "__main__":
    with TemporaryDirectory(prefix="conference-control-") as directory:
        verify(state_file=str(Path(directory) / "calls.json"))
        verify(db_file=str(Path(directory) / "calls.sqlite"))
    print("[ok] conference ACLs, invitations, device binding, rollback, JSON/SQLite restart and deletion")
