"""Verify private broadcast channels against the real TCP service and storage."""
from __future__ import annotations

import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def error(peer, operation, payload, code):
    reply = peer.request(operation, payload)
    assert reply["type"] == "error" and reply["payload"]["code"] == code, (operation, reply["payload"])


def snapshot(peer, channel_id):
    reply = peer.request(MessageType.CONVERSATION_SYNC, {})
    return next((row for row in reply["payload"]["conversations"] if row["conversation_id"] == channel_id), None)


def check_channel(**storage):
    app = ServerApplication(**storage)
    create = MessageType.CONVERSATION_CREATE
    send = MessageType.MESSAGE_SEND
    roles = MessageType.CONVERSATION_ROLE_UPDATE_REQUEST
    posting_denied = "channel_post_forbidden"
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        error(alice, create, {"peer_kind": "unknown"}, "invalid_conversation_kind")
        error(alice, create, {"peer_kind": "channel", "title": "  "}, "channel_title_required")
        error(alice, create, {"peer_kind": "channel", "title": "Channel", "participant_user_ids": "u_bob"},
              "invalid_registration_payload")
        before_create = set(app.state.conversations)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(alice, create, {"peer_kind": "channel", "title": "Unsaved channel"}, "unknown")
        assert set(app.state.conversations) == before_create
        created = alice.request(create, {"peer_kind": "channel", "title": " Fixture channel "})
        assert created["type"] == "conversation_updated"
        channel = created["payload"]
        assert channel["peer_kind"] == "channel" and channel["title"] == "Fixture channel"
        assert channel["roles"] == {"u_alice": "owner"}
        channel_id = channel["conversation_id"]
        target = {"conversation_id": channel_id}
        error(alice, MessageType.CONVERSATION_LEAVE_REQUEST, {**target, "confirmed": True}, "channel_owner_cannot_leave")
        assert snapshot(bob, channel_id) is None
        error(bob, send, {**target, "text": "unauthorized"}, "conversation_access_denied")

        first = alice.request(send, {**target, "text": "Owner broadcast"})
        assert first["type"] == "message_deliver"
        post = {**target, "message_id": first["payload"]["message_id"]}
        members = {**target, "user_id": "u_bob"}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(alice, MessageType.CONVERSATION_ADD_PARTICIPANT, members, "unknown")
            assert snapshot(bob, channel_id) is None
        assert alice.request(MessageType.CONVERSATION_ADD_PARTICIPANT, {**target, "user_id": "u_bob"})["type"] == "conversation_updated"
        assert snapshot(bob, channel_id)["messages"][0]["text"] == "Owner broadcast"
        for method, params in (
            (send, {**target, "text": "blocked", "scheduled_at_ms": 9_000_000_000_000}),
            (MessageType.MESSAGE_FORWARD, {"source_conversation_id": channel_id, "source_message_id": post["message_id"],
                                          "target_conversation_id": channel_id}),
            (MessageType.MESSAGE_SEND_ATTACHMENT, {**target, "filename": "x.txt", "size_bytes": 1, "content_b64": "YQ=="}),
            (MessageType.ATTACHMENT_UPLOAD_INIT_REQUEST, {**target, "filename": "x.txt", "total_size_bytes": 1}),
            (MessageType.POLL_CREATE_REQUEST, {**target, "question": "Question", "options": ["A", "B"]}),
            (MessageType.MESSAGE_PIN, post),
        ):
            error(bob, method, params, posting_denied)
        assert bob.request(MessageType.MESSAGE_READ, {**target, "message_id": post["message_id"]})["type"] == "message_read_update"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(alice, roles, {**target, "target_user_id": "u_bob", "role": "admin"}, "unknown")
            assert "u_bob" not in snapshot(bob, channel_id)["roles"]
        promotion = alice.request(roles, {**target, "target_user_id": "u_bob", "role": "admin"})
        assert promotion["payload"]["roles"]["u_bob"] == "admin"
        poll = bob.request(MessageType.POLL_CREATE_REQUEST, {**target, "question": "Question", "options": ["A", "B"]})
        assert poll["type"] == "poll_updated"
        poll_id = poll["payload"]["message_id"]

    if storage:
        app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        restored = snapshot(bob, channel_id)
        assert restored["peer_kind"] == "channel" and restored["roles"]["u_bob"] == "admin"
        edited = bob.request(MessageType.MESSAGE_EDIT, {**post, "text": "Moderated"})
        assert edited["type"] == "message_edited"
        assert bob.request(send, {**target, "text": "Admin broadcast"})["type"] == "message_deliver"
        assert alice.request(roles, {**target, "target_user_id": "u_bob", "role": "member"})["type"] == "conversation_updated"
        error(bob, send, {**target, "text": "after demotion"}, posting_denied)
        error(bob, MessageType.POLL_CLOSE_REQUEST, {**target, "message_id": poll_id}, posting_denied)
        assert bob.request(MessageType.POLL_VOTE_REQUEST, {**target, "message_id": poll_id, "option_indices": [0]})["type"] == "poll_updated"
        assert alice.request(MessageType.CONVERSATION_REMOVE_PARTICIPANT, {**target, "user_id": "u_bob"})["type"] == "conversation_updated"
        assert snapshot(bob, channel_id) is None
        assert snapshot(alice, channel_id)["peer_kind"] == "channel"
        assert snapshot(alice, "conv_alice_bob")["peer_kind"] == "user"


