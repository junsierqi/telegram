"""Verify group invitation privacy through the TCP API and durable reload."""
from __future__ import annotations

import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def scenario(**storage):
    app = ServerApplication(**storage)
    settings = MessageType.GROUP_INVITE_PRIVACY_UPDATE_REQUEST
    create = MessageType.CONVERSATION_CREATE
    add = MessageType.CONVERSATION_ADD_PARTICIPANT
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        with Peer(endpoint) as carol:
            registered = carol.request(MessageType.REGISTER_REQUEST, {
                "username": "privacy_carol", "password": "privacy-fixture-password",
                "display_name": "Privacy Carol", "device_id": "privacy-carol",
            })
            assert registered["type"] == "register_response"
            carol.actor = registered["payload"]["user_id"]
            carol.credential = registered["payload"]["session_id"]
            carol.request(MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST, {"notifications_enabled": False})
            preference = carol.request(settings, {"audience": "contacts"})["payload"]
            assert preference["who_can_add_to_groups"] == "contacts" and not preference["notifications_enabled"]
            invalid = carol.request(settings, {"audience": "invalid"})
            assert invalid["payload"]["code"] == "invalid_registration_payload"
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
                assert carol.request(settings, {"audience": "everybody"})["type"] == "error"
            retained = carol.request(MessageType.ACCOUNT_SETTINGS_GET_REQUEST, {})["payload"]
            assert retained["who_can_add_to_groups"] == "contacts" and not retained["notifications_enabled"]
            # Only the invitee's contacts decide the exception.
            alice.request(MessageType.CONTACT_ADD, {"target_user_id": carol.actor})
            bad_create = alice.request(create, {"participant_user_ids": ["u_bob", carol.actor], "title": "Rejected group"})
            assert bad_create["payload"]["code"] == "group_invite_restricted"
            assert all(group.title != "Rejected group" for group in app.state.conversations.values())
            permitted = alice.request(create, {"participant_user_ids": ["u_bob"], "title": "Allowed group"})
            assert permitted["type"] == "conversation_updated"
            group_id = permitted["payload"]["conversation_id"]
            invite = {"conversation_id": group_id, "user_id": carol.actor}
            denied = alice.request(add, invite)
            assert denied["payload"]["code"] == "group_invite_restricted"
            assert carol.actor not in app.state.conversations[group_id].participant_user_ids

            carol.request(MessageType.CONTACT_ADD, {"target_user_id": "u_alice"})
            carol.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": "u_alice"})
            assert alice.request(add, invite)["payload"]["code"] == "group_invite_restricted"
            carol.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": "u_alice"})
            assert alice.request(add, invite)["type"] == "conversation_updated"
            carol.request(settings, {"audience": "nobody"})

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        rejected = alice.request(create, {"participant_user_ids": [carol.actor], "title": "Rejected after reload"})
        assert rejected["payload"]["code"] == "group_invite_restricted"
        assert carol.actor in restored.state.conversations[group_id].participant_user_ids


if __name__ == "__main__":
    with TemporaryDirectory(prefix="group-invite-privacy-") as directory:
        scenario(db_file=str(Path(directory) / "state.sqlite3"))
    print("[ok] creation and member addition enforce the invitee's privacy and block list after reload")
