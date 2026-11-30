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


if __name__ == "__main__":
    with TemporaryDirectory(prefix="story-albums-") as tmp:
        verify(db_file=str(Path(tmp) / "albums.sqlite"))
        verify(state_file=str(Path(tmp) / "albums.json"))
    print("[ok] Story album ownership, ordering, visibility, stale writes, rollback and restart")
