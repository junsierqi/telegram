"""Verify story visibility, bytes, expiry and account cleanup over live TCP."""
from __future__ import annotations

import base64
import struct
import sys
import tempfile
from dataclasses import replace
import zlib
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_channel_service import error
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def png():
    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(b"\x00\x15\x20\xad")) + chunk(b"IEND", b""))


def verify(attachment_dir, **storage):
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, attachment_dir=attachment_dir, **storage)
    app.contacts_service.add(owner_user_id="u_alice", target_user_id="u_bob")
    app.auth_service.register(username="story_watcher", password="story_watcher_pw",
                              display_name="Story watcher", device_id="story_watch_fixture")
    photo = base64.b64encode(png()).decode("ascii")
    publish, fetch, listing, manage = (MessageType.STORY_PUBLISH_REQUEST, MessageType.STORY_PHOTO_REQUEST,
                                       MessageType.STORY_LIST_REQUEST, MessageType.STORY_MANAGE_REQUEST)
    like = MessageType.STORY_LIKE_REQUEST
    viewers = MessageType.STORY_VIEWERS_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as watcher:
        alice.login("alice")
        bob.login("bob")
        watcher.login("story_watcher")
        parameters = {"content_b64": photo, "caption": "A photo for contacts", "audience": "contacts",
                      "duration_hours": 6, "on_profile": False}
        assert alice.request(publish, {**parameters, "content_b64": "w==!"})["payload"]["code"] == "invalid_attachment_payload"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failed")):
            assert alice.request(publish, parameters)["type"] == "error"
        assert not list(Path(attachment_dir).glob("story_*.bin"))
        story = alice.request(publish, parameters)["payload"]
        address = {"story_id": story["story_id"]}
        assert watcher.request(fetch, address)["payload"]["code"] == "unknown_message"
        assert watcher.request(listing, {"owner_user_id": "u_alice"})["payload"]["stories"] == []
        bob_view = bob.request(listing, {"owner_user_id": "u_alice"})["payload"]["stories"]
        assert bob_view[0]["view_count"] == -1 and not bob_view[0]["viewed"] and not bob_view[0]["audience"]
        assert not bob_view[0]["liked"] and bob_view[0]["like_count"] == -1
        reaction = {**address, "liked": True}
        assert watcher.request(like, reaction)["payload"]["code"] == "unknown_message"
        assert alice.request(like, reaction)["payload"]["code"] == "conversation_permission_denied"
        assert bob.request(viewers, address)["payload"]["code"] == "unknown_message"
        assert alice.request(viewers, {**address, "before": "broken"})["payload"]["code"] == "invalid_input_payload"
        assert bob.request(like, {**reaction, "liked": "true"})["payload"]["code"] == "invalid_input_payload"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failed")):
            assert bob.request(like, reaction)["type"] == "error"
        assert alice.request(listing, {"owner_user_id": "u_alice"})["payload"]["stories"][0]["like_count"] == 0
        for _ in range(2):
            liked = bob.request(like, reaction)["payload"]
            assert liked["liked"] and liked["viewed"] and liked["like_count"] == -1
        assert alice.request(listing, {"owner_user_id": "u_alice"})["payload"]["stories"][0]["like_count"] == 1
        assert not bob.request(like, {**reaction, "liked": False})["payload"]["liked"]
        assert alice.request(listing, {"owner_user_id": "u_alice"})["payload"]["stories"][0]["like_count"] == 0
        all_views = alice.request(viewers, address)["payload"]
        assert all_views["total"] == 1 and all_views["next_before"] == "" and all_views["viewers"][0]["user_id"] == "u_bob"
        assert all_views["viewers"][0]["display_name"] and not all_views["viewers"][0]["liked"]
        assert alice.request(viewers, {**address, "liked_only": True})["payload"]["total"] == 0
        fixtures = {
            f"fixture_viewer_{index:02}": replace(app.state.users["u_bob"], user_id=f"fixture_viewer_{index:02}")
            for index in range(32)
        }
        record = app.state.stories[story["story_id"]]
        with patch.dict(app.state.users, fixtures), patch.object(record, "views", {key: now * 1000 for key in fixtures}):
            first_page = alice.request(viewers, address)["payload"]
            last_page = alice.request(viewers, {**address, "before": first_page["next_before"]})["payload"]
            names = [entry["user_id"] for entry in first_page["viewers"] + last_page["viewers"]]
            assert first_page["total"] == 32 and len(first_page["viewers"]) == 30 and last_page["next_before"] == ""
            assert names == sorted(fixtures, reverse=True)
        legacy_phone = "+15550102020"
        private_id = "u_phone_" + legacy_phone[1:]
        legacy = replace(app.state.users["u_bob"], user_id=private_id, username="phone:" + legacy_phone,
                         display_name=legacy_phone)
        with patch.dict(app.state.users, {private_id: legacy}), patch.object(record, "views", {private_id: now * 1000}):
            row, = alice.request(viewers, address)["payload"]["viewers"]
            assert row["user_id"] == "" and row["display_name"] == "New user"
        assert bob.request(like, reaction)["payload"]["liked"]
        assert bob.request(fetch, {**address, "mark_viewed": True})["payload"]["content_b64"] == photo
        assert bob.request(fetch, {**address, "mark_viewed": True})["payload"]["content_b64"] == photo
        assert alice.request(listing, {"owner_user_id": "u_alice"})["payload"]["stories"][0]["view_count"] == 1
        assert bob.request(manage, {**address, "operation": "delete"})["payload"]["code"] == "unknown_message"
        assert bob.request(listing, {"owner_user_id": "u_alice", "section": "archive"})["type"] == "error"
        selected = alice.request(publish, {**parameters, "audience": "selected", "selected_user_ids": [watcher.actor]})["payload"]
        assert watcher.request(fetch, {"story_id": selected["story_id"]})["type"] == "story_photo_response"
        assert bob.request(fetch, {"story_id": selected["story_id"]})["type"] == "error"

    now += 7 * 3600
    restored = ServerApplication(clock=lambda: now, attachment_dir=attachment_dir, **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        archived = alice.request(listing, {"owner_user_id": "u_alice", "section": "archive"})["payload"]["stories"]
        assert len(archived) == 2 and next(row for row in archived if row["story_id"] == story["story_id"])["view_count"] == 1
        assert next(row for row in archived if row["story_id"] == story["story_id"])["like_count"] == 1
        liked_viewer, = alice.request(viewers, {**address, "liked_only": True})["payload"]["viewers"]
        assert liked_viewer["user_id"] == "u_bob" and liked_viewer["liked"] and liked_viewer["viewed_at_ms"] < now * 1000
        assert not bob.request(listing, {"owner_user_id": "u_alice"})["payload"]["stories"]
        assert bob.request(fetch, address)["type"] == "error"
        assert bob.request(like, {**address, "liked": False})["payload"]["code"] == "unknown_message"
        assert alice.request(manage, {**address, "operation": "add_to_profile"})["payload"]["on_profile"]
        assert bob.request(fetch, address)["payload"]["content_b64"] == photo
        assert bob.request(listing, {"owner_user_id": "u_alice", "section": "profile"})["payload"]["stories"][0]["viewed"]
        assert bob.request(listing, {"owner_user_id": "u_alice", "section": "profile"})["payload"]["stories"][0]["liked"]
        assert alice.request(manage, {**address, "operation": "remove_from_profile"})["payload"]["on_profile"] is False
        with patch.object(restored.state, "save_runtime_state", side_effect=OSError("write failed")):
            assert alice.request(manage, {**address, "operation": "delete"})["type"] == "error"
        assert alice.request(fetch, address)["payload"]["content_b64"] == photo
        restored.account_lifecycle_service.delete("u_bob", password="bob_pw")
        assert not restored.state.stories[story["story_id"]].likes and not restored.state.stories[story["story_id"]].views
        assert alice.request(viewers, address)["payload"]["total"] == 0
        restored.account_lifecycle_service.delete("u_alice", password="alice_pw")
        assert not restored.state.stories and not list(Path(attachment_dir).glob("story_*.bin"))
    assert not ServerApplication(attachment_dir=attachment_dir, **storage).state.stories


def verify_video(attachment_dir, **storage):
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, attachment_dir=attachment_dir, **storage)
    content = (Path(__file__).parent / "fixtures" / "story-blue.mp4").read_bytes()
    encoded = base64.b64encode(content).decode("ascii")
    payload = {"caption": "Synthetic clip", "audience": "selected", "selected_user_ids": ["u_bob"],
               "on_profile": True, "content_b64": encoded, "mime_type": "video/mp4"}
    publish = MessageType.STORY_PUBLISH_REQUEST
    media = MessageType.STORY_MEDIA_REQUEST
    photo = MessageType.STORY_PHOTO_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        error(alice, publish, {**payload, "content_b64": base64.b64encode(content[:-4]).decode("ascii")},
              "invalid_attachment_payload")
        error(alice, publish, {**payload, "mime_type": "video/webm"}, "invalid_attachment_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failed")):
            error(alice, publish, payload, "unknown")
        assert app.state.stories == {} and not list(Path(attachment_dir).glob("story_*.bin"))
        story = alice.request(publish, payload)["payload"]
        address = {"story_id": story["story_id"], "mark_viewed": True}
        assert story["mime_type"] == "video/mp4" and story["view_count"] == 0
        error(bob, photo, address, "invalid_attachment_payload")
        received = bob.request(media, address)["payload"]
        assert received["content_b64"] == encoded and received["mime_type"] == story["mime_type"]
        app.block_mute_service.block("u_alice", "u_bob")
        error(bob, media, address, "unknown_message")
        app.block_mute_service.unblock("u_alice", "u_bob")
    app = ServerApplication(clock=lambda: now, attachment_dir=attachment_dir, **storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert bob.request(media, address)["payload"] == received
        assert alice.request(MessageType.STORY_VIEWERS_REQUEST, address)["payload"]["total"] == 1
        alice.request(MessageType.STORY_MANAGE_REQUEST, {**address, "operation": "delete"})
        error(bob, media, address, "unknown_message")
        assert not list(Path(attachment_dir).glob("story_*.bin"))


def verify_replies(attachment_dir, **storage):
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    app.auth_service.register(username="reply_reader", password="reply_reader_pw",
                              display_name="Outsider", device_id="reply-test")
    reply = MessageType.STORY_REPLY_REQUEST
    details = MessageType.STORY_DETAILS_REQUEST
    formatted = {"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as outsider:
        alice.login("alice")
        bob.login("bob")
        outsider.login("reply_reader")
        story = alice.request(MessageType.STORY_PUBLISH_REQUEST, {
            "caption": "Story for selected contacts", "audience": "selected", "selected_user_ids": ["u_bob"],
            "content_b64": base64.b64encode(png()).decode("ascii"),
        })["payload"]
        reference = {"story_id": story["story_id"]}
        draft = {**reference, "text": "Hello from a story", "send_key": "a" * 32, "formatting": formatted}
        error(alice, reply, draft, "unknown_message")
        error(outsider, reply, draft, "unknown_message")
        error(outsider, details, reference, "unknown_message")
        error(bob, reply, {**draft, "send_key": "wrong"}, "invalid_input_payload")
        assert bob.request(details, reference)["payload"]["caption"] == story["caption"]
        record = app.state.conversations["conv_alice_bob"]
        count = len(record.messages)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failed")):
            error(bob, reply, draft, "unknown")
        assert len(record.messages) == count
        sent = bob.request(reply, draft)["payload"]
        assert sent["story_reply_to_id"] == story["story_id"] and sent["formatting"] == formatted
        assert alice.expect_delivery(sent["message_id"])["story_reply_to_id"] == story["story_id"]
        assert bob.request(reply, draft)["payload"] == sent and len(record.messages) == count + 1
        error(bob, reply, {**draft, "text": "Changed request"}, "invalid_input_payload")
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert bob.request(reply, draft)["payload"] == sent
        record = app.state.conversations[sent["conversation_id"]]
        assert len(record.messages) == count + 1
        alice.request(MessageType.STORY_MANAGE_REQUEST, {**reference, "operation": "delete"})
        error(bob, details, reference, "unknown_message")
        error(bob, reply, {**draft, "send_key": "b" * 32}, "unknown_message")
        assert record.messages[-1]["text"] == draft["text"]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-stories-") as directory:
        root = Path(directory)
        verify(root / "sqlite-blobs", db_file=str(root / "stories.sqlite"))
        print("[ok ] SQLite story visibility, original bytes, unique views, likes, expiry, archive and deletion")
        verify(root / "json-blobs", state_file=str(root / "stories.json"))
        print("[ok ] JSON story visibility, original bytes, unique views, likes, expiry, archive and deletion")
        verify_video(root / "sqlite-video", db_file=str(root / "video.sqlite"))
        verify_video(root / "json-video", state_file=str(root / "video.json"))
        print("[ok ] SQLite and JSON video stories, original bytes, validation, viewing permissions and restart")
        verify_replies(root / "sqlite-replies", db_file=str(root / "replies.sqlite"))
        verify_replies(root / "json-replies", state_file=str(root / "replies.json"))
        print("[ok ] SQLite and JSON story replies, private recipients, rich text, replay and deletion")
