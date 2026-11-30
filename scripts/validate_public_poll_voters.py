"""Check real TCP voter-list paging and poll privacy."""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.auth_service.register(username="outsider", password="outsider_pw",
                              display_name="Poll fixture outsider", device_id="outsider-register")
    voters = MessageType.POLL_VOTERS_REQUEST
    public = MessageType.POLL_CREATE_CONFIGURED_REQUEST
    add_option = MessageType.POLL_ADD_OPTION_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as outsider:
        alice.login("alice")
        bob.login("bob")
        outsider.login("outsider")
        group = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Public poll group", "participant_user_ids": ["u_bob"],
        })["payload"]["conversation_id"]
        create = {"conversation_id": group, "question": "Which days?", "options": ["Monday", "Tuesday"],
                  "multiple_choice": True}
        changes = {"conversation_id": group}
        anonymous = alice.request(MessageType.POLL_CREATE_REQUEST, create)["payload"]
        assert anonymous["poll"]["public_votes"] is False
        error(alice, voters, {**changes, "message_id": anonymous["message_id"], "option": 0},
              "conversation_permission_denied")
        error(alice, add_option, {**changes, "message_id": anonymous["message_id"], "text": "Wednesday"},
              "conversation_permission_denied")
        error(alice, public, {**create, "settings": {"open_answers": True}}, "invalid_input_payload")
        created = alice.request(public, {**create, "settings": {
            "public_votes": True, "open_answers": True, "shuffle_options": True,
        }})["payload"]
        assert created["poll"]["public_votes"] and "voters" not in created["poll"]
        assert created["poll"]["open_answers"] and created["poll"]["shuffle_options"] and created["poll"]["option_order"] is None
        changes["message_id"] = created["message_id"]
        member_order = bob.request(MessageType.POLL_GET_REQUEST, changes)["payload"]["poll"]["option_order"]
        assert sorted(member_order) == [0, 1]
        assert any(frame["type"] == "poll_updated" and frame["payload"]["message_id"] == created["message_id"]
                   and frame["payload"]["poll"]["option_order"] == member_order for frame in bob.pending)
        for account, picks in [(alice, [0, 1]), (bob, [0])]:
            assert account.request(MessageType.POLL_VOTE_REQUEST, {**changes, "option_indices": picks})["type"] != "error"
        request = {**changes, "option": 0, "limit": 1}
        first = alice.request(voters, request)["payload"]
        assert first["total"] == 2 and first["next_offset"] == 1 and first["voters"][0]["user_id"] == "u_alice"
        next_page = {**request, "offset": 1, "revision": first["revision"]}
        second = alice.request(voters, next_page)["payload"]
        assert second["next_offset"] == 0 and second["voters"][0]["user_id"] == "u_bob"
        assert second["voters"][0]["display_name"]
        error(outsider, voters, request, "conversation_access_denied")
        error(alice, voters, {**request, "option": 2}, "poll_invalid_option")
        error(alice, voters, {**request, "offset": 1}, "invalid_input_payload")
        assert bob.request(MessageType.POLL_VOTE_REQUEST, {**changes, "option_indices": [1]})["type"] != "error"
        error(alice, voters, next_page, "poll_voter_list_changed")
        addition = {**changes, "text": " Wednesday "}
        error(outsider, add_option, addition, "conversation_access_denied")
        error(bob, add_option, {**addition, "text": "monday"}, "poll_invalid_option")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            error(bob, add_option, addition, "unknown")
        assert len(alice.request(MessageType.POLL_GET_REQUEST, changes)["payload"]["poll"]["options"]) == 2
        expanded = bob.request(add_option, addition)["payload"]["poll"]
        assert [item["text"] for item in expanded["options"]] == ["Monday", "Tuesday", "Wednesday"]
        assert [item["vote_count"] for item in expanded["options"]] == [1, 2, 0]
        assert sorted(expanded["option_order"]) == [0, 1, 2]
        assert [index for index in expanded["option_order"] if index < 2] == member_order
        assert alice.request(MessageType.POLL_GET_REQUEST, changes)["payload"]["poll"]["my_choices"] == [0, 1]
        assert any(frame["type"] == "poll_updated" and len(frame["payload"]["poll"]["options"]) == 3 for frame in alice.pending)
        for index in range(9):
            assert bob.request(add_option, {**addition, "text": f"Extra {index}"})["type"] == "poll_updated"
        error(bob, add_option, {**addition, "text": "At capacity"}, "poll_invalid_option")
        assert alice.request(MessageType.POLL_CLOSE_REQUEST, changes)["type"] != "error"
        error(bob, add_option, addition, "poll_closed")

        hidden = alice.request(public, {**create, "settings": {
            "public_votes": True, "hide_results": True, "close_at_ms": (now + 3600) * 1000,
        }})["payload"]
        hidden_request = {"conversation_id": group, "message_id": hidden["message_id"], "option": 0}
        assert bob.request(MessageType.POLL_VOTE_REQUEST, {**hidden_request, "option_indices": [0]})["type"] != "error"
        error(alice, voters, hidden_request, "conversation_permission_denied")
        error(bob, voters, hidden_request, "conversation_permission_denied")
        assert alice.request(MessageType.POLL_CLOSE_REQUEST, hidden_request)["type"] != "error"
        assert alice.request(voters, hidden_request)["payload"]["voters"][0]["user_id"] == "u_bob"

    with local_server(ServerApplication(clock=lambda: now, **storage)) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(voters, hidden_request)["payload"]["voters"][0]["user_id"] == "u_bob"
        assert alice.request(voters, {**request, "option": 1})["payload"]["total"] == 2
        stored = alice.request(MessageType.POLL_GET_REQUEST, changes)["payload"]["poll"]
        assert stored["open_answers"] and len(stored["options"]) == 12 and stored["options"][2]["text"] == "Wednesday"


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-public-polls-") as directory:
        verify(db_file=str(Path(directory) / "voters.sqlite"))
        print("[ok ] SQLite public poll voter lists, new options, hidden results, paging and restart")
        verify(state_file=str(Path(directory) / "voters.json"))
        print("[ok ] JSON public poll voter lists, new options, hidden results, paging and restart")
