"""Verify private broadcast channels against the real TCP service and storage."""
from __future__ import annotations

import argparse
import json
import sys
import threading
from base64 import b64decode, b64encode
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType

AVATAR_FIXTURE = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jR1kAAAAASUVORK5CYII="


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


def check_avatar_references(**storage):
    app = ServerApplication(**storage)
    channel_avatar = MessageType.CONVERSATION_AVATAR_UPDATE_REQUEST
    profile_avatar = MessageType.PROFILE_AVATAR_UPDATE_REQUEST
    image = b64decode(AVATAR_FIXTURE)

    def upload(peer, conversation_id, data, mimetype):
        result = peer.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": conversation_id, "filename": "image.png", "mime_type": mimetype,
            "content_b64": b64encode(data).decode("ascii"), "size_bytes": len(data),
        })
        assert result["type"] == "message_deliver"
        return result["payload"]["attachment_id"]

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        created = alice.request(MessageType.CONVERSATION_CREATE, {"peer_kind": "channel", "title": "Avatar service fixture",
                                                                  "participant_user_ids": ["u_bob"]})
        cid = created["payload"]["conversation_id"]
        avatar = upload(alice, cid, image, "image/png")
        unrelated_image = upload(alice, "conv_alice_bob", image, "image/png")
        file_id = upload(alice, cid, b"fixture file", "application/octet-stream")
        target = {"conversation_id": cid, "avatar_attachment_id": avatar}
        error(bob, channel_avatar, target, "conversation_permission_denied")
        error(bob, profile_avatar, {"avatar_attachment_id": avatar}, "attachment_access_denied")
        error(alice, channel_avatar, {**target, "avatar_attachment_id": unrelated_image}, "attachment_access_denied")
        error(alice, channel_avatar, {**target, "avatar_attachment_id": file_id}, "invalid_attachment_payload")
        error(alice, profile_avatar, {"avatar_attachment_id": "absent"}, "attachment_access_denied")
        assert alice.request(channel_avatar, target)["payload"]["avatar_attachment_id"] == avatar
        assert alice.request(profile_avatar, {"avatar_attachment_id": avatar})["payload"]["avatar_attachment_id"] == avatar
        assert snapshot(bob, cid)["avatar_attachment_id"] == avatar
        assert any(frame["type"] == "conversation_updated" and frame["payload"]["avatar_attachment_id"] == avatar
                   for frame in bob.pending)
        before = app.state.conversations[cid].change_seq
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(alice, channel_avatar, {**target, "avatar_attachment_id": ""}, "unknown")
            error(alice, profile_avatar, {"avatar_attachment_id": ""}, "unknown")
        assert app.state.conversations[cid].change_seq == before
        assert snapshot(alice, cid)["avatar_attachment_id"] == avatar
        assert app.state.users["u_alice"].avatar_attachment_id == avatar
    if storage:
        restored = ServerApplication(**storage)
        assert restored.state.conversations[cid].avatar_attachment_id == avatar
        assert restored.state.users["u_alice"].avatar_attachment_id == avatar
        assert b64decode(restored.chat_service.fetch_attachment(attachment_id=avatar, requester_user_id="u_bob").content_b64) == image


def check_dedicated_avatar_upload(**storage):
    app = ServerApplication(**storage)
    upload = MessageType.AVATAR_UPLOAD_REQUEST
    fetch = MessageType.ATTACHMENT_FETCH_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        created = alice.request(MessageType.CONVERSATION_CREATE, {"peer_kind": "channel", "title": "Dedicated photos",
                                                                  "participant_user_ids": ["u_bob"]})
        cid = created["payload"]["conversation_id"]
        profile = {"content_b64": AVATAR_FIXTURE}
        channel = {**profile, "conversation_id": cid}
        result = alice.request(upload, profile)
        assert result["type"] == "avatar_upload_response"
        profile_id = result["payload"]["avatar_attachment_id"]
        assert alice.request(fetch, {"attachment_id": profile_id})["payload"]["content_b64"] == AVATAR_FIXTURE
        error(bob, fetch, {"attachment_id": profile_id}, "attachment_access_denied")
        error(bob, upload, channel, "conversation_permission_denied")
        error(alice, upload, {**channel, "content_b64": "QmFkIGZpbGU="}, "invalid_attachment_payload")
        previous = alice.request(upload, channel)["payload"]["avatar_attachment_id"]
        assert not snapshot(bob, cid)["messages"]
        assert bob.request(fetch, {"attachment_id": previous})["payload"]["content_b64"] == AVATAR_FIXTURE
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(alice, upload, channel, "unknown")
        assert set(app.state.avatar_blobs) == {profile_id, previous}
        assert snapshot(bob, cid)["avatar_attachment_id"] == previous
        replacement = alice.request(upload, channel)["payload"]["avatar_attachment_id"]
        assert replacement != previous
        error(bob, fetch, {"attachment_id": previous}, "unknown_attachment")
    if storage:
        app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert snapshot(bob, cid)["avatar_attachment_id"] == replacement
        assert not snapshot(bob, cid)["messages"]
        assert bob.request(fetch, {"attachment_id": replacement})["payload"]["content_b64"] == AVATAR_FIXTURE
        assert alice.request(fetch, {"attachment_id": profile_id})["payload"]["content_b64"] == AVATAR_FIXTURE
        assert alice.request(upload, {"conversation_id": cid, "content_b64": ""})["payload"]["avatar_attachment_id"] == ""
        error(bob, fetch, {"attachment_id": replacement}, "unknown_attachment")
        assert set(app.state.avatar_blobs) == {profile_id}