def check_public_channel(**storage):
    app = ServerApplication(**storage)
    create = MessageType.CONVERSATION_CREATE
    change = MessageType.CHANNEL_USERNAME_UPDATE_REQUEST
    edit = MessageType.CHANNEL_PROFILE_UPDATE_REQUEST
    lookup = MessageType.CHANNEL_LOOKUP_REQUEST
    join = MessageType.CHANNEL_JOIN_REQUEST
    handle = {"username": "fixture_feed"}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        channel = alice.request(create, {"peer_kind": "channel", "title": "Public fixture",
                                         "channel_description": "Durable description"})["payload"]
        other = alice.request(create, {"peer_kind": "channel", "title": "Private fixture"})["payload"]
        channel_id = channel["conversation_id"]
        target = {"conversation_id": channel_id}
        error(bob, lookup, handle, "channel_not_found")
        error(alice, change, {**target, "username": "!!"}, "invalid_channel_username")
        published = alice.request(change, {**target, "username": " @Fixture_Feed "})
        assert published["payload"]["channel_username"] == "fixture_feed"
        before_conflict = set(app.state.conversations)
        error(alice, create, {"peer_kind": "channel", "title": "Unsaved conflict", "channel_username": "@FIXTURE_FEED"},
              "channel_username_taken")
        assert set(app.state.conversations) == before_conflict
        error(alice, change, {"conversation_id": other["conversation_id"], **handle}, "channel_username_taken")
        error(bob, change, {**target, "username": ""}, "conversation_access_denied")
        error(alice, change, {"conversation_id": "conv_alice_bob", **handle}, "invalid_conversation_kind")
        assert alice.request(MessageType.MESSAGE_SEND, {**target, "text": "Public broadcast"})["type"] == "message_deliver"

    if storage:
        app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        found = bob.request(lookup, {"username": "@Fixture_Feed"})
        assert found["type"] == "channel_lookup_response"
        assert found["payload"] == {**target, "title": "Public fixture", **handle, "joined": False,
                                    "description": "Durable description"}
        assert snapshot(bob, channel_id) is None
        before_join = app.state.conversations[channel_id].change_seq
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(bob, join, handle, "unknown")
            assert not bob.request(lookup, handle)["payload"]["joined"]
        assert app.state.conversations[channel_id].change_seq == before_join
        joined = bob.request(join, handle)
        assert joined["payload"]["messages"][0]["text"] == "Public broadcast"
        before_retry = app.state.conversations[channel_id].change_seq
        assert bob.request(join, handle)["type"] == "conversation_updated"
        assert app.state.conversations[channel_id].participant_user_ids.count("u_bob") == 1
        assert app.state.conversations[channel_id].change_seq == before_retry
        assert bob.request(lookup, handle)["payload"]["joined"]
        error(bob, change, {**target, "username": ""}, "conversation_permission_denied")
        edit_fields = {**target, "title": " Revised channel ", "description": " Revised description ", "username": "@Revised_Feed"}
        error(bob, edit, edit_fields, "conversation_permission_denied")
        error(alice, edit, {**edit_fields, "description": "x" * 256}, "invalid_channel_description")
        duplicate = {**edit_fields, "conversation_id": other["conversation_id"], **handle}
        error(alice, edit, duplicate, "channel_username_taken")
        assert snapshot(alice, other["conversation_id"])["title"] == "Private fixture"
        old_profile_seq = app.state.conversations[channel_id].change_seq
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(alice, edit, edit_fields, "unknown")
            assert bob.request(lookup, handle)["payload"]["description"] == "Durable description"
        assert app.state.conversations[channel_id].change_seq == old_profile_seq
        edited = alice.request(edit, edit_fields)
        assert edited["type"] == "conversation_updated"
        assert edited["payload"]["title"] == "Revised channel"
        assert edited["payload"]["channel_description"] == "Revised description"
        assert edited["payload"]["channel_username"] == "revised_feed"
        assert alice.request(edit, edit_fields)["type"] == "conversation_updated"
        assert app.state.conversations[channel_id].change_seq == old_profile_seq + 1
        error(bob, lookup, handle, "channel_not_found")
        assert bob.request(lookup, {"username": "revised_feed"})["payload"]["description"] == "Revised description"
        assert any(frame["type"] == "conversation_updated" and frame["payload"]["title"] == "Revised channel"
                   for frame in bob.pending), "joined device did not receive the updated channel profile"
        assert alice.request(change, {**target, "username": ""})["type"] == "conversation_updated"
        error(bob, lookup, {"username": "revised_feed"}, "channel_not_found")
        assert snapshot(bob, channel_id)["channel_username"] == ""
        assert bob.request(MessageType.CONVERSATION_LEAVE_REQUEST, {**target, "confirmed": True})["type"] == "conversation_updated"
        error(bob, join, handle, "channel_not_found")
    if storage:
        restored = ServerApplication(**storage).state.conversations[channel_id]
        assert (restored.title, restored.channel_description, restored.channel_username) == ("Revised channel", "Revised description", "")


