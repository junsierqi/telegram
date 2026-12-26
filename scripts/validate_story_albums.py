"""Check Story album ordering, private entries and durable edits over TCP."""
import base64
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_stories import png
from scripts.validate_story_archive import archive_rows, seed_archive
from scripts.validate_story_management import request
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    app = ServerApplication(**storage)
    get = MessageType.STORY_ALBUMS_REQUEST
    mutate = MessageType.STORY_ALBUM_MUTATE_REQUEST
    manage = MessageType.STORY_MANAGE_REQUEST
    public = {"caption": "Visible photo", "content_b64": base64.b64encode(png()).decode("ascii"),
              "audience": "public", "on_profile": True}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        publish = MessageType.STORY_PUBLISH_REQUEST
        visible = alice.request(publish, public)["payload"]["story_id"]
        private = alice.request(publish, {**public, "audience": "only_me"})["payload"]["story_id"]
        unrelated = bob.request(publish, public)["payload"]["story_id"]
        draft = {"operation": "create", "revision": 0, "title": "Our recent stories", "story_ids": [visible, private]}
        error(bob, mutate, {**draft, "owner_user_id": "u_alice"}, "invalid_input_payload")
        error(alice, mutate, {**draft, "story_ids": [unrelated]}, "invalid_input_payload")
        error(alice, mutate, {**draft, "story_ids": [visible, visible]}, "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failure")):
            error(alice, mutate, draft, "unknown")
        assert not alice.request(get, {})["payload"]["albums"]
        created = alice.request(mutate, draft)["payload"]
        album, = created["albums"]
        assert [item["story_id"] for item in album["stories"]] == [visible, private]
        assert created["can_edit"] and created["revision"] == 1
        target = {"owner_user_id": "u_alice"}
        outsider = bob.request(get, target)["payload"]
        assert not outsider["can_edit"] and outsider["revision"] == 0 and len(outsider["albums"]) == 1
        assert [item["story_id"] for item in outsider["albums"][0]["stories"]] == [visible]
        address = {"album_id": album["album_id"]}
        error(alice, mutate, {**draft, **address, "operation": "update"}, "story_album_conflict")
        renamed = alice.request(mutate, {**draft, **address, "operation": "update", "revision": 1,
                                       "title": "Edited stories", "story_ids": [private, visible]})["payload"]
        assert renamed["albums"][0]["title"] == "Edited stories"
        assert [item["story_id"] for item in renamed["albums"][0]["stories"]] == [private, visible]
        alice.request(manage, {"story_id": visible, "operation": "remove_from_profile"})
        assert not bob.request(get, target)["payload"]["albums"]
        alice.request(manage, {"story_id": visible, "operation": "add_to_profile"})
        assert bob.request(get, target)["payload"]["albums"]
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"]["albums"] == renamed["albums"]
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failure")):
            error(alice, manage, {"story_id": visible, "operation": "delete"}, "unknown")
        assert alice.request(get, {})["payload"]["revision"] == 2 and bob.request(get, target)["payload"]["albums"]
        alice.request(manage, {"story_id": visible, "operation": "delete"})
        current = alice.request(get, {})["payload"]
        assert current["revision"] == 3
        assert [item["story_id"] for item in current["albums"][0]["stories"]] == [private]
        assert not bob.request(get, target)["payload"]["albums"]
        assert not alice.request(mutate, {**address, "operation": "delete", "revision": 3})["payload"]["albums"]
        assert private in app.state.stories


def verify_presence(storage: dict[str, str], media: Path) -> dict[str, bool]:
    """Check derived own availability without changing published CRUD/title rules."""
    app = ServerApplication(**storage, attachment_dir=str(media))
    get = MessageType.STORY_ALBUMS_REQUEST
    mutate = MessageType.STORY_ALBUM_MUTATE_REQUEST
    publish = MessageType.STORY_PUBLISH_REQUEST
    manage = MessageType.STORY_MANAGE_REQUEST
    public = {"caption": "Own album availability", "content_b64": base64.b64encode(png()).decode("ascii"),
              "audience": "public", "on_profile": True}
    title = "L" * 48
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"]["has_own_stories"] is False
        empty = request(alice, mutate, {"operation": "create", "revision": 0,
            "title": title, "story_ids": []}, "story_albums_response")
        album, = empty["albums"]
        assert empty["has_own_stories"] is False and album["title"] == title
        unchanged = {"operation": "update", "album_id": album["album_id"], "revision": 1,
                     "title": title, "story_ids": []}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned unchanged sentinel")) as save:
            assert request(alice, mutate, unchanged, "story_albums_response") == empty
            save.assert_not_called()
        request(bob, publish, public, "story_updated")
        assert alice.request(get, {})["payload"]["has_own_stories"] is False
        assert bob.request(get, {})["payload"]["has_own_stories"] is True
        assert alice.request(get, {"owner_user_id": "u_bob"})["payload"]["has_own_stories"] is False
        active = request(alice, publish, public, "story_updated")["story_id"]
        assert alice.request(get, {})["payload"]["has_own_stories"] is True
        assert archive_rows(alice) == []
        request(alice, manage, {"story_id": active, "operation": "remove_from_profile"}, "story_updated")
        assert alice.request(get, {})["payload"]["has_own_stories"] is True
        assert not request(alice, MessageType.STORY_LIST_REQUEST,
            {"owner_user_id": alice.actor, "section": "profile"}, "story_list_response")["stories"]
        request(alice, manage, {"story_id": active, "operation": "delete"}, "story_updated")
        assert alice.request(get, {})["payload"] == empty
        expired, = seed_archive(app, alice, 1)
        assert alice.request(get, {})["payload"]["has_own_stories"] is True
        assert [row["story_id"] for row in archive_rows(alice)] == [expired]
        assert not request(alice, MessageType.STORY_LIST_REQUEST,
            {"owner_user_id": alice.actor, "section": "active"}, "story_list_response")["stories"]
        request(alice, manage, {"story_id": expired, "operation": "delete"}, "story_updated")
        assert alice.request(get, {})["payload"] == empty
        hidden = request(alice, publish, {**public, "on_profile": False}, "story_updated")["story_id"]
        expected = alice.request(get, {})["payload"]
        assert expected["has_own_stories"] is True
        assert bob.request(get, {"owner_user_id": "u_alice"})["payload"]["has_own_stories"] is False
    restored = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(get, {})["payload"] == expected
        rows = request(alice, MessageType.STORY_LIST_REQUEST,
            {"owner_user_id": alice.actor, "section": "active"}, "story_list_response")["stories"]
        assert [row["story_id"] for row in rows] == [hidden] and not rows[0]["on_profile"]
        assert expected["revision"] == 1 and expected["albums"] == empty["albums"]
    return dict(passed=True, none=True, foreign_only=True, active_only=True, hidden=True,
        expired_only=True, deleted_last=True, existing_empty=True, legacy_title48=True,
        unchanged_no_save=True, restart=True)


if __name__ == "__main__":
    with TemporaryDirectory(prefix="story-albums-") as tmp:
        verify(db_file=str(Path(tmp) / "albums.sqlite"))
        verify(state_file=str(Path(tmp) / "albums.json"))
        verify_presence({"db_file": str(Path(tmp) / "presence.sqlite")}, Path(tmp) / "media-sqlite")
        verify_presence({"state_file": str(Path(tmp) / "presence.json")}, Path(tmp) / "media-json")
    print("[ok] Story album ownership, ordering, visibility, stale writes, rollback and restart")