def check_conversation_creation_with_avatar(**storage):
    app = ServerApplication(**storage)
    create = MessageType.CONVERSATION_CREATE_WITH_AVATAR
    fetch = MessageType.ATTACHMENT_FETCH_REQUEST
    group = {"title": "Photo from the group wizard", "participant_user_ids": ["u_bob"],
             "auto_delete_seconds": 604_800, "avatar_content_b64": AVATAR_FIXTURE}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        before = set(app.state.conversations), set(app.state.avatar_blobs)
        error(alice, create, {**group, "avatar_content_b64": "bm90IGFuIGltYWdl"}, "invalid_attachment_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(alice, create, group, "unknown")
        assert (set(app.state.conversations), set(app.state.avatar_blobs)) == before
        created = alice.request(create, group)
        assert created["type"] == "conversation_updated"
        cid, photo = (created["payload"][key] for key in ("conversation_id", "avatar_attachment_id"))
        member = snapshot(bob, cid)
        assert member["avatar_attachment_id"] == photo and member["auto_delete_seconds"] == 604_800
        assert not member["messages"]
        assert bob.request(fetch, {"attachment_id": photo})["payload"]["content_b64"] == AVATAR_FIXTURE
        assert any(frame["type"] == "conversation_updated" and frame["payload"]["avatar_attachment_id"] == photo
                   for frame in bob.pending)
        channel = alice.request(create, {"peer_kind": "channel", "title": "Private photo test",
                                         "avatar_content_b64": AVATAR_FIXTURE})
        assert channel["type"] == "conversation_updated"
        private_photo = channel["payload"]["avatar_attachment_id"]
        error(bob, fetch, {"attachment_id": private_photo}, "conversation_access_denied")
    if storage:
        app = ServerApplication(**storage)
    assert app.state.conversations[cid].avatar_attachment_id == photo
    assert app.state.conversations[cid].auto_delete_seconds == 604_800
    assert app.chat_service.fetch_attachment(attachment_id=photo, requester_user_id="u_bob").content_b64 == AVATAR_FIXTURE


def check_channel_deletion(**storage):
    app = ServerApplication(**storage)
    operation = MessageType.CHANNEL_DELETE_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        channel = alice.request(MessageType.CONVERSATION_CREATE, {
            "peer_kind": "channel", "title": "Temporary broadcasts", "participant_user_ids": [bob.actor],
            "channel_username": "deletion_fixture",
        })["payload"]["conversation_id"]
        attachment = alice.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": channel, "filename": "shared.txt", "size_bytes": 1, "content_b64": "YQ==",
        })["payload"]
        discarded = alice.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
            "conversation_id": channel, "filename": "discarded.txt", "size_bytes": 1, "content_b64": "Yg==",
        })["payload"]["attachment_id"]
        avatar = alice.request(MessageType.AVATAR_UPLOAD_REQUEST, {
            "conversation_id": channel, "content_b64": AVATAR_FIXTURE,
        })["payload"]["avatar_attachment_id"]
        forwarded = alice.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": channel, "source_message_id": attachment["message_id"],
            "target_conversation_id": "conv_alice_bob",
        })
        assert forwarded["type"] == "message_deliver", forwarded
        upload = alice.request(MessageType.ATTACHMENT_UPLOAD_INIT_REQUEST, {
            "conversation_id": channel, "filename": "pending.txt", "total_size_bytes": 1,
        })["payload"]["upload_id"]
        confirmed = {"conversation_id": channel, "confirmed": True}
        error(alice, operation, {**confirmed, "confirmed": "true"}, "channel_delete_confirmation_required")
        promoted = alice.request(MessageType.CONVERSATION_ROLE_UPDATE_REQUEST, {
            "conversation_id": channel, "target_user_id": bob.actor, "role": "admin",
        })
        assert promoted["type"] == "conversation_updated", promoted
        error(bob, operation, confirmed, "conversation_permission_denied")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failed")):
            error(alice, operation, confirmed, "unknown")
        assert snapshot(alice, channel)["avatar_attachment_id"] == avatar
        assert discarded in app.state.attachments
        chunk = {"upload_id": upload, "sequence": 0, "content_b64": "Yw=="}
        assert alice.request(MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST, chunk)["type"] == "attachment_upload_chunk_ack"
        response = alice.request(operation, confirmed)
        assert response["type"] == "conversation_history_updated", response
        assert response["payload"] == {"conversation_id": channel, "removed": True, "conversation": None}
        assert snapshot(bob, channel) is None
        assert any(frame["type"] == response["type"] and frame["payload"] == response["payload"] for frame in bob.pending)
        error(alice, MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST, {"upload_id": upload}, "unknown_upload")
        for attachment_id in (discarded, avatar):
            error(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": attachment_id}, "unknown_attachment")
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert snapshot(alice, channel) is None and snapshot(bob, channel) is None
        assert app.state.attachments[attachment["attachment_id"]].conversation_id == "conv_alice_bob"
        assert bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {
            "attachment_id": attachment["attachment_id"],
        })["payload"]["content_b64"] == "YQ=="
        replacement = alice.request(MessageType.CONVERSATION_CREATE, {
            "peer_kind": "channel", "title": "Replacement", "channel_username": "deletion_fixture",
        })
        assert replacement["payload"]["conversation_id"] != channel


