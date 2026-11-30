"""Verify story visibility, bytes, expiry and account cleanup over live TCP."""
from __future__ import annotations

import base64
import struct
import sys
import tempfile
import zlib
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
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
        restored.account_lifecycle_service.delete("u_alice", password="alice_pw")
        assert not restored.state.stories and not list(Path(attachment_dir).glob("story_*.bin"))
    assert not ServerApplication(attachment_dir=attachment_dir, **storage).state.stories


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-stories-") as directory:
        root = Path(directory)
        verify(root / "sqlite-blobs", db_file=str(root / "stories.sqlite"))
        print("[ok ] SQLite story visibility, original bytes, unique views, likes, expiry, archive and deletion")
        verify(root / "json-blobs", state_file=str(root / "stories.json"))
        print("[ok ] JSON story visibility, original bytes, unique views, likes, expiry, archive and deletion")
