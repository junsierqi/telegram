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


def check_invite_exceptions(**storage):
    app = ServerApplication(**storage)
    update = MessageType.GROUP_INVITE_PRIVACY_UPDATE_REQUEST
    create = MessageType.CONVERSATION_CREATE
    invite = {"participant_user_ids": ["u_bob"], "title": "Exception group"}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        allow = {"audience": "nobody", "always_allow_user_ids": ["u_alice", "u_alice"]}
        saved = bob.request(update, allow)["payload"]
        assert saved["group_invite_always_allow_user_ids"] == ["u_alice"]
        for bad in ({"always_allow_user_ids": ["u_bob"]}, {"always_allow_user_ids": ["fake"]},
                    {"always_allow_user_ids": "u_alice"}, {"never_allow_user_ids": ["u_alice"]}):
            invalid = bob.request(update, {**allow, **bad})
            assert invalid["payload"]["code"] == "invalid_group_invite_exceptions"
        assert alice.request(create, invite)["type"] == "conversation_updated"
        bob.request(MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST, {
            "who_can_add_to_groups": "nobody", "notifications_enabled": False,
        })
        retained = bob.request(MessageType.ACCOUNT_SETTINGS_GET_REQUEST, {})["payload"]
        assert retained["group_invite_always_allow_user_ids"] == ["u_alice"]
        assert not retained["notifications_enabled"]

    if storage:
        app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(create, invite)["type"] == "conversation_updated"
        bob.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": "u_alice"})
        assert alice.request(create, invite)["payload"]["code"] == "group_invite_restricted"
        bob.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": "u_alice"})
        deny = {"audience": "everybody", "always_allow_user_ids": [], "never_allow_user_ids": ["u_alice"]}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
            assert bob.request(update, deny)["type"] == "error"
        assert alice.request(create, invite)["type"] == "conversation_updated"
        changed = bob.request(update, deny)["payload"]
        assert changed["group_invite_never_allow_user_ids"] == ["u_alice"]
        assert not changed["group_invite_always_allow_user_ids"]
        assert alice.request(create, invite)["payload"]["code"] == "group_invite_restricted"
        assert bob.request(update, {"audience": "everybody"})["payload"]["group_invite_never_allow_user_ids"] == ["u_alice"]


def check_membership_revocation(**storage):
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as other_device:
        alice.login("alice")
        bob.login("bob")
        other = other_device.request(MessageType.LOGIN_REQUEST, {
            "username": "bob", "password": "bob_pw", "device_id": "revocation-other-device",
        })
        other_device.actor = other["payload"]["user_id"]
        other_device.credential = other["payload"]["session_id"]
        assert other["type"] == "login_response"
        created = alice.request(MessageType.CONVERSATION_CREATE, {
            "participant_user_ids": ["u_bob"], "title": "Revocation group",
        })
        group_id = created["payload"]["conversation_id"]
        sent = alice.request(MessageType.MESSAGE_SEND, {"conversation_id": group_id, "text": "Group fixture history"})
        assert sent["type"] == "message_deliver"
        cannot_remove = bob.request(MessageType.CONVERSATION_REMOVE_PARTICIPANT, {
            "conversation_id": group_id, "user_id": "u_alice",
        })
        assert cannot_remove["payload"]["code"] == "conversation_permission_denied"

        def flush(peer):
            peer.request(MessageType.CONVERSATION_SYNC, {})
            peer.pending.clear()

        def check_revoked(peer):
            sync = peer.request(MessageType.CONVERSATION_SYNC, {})
            assert all(item["conversation_id"] != group_id for item in sync["payload"]["conversations"])
            events = [event for event in peer.pending if event["payload"].get("conversation_id") == group_id]
            assert len(events) == 1 and events[0]["type"] == "conversation_access_revoked"
            assert events[0]["payload"] == {"conversation_id": group_id}
            peer.pending.clear()

        flush(bob)
        flush(other_device)
        removed = alice.request(MessageType.CONVERSATION_REMOVE_PARTICIPANT, {
            "conversation_id": group_id, "user_id": "u_bob",
        })
        assert removed["type"] == "conversation_updated" and removed["payload"]["messages"]
        check_revoked(bob)
        check_revoked(other_device)
        assert alice.request(MessageType.CONVERSATION_ADD_PARTICIPANT, {
            "conversation_id": group_id, "user_id": "u_bob",
        })["type"] == "conversation_updated"
        flush(bob)
        flush(other_device)
        left = bob.request(MessageType.CONVERSATION_LEAVE_REQUEST, {"conversation_id": group_id, "confirmed": True})
        assert left["type"] == "conversation_updated", left["type"]
        assert left["payload"]["messages"] == [] and left["payload"]["read_markers"] == {}
        check_revoked(other_device)

    if storage:
        restored = ServerApplication(**storage)
        with local_server(restored) as endpoint, Peer(endpoint) as bob:
            bob.login("bob")
            snapshot = bob.request(MessageType.CONVERSATION_SYNC, {})["payload"]["conversations"]
            assert all(item["conversation_id"] != group_id for item in snapshot)
            assert restored.state.conversations[group_id].participant_user_ids == ["u_alice"]


if __name__ == "__main__":
    with TemporaryDirectory(prefix="group-invite-privacy-") as directory:
        scenario(db_file=str(Path(directory) / "state.sqlite3"))
        check_invite_exceptions(db_file=str(Path(directory) / "exceptions.sqlite3"))
        check_membership_revocation(db_file=str(Path(directory) / "revocation.sqlite3"))
    print("[ok] creation and member addition enforce the invitee's privacy and block list after reload")
    print("[ok] invite exceptions override the audience, respect blocks and survive reload")
    print("[ok] revocation removes access on multiple devices without sending chat history")