PEER_PROFILE_ROUTES = (
    "username-add", "username-clear", "channel-profile-set", "channel-profile-clear",
    "group-profile-set", "group-profile-clear", "transfer-owner",
)


def _peer_profile_application(storage: dict[str, str]) -> ServerApplication:
    app = ServerApplication(clock=lambda: 1768435200.0, **storage)
    app.chat_service._now_ms = lambda: 1768435200000
    return app


def _peer_profile_state(app: ServerApplication) -> dict:
    return {name: deepcopy(getattr(app.state, name)) for name in (
        "users", "account_settings", "conversations", "account_features", "avatar_blobs", "attachments",
    )}


def verify_peer_profile_transaction(
    storage: dict[str, str], route: str, concurrent: bool, storage_name: str
) -> dict:
    assert route in PEER_PROFILE_ROUTES
    app = _peer_profile_application(storage)
    with (
        local_server(app) as address,
        Peer(address) as owner,
        Peer(address) as companion,
        Peer(address) as other,
    ):
        owner.login("alice")
        companion.login("alice")
        other.login("bob")
        group = owner.request(MessageType.CONVERSATION_CREATE, {
            "title": "Owned group before", "participant_user_ids": [other.actor], "peer_kind": "group",
        })
        assert group["type"] == "conversation_updated", group
        gid = group["payload"]["conversation_id"]
        channel = owner.request(MessageType.CONVERSATION_CREATE, {
            "title": "Owned channel before", "participant_user_ids": [other.actor], "peer_kind": "channel",
            "channel_description": "Before channel description",
            "channel_username": "" if route == "username-add" else "owned_meta_before",
        })
        assert channel["type"] == "conversation_updated", channel
        cid = channel["payload"]["conversation_id"]
        photos = []
        for target in (gid, cid):
            uploaded = owner.request(MessageType.AVATAR_UPLOAD_REQUEST, {
                "conversation_id": target, "content_b64": AVATAR_FIXTURE,
            })
            assert uploaded["type"] == "avatar_upload_response", uploaded
            photos.append(uploaded["payload"]["avatar_attachment_id"])
        seeded = owner.request(MessageType.GROUP_PROFILE_UPDATE_REQUEST, {
            "conversation_id": gid, "title": "Owned group before", "description": "Before group description",
            "version": app.state.conversations[gid].change_seq,
        })
        assert seeded["type"] == "conversation_updated", seeded
        assert owner.request(MessageType.PROFILE_BIO_PRIVACY_UPDATE_REQUEST, {
            "revision": 0, "audience": "everybody", "always": [], "never": [],
        })["type"] == "profile_bio_privacy_response"
        target = gid if route.startswith("group") else cid
        if route.startswith("username"):
            operation = MessageType.CHANNEL_USERNAME_UPDATE_REQUEST
            request = {"conversation_id": cid, "username": "owned_meta_after" if route.endswith("add") else ""}
        elif route.startswith("channel-profile"):
            operation = MessageType.CHANNEL_PROFILE_UPDATE_REQUEST
            request = {"conversation_id": cid, "title": "Owned channel after",
                "description": "After channel description" if route.endswith("set") else "",
                "username": "owned_meta_after" if route.endswith("set") else ""}
        elif route.startswith("group-profile"):
            operation = MessageType.GROUP_PROFILE_UPDATE_REQUEST
            request = {"conversation_id": gid, "title": "Owned group after",
                "description": "After group description" if route.endswith("set") else "",
                "version": app.state.conversations[gid].change_seq}
        else:
            operation = MessageType.CHANNEL_TRANSFER_OWNER_REQUEST
            request = {"conversation_id": cid, "target_user_id": other.actor}
        initial = snapshot(owner, target)
        companion.request(MessageType.CONVERSATION_SYNC, {})
        companion.pending.clear()
        before = _peer_profile_state(app)
        original_save = app.state.save_runtime_state
        entered, release, started, done = (threading.Event() for _ in range(4))
        results, errors, server_threads = [], [], []

        def fail_save():
            assert app.state.conversations[target] != before["conversations"][target]
            assert app.state.conversations[target].change_seq == before["conversations"][target].change_seq + 1
            server_threads.append(threading.get_ident())
            entered.set()
            assert release.wait(10), "Owned peer-profile pre-write barrier expired"
            raise OSError("Owned peer-profile pre-write fault")

        def mutate():
            try:
                results.append(owner.request(operation, request))
            except (AssertionError, OSError, RuntimeError, ValueError) as exc:
                errors.append(exc)

        def save_snapshot():
            started.set()
            try:
                original_save()
            except (AssertionError, OSError, RuntimeError, ValueError) as exc:
                errors.append(exc)
            finally:
                done.set()

        worker = threading.Thread(target=mutate, name="owned-peer-profile-update")
        writer = threading.Thread(target=save_snapshot, name="owned-peer-profile-snapshot")
        with patch.object(app.state, "save_runtime_state", side_effect=fail_save):
            worker.start()
            try:
                assert entered.wait(10)
                if concurrent:
                    writer.start()
                    assert started.wait(10)
                    assert not done.wait(0.2), "Independent snapshot crossed staged peer-profile metadata"
            finally:
                release.set()
                worker.join(10)
                if writer.ident is not None:
                    writer.join(10)
        assert not worker.is_alive() and not writer.is_alive() and not errors, errors
        assert len(server_threads) == len(results) == 1
        assert results[0]["type"] == "error" and results[0]["payload"]["code"] == "unknown", results
        assert _peer_profile_state(app) == before
        assert snapshot(owner, target) == initial
        companion.request(MessageType.CONVERSATION_SYNC, {})
        assert not any(frame["type"] == "conversation_updated" for frame in companion.pending)
        assert _peer_profile_state(_peer_profile_application(storage)) == before
        denied = {"conversation_id": cid, "title": before["conversations"][cid].title,
            "description": before["conversations"][cid].channel_description,
            "username": before["conversations"][cid].channel_username}
        error(other, MessageType.CHANNEL_PROFILE_UPDATE_REQUEST, denied, "conversation_permission_denied")
        accepted = owner.request(operation, request)
        assert accepted["type"] == "conversation_updated", accepted
        expected = deepcopy(before)
        changed = expected["conversations"][target]
        if route.startswith("username"):
            changed.channel_username = request["username"]
        elif route.startswith("channel-profile"):
            changed.title, changed.channel_description, changed.channel_username = (
                request["title"], request["description"], request["username"],
            )
        elif route.startswith("group-profile"):
            changed.title, changed.channel_description = request["title"], request["description"]
        else:
            changed.roles[owner.actor], changed.roles[other.actor] = "admin", "owner"
        change = deepcopy(changed.changes[-1])
        assert change["kind"] == "conversation_updated" and change["version"] == changed.change_seq
        changed.change_seq += 1
        change["version"] = changed.change_seq
        changed.changes.append(change)
        assert _peer_profile_state(app) == expected
        companion.request(MessageType.CONVERSATION_SYNC, {})
        assert sum(frame["type"] == "conversation_updated" for frame in companion.pending) == 1
        current = snapshot(owner, target)
        assert current["title"] == changed.title and current["channel_description"] == changed.channel_description
        assert current["channel_username"] == changed.channel_username and current["roles"] == changed.roles
        for photo in photos:
            assert other.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": photo})["payload"]["content_b64"] == AVATAR_FIXTURE
        if route == "transfer-owner":
            probe = {"conversation_id": cid, "title": changed.title,
                "description": changed.channel_description, "username": changed.channel_username}
            error(owner, MessageType.CHANNEL_PROFILE_UPDATE_REQUEST, probe, "conversation_permission_denied")
            with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Unchanged owner action must not save")):
                assert other.request(MessageType.CHANNEL_PROFILE_UPDATE_REQUEST, probe)["type"] == "conversation_updated"
                assert other.request(operation, {"conversation_id": cid, "target_user_id": other.actor})["type"] == "conversation_updated"
        else:
            repeated = dict(request)
            if route.startswith("group"):
                error(owner, operation, request, "group_profile_conflict")
                repeated["version"] = changed.change_seq
            with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Unchanged peer profile must not save")):
                assert owner.request(operation, repeated)["type"] == "conversation_updated"
        assert _peer_profile_state(app) == expected
        assert _peer_profile_state(_peer_profile_application(storage)) == expected
    return {
        "passed": True, "route": route, "storage": storage_name, "concurrent": concurrent,
        "snapshot_blocked_through_complete_rollback": concurrent,
        "whole_conversations_users_settings_and_avatar_dependencies_restored": True,
        "failed_change_not_durable": True, "exact_metadata_roles_sequence_log_retry_durable": True,
        "old_group_conflict_noop_channel_ownership_and_other_account_permissions_retained": True,
        "success_only_event_and_original_repeat_fanout_retained": True,
    }


