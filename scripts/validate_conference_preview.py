"""Validate invitation summaries without joining or disclosing live credentials."""
from __future__ import annotations

from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage) -> None:
    app = ServerApplication(**storage)

    def request(peer, operation, **payload):
        response = peer.request(MessageType(f"conference_{operation}_request"), payload)
        expected = "conference_preview" if operation == "preview" else "conference_state"
        assert response["type"] == expected, response
        return response["payload"]

    def denied(peer, operation, code, **payload):
        response = peer.request(MessageType(f"conference_{operation}_request"), payload)
        assert response["type"] == "error" and response["payload"]["code"] == code, response

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        invitation = request(alice, "create", title="Invitation summary", invited_user_ids=[],
                             join_creator=False)
        target = {"conference_id": invitation["conference_id"]}
        token = invitation["link_token"]
        for invalid in ("", "wrong", None, False, [], "x" * 129):
            denied(bob, "preview", "call_participant_denied", **target, link_token=invalid)
        expected = {
            "conference_id": target["conference_id"], "title": "Invitation summary",
            "owner_user_id": alice.actor, "owner_display_name": app.state.users[alice.actor].display_name,
            "participant_count": 0, "media_available": False,
            "participants": [],
        }
        # Preview neither writes durable state nor allocates an empty live room.
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("preview must not write")):
            assert request(bob, "preview", **target, link_token=token) == expected
            assert request(alice, "preview", **target) == expected
        assert not app.state.conference_rooms and not app.state.conference_media_routes
        denied(bob, "get", "call_participant_denied", **target)
        denied(bob, "rendezvous", "call_participant_denied", **target)
        request(alice, "join", **target)
        expected["participant_count"] = 1
        expected["participants"] = [{"user_id": alice.actor, "display_name": expected["owner_display_name"]}]
        assert request(bob, "preview", **target, link_token=token) == expected
        assert list(app.state.conference_rooms[target["conference_id"]].members) == [alice.actor]
        alice.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": bob.actor})
        denied(bob, "preview", "blocked_by_recipient", **target, link_token=token)
        alice.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": bob.actor})
        bob.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": alice.actor})
        denied(bob, "preview", "blocked_by_recipient", **target, link_token=token)
        bob.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": alice.actor})
        rotated = request(alice, "rotate_link", **target, revision=1)
        denied(bob, "preview", "call_participant_denied", **target, link_token=token)
        token = rotated["link_token"]
        assert request(bob, "preview", **target, link_token=token) == expected
        assert not any(event["type"] == "conference_state" for event in bob.pending)
    restarted = ServerApplication(**storage)
    with local_server(restarted) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        expected["participant_count"] = 0
        expected["participants"] = []
        assert bob.request(MessageType.CONFERENCE_PREVIEW_REQUEST, {
            **target, "link_token": token,
        })["payload"] == expected
        assert not restarted.state.conference_rooms
        ended = alice.request(MessageType.CONFERENCE_END_REQUEST, {**target, "revision": 2})
        assert ended["type"] == "conference_state" and ended["payload"]["ended"]
        denied(alice, "preview", "call_already_terminal", **target)
        denied(bob, "preview", "call_participant_denied", **target, link_token=token)


if __name__ == "__main__":
    with TemporaryDirectory(prefix="conference-preview-") as directory:
        verify(state_file=str(Path(directory) / "calls.json"))
        verify(db_file=str(Path(directory) / "calls.sqlite"))
    print("[ok] conference preview consent, minimal data, blocks, token rotation and durable restart")