def check_channel_ownership(**storage):
    app = ServerApplication(**storage)
    transfer = MessageType.CHANNEL_TRANSFER_OWNER_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        created = alice.request(MessageType.CONVERSATION_CREATE, {
            "peer_kind": "channel", "title": "Ownership fixture", "participant_user_ids": ["u_bob"],
        })
        identifier = created["payload"]["conversation_id"]
        target = {"conversation_id": identifier}
        change = {**target, "target_user_id": "u_bob"}
        error(bob, transfer, {**target, "target_user_id": "u_alice"}, "conversation_permission_denied")
        error(alice, transfer, {**target, "target_user_id": "unregistered"}, "conversation_participant_not_present")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(alice, transfer, change, "unknown")
            assert snapshot(alice, identifier)["roles"] == {"u_alice": "owner"}
        assigned = alice.request(transfer, change)
        assert assigned["payload"]["roles"] == {"u_alice": "admin", "u_bob": "owner"}
        error(alice, transfer, {**target, "target_user_id": "u_alice"}, "conversation_permission_denied")
        error(bob, MessageType.CONVERSATION_LEAVE_REQUEST, {**target, "confirmed": True}, "channel_owner_cannot_leave")
        assert alice.request(MessageType.CONVERSATION_LEAVE_REQUEST, {**target, "confirmed": True})["type"] == "conversation_updated"

    if storage:
        app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert snapshot(alice, identifier) is None
        assert snapshot(bob, identifier)["roles"] == {"u_bob": "owner"}
        assert bob.request(MessageType.CHANNEL_USERNAME_UPDATE_REQUEST, {
            **target, "username": "new_owner_fixture",
        })["type"] == "conversation_updated"


if __name__ == "__main__":
    with TemporaryDirectory(prefix="channel-service-") as directory:
        check_channel(state_file=str(Path(directory) / "state.json"))
        check_channel(db_file=str(Path(directory) / "state.sqlite3"))
        check_public_channel(db_file=str(Path(directory) / "public.sqlite3"))
        check_channel_ownership(db_file=str(Path(directory) / "ownership.sqlite3"))
    print("[ok] channel type, subscription, broadcasts, permissions and storage reload")
    print("[ok] public channel usernames, safe lookup, idempotent join and return to private")
    print("[ok] channel ownership transfers atomically and survives reload")