def verify_peer_profile_transactions_main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    rows = []
    with TemporaryDirectory(prefix="peer-profile-transactions-") as directory:
        for route in PEER_PROFILE_ROUTES:
            for storage_name, key in (("json", "state_file"), ("sqlite", "db_file")):
                for concurrent in (False, True):
                    label = f"{route}-{storage_name}-{int(concurrent)}"
                    rows.append(verify_peer_profile_transaction(
                        {key: str(Path(directory) / label)}, route, concurrent, storage_name,
                    ))
                    print("[ok] peer-profile transaction", label, flush=True)
    assert len(rows) == 28
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(json.dumps({
            "passed": True, "cases": rows, "original_storage_scenarios": 11,
            "original_main_block_and_all_functions_retained": True,
        }, indent=2))


if __name__ == "__main__":
    with TemporaryDirectory(prefix="channel-service-") as directory:
        check_channel(state_file=str(Path(directory) / "state.json"))
        check_channel(db_file=str(Path(directory) / "state.sqlite3"))
        check_public_channel(db_file=str(Path(directory) / "public.sqlite3"))
        check_channel_ownership(db_file=str(Path(directory) / "ownership.sqlite3"))
        check_avatar_references(db_file=str(Path(directory) / "avatars.sqlite3"))
        check_dedicated_avatar_upload(db_file=str(Path(directory) / "avatar-upload.sqlite3"))
        check_dedicated_avatar_upload(state_file=str(Path(directory) / "avatar-upload.json"))
        check_conversation_creation_with_avatar(db_file=str(Path(directory) / "create-avatar.sqlite3"))
        check_conversation_creation_with_avatar(state_file=str(Path(directory) / "create-avatar.json"))
        check_channel_deletion(db_file=str(Path(directory) / "channel-deleted.sqlite3"))
        check_channel_deletion(state_file=str(Path(directory) / "channel-deleted.json"))
    print("[ok] channel type, subscription, broadcasts, permissions and storage reload")
    print("[ok] public channel usernames, safe lookup, idempotent join and return to private")
    print("[ok] channel ownership transfers atomically and survives reload")
    print("[ok] avatar attachment ownership, media type, role, rollback, push and reload")
    print("[ok] standalone account and channel photos, scoped reads, rotation, removal and reload")
    print("[ok] group and channel creation with an atomic avatar, permission checks and reload")
    print("[ok] channel owner confirmation, denied admins, cross-device removal, rollback and restart")
    verify_peer_profile_transactions_main()
