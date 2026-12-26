"""Check Story album ordering, private entries and durable edits over TCP."""
import base64
from copy import deepcopy
from pathlib import Path
import sys
import time
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_stories import png
from scripts.validate_story_archive import archive_rows, seed_archive
from scripts.validate_story_management import request
from scripts.validate_server_entrypoint import cli_server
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
    catalogue = verify_candidates(storage, media)
    return dict(passed=True, none=True, foreign_only=True, active_only=True, hidden=True,
        expired_only=True, deleted_last=True, existing_empty=True, legacy_title48=True,
        unchanged_no_save=True, restart=True, album_candidates=catalogue["passed"])


def candidate_rows(peer: Peer) -> list[dict]:
    rows = []
    cursor = ""
    cursors = set()
    while True:
        page = request(peer, MessageType.STORY_LIST_REQUEST, {
            "owner_user_id": peer.actor, "section": "album_candidates", "before": cursor,
        }, "story_list_response")
        assert len(page["stories"]) <= 50
        assert "pin_limit" not in page and "pinned_count" not in page
        assert all(row["owner_user_id"] == peer.actor for row in page["stories"])
        rows.extend(page["stories"])
        cursor = page["next_before"]
        if not cursor:
            break
        assert cursor not in cursors
        cursors.add(cursor)
    assert len({row["story_id"] for row in rows}) == len(rows)
    keys = [(row["created_at_ms"], row["story_id"]) for row in rows]
    assert keys == sorted(keys, reverse=True)
    return rows


def verify_candidates(storage: dict[str, str], media: Path) -> dict:
    """Use real TCP and existing owned publication-clock fixture, never fake rows."""
    app = ServerApplication(**storage, attachment_dir=str(media))
    listing = MessageType.STORY_LIST_REQUEST
    mutate = MessageType.STORY_ALBUM_MUTATE_REQUEST
    public = {"caption": "Own candidate", "content_b64": base64.b64encode(png()).decode("ascii"),
              "audience": "public", "on_profile": True}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        empty = alice.request(MessageType.STORY_ALBUMS_REQUEST, {})["payload"]
        if not empty["albums"]:
            empty = request(alice, mutate, {"operation": "create", "revision": empty["revision"],
                "title": "L" * 48, "story_ids": []}, "story_albums_response")
        album = empty["albums"][0]
        assert album["title"] == "L" * 48
        if not any(story.owner_user_id == alice.actor for story in app.state.stories.values()):
            assert candidate_rows(alice) == []
        public_id = request(alice, MessageType.STORY_PUBLISH_REQUEST, public, "story_updated")["story_id"]
        hidden = request(alice, MessageType.STORY_PUBLISH_REQUEST,
            {**public, "audience": "only_me", "on_profile": False}, "story_updated")["story_id"]
        expired = seed_archive(app, alice, 52)
        foreign = request(bob, MessageType.STORY_PUBLISH_REQUEST,
            {**public, "audience": "only_me", "on_profile": False}, "story_updated")["story_id"]
        original_stories = deepcopy(app.state.stories)
        original_reads = deepcopy(app.state.story_read_boundaries)
        rows = candidate_rows(alice)
        own_ids = {key for key, story in original_stories.items() if story.owner_user_id == alice.actor}
        assert len(rows) > 50 and {row["story_id"] for row in rows} == own_ids
        assert {hidden, public_id, *expired} <= own_ids and foreign not in own_ids
        assert any(not row["on_profile"] for row in rows)
        now = int(time.time() * 1000)
        assert any(row["expires_at_ms"] <= now for row in rows)
        assert any(row["expires_at_ms"] > now for row in rows)
        projections = {section: request(alice, listing, {"owner_user_id": alice.actor, "section": section},
            "story_list_response") for section in ("active", "profile", "archive")}
        assert all(row["expires_at_ms"] > now for row in projections["active"]["stories"])
        assert all(row["on_profile"] for row in projections["profile"]["stories"])
        assert all(row["expires_at_ms"] <= now for row in projections["archive"]["stories"])
        error(bob, listing, {"owner_user_id": alice.actor, "section": "album_candidates"},
            "conversation_access_denied")
        error(alice, listing, {"owner_user_id": bob.actor, "section": "album_candidates"},
            "conversation_access_denied")
        error(alice, listing, {"section": "album_candidates"}, "invalid_input_payload")
        for cursor in (7, "bad-cursor", "0.short", "x" * 65):
            error(alice, listing, {"owner_user_id": alice.actor, "section": "album_candidates", "before": cursor},
                "invalid_input_payload")
        with Peer(endpoint) as unauthenticated:
            error(unauthenticated, listing, {"owner_user_id": alice.actor, "section": "album_candidates"},
                "invalid_session")
        bob_rows = candidate_rows(bob)
        assert foreign in {row["story_id"] for row in bob_rows}
        assert own_ids.isdisjoint(row["story_id"] for row in bob_rows)
        other = request(alice, mutate, {"operation": "create", "revision": empty["revision"],
            "title": "Unrelated", "story_ids": [public_id]}, "story_albums_response")
        selected = [expired[-1], hidden, expired[0]]
        update = {"operation": "update", "album_id": album["album_id"], "revision": other["revision"],
                  "title": album["title"], "story_ids": selected}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned candidate-save failure")):
            error(alice, mutate, update, "unknown")
        assert alice.request(MessageType.STORY_ALBUMS_REQUEST, {})["payload"] == other
        changed = request(alice, mutate, update, "story_albums_response")
        assert changed["revision"] == other["revision"] + 1
        assert changed["albums"][1:] == other["albums"][1:]
        assert changed["albums"][0]["title"] == album["title"]
        assert [row["story_id"] for row in changed["albums"][0]["stories"]] == selected
        same = {**update, "revision": changed["revision"]}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned candidate no-op sentinel")) as save:
            assert request(alice, mutate, same, "story_albums_response") == changed
            save.assert_not_called()
        assert candidate_rows(alice) == rows
        assert app.state.stories == original_stories and app.state.story_read_boundaries == original_reads
        assert {section: request(alice, listing, {"owner_user_id": alice.actor, "section": section},
            "story_list_response") for section in projections} == projections
    restored = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert candidate_rows(alice) == rows
        assert alice.request(MessageType.STORY_ALBUMS_REQUEST, {})["payload"] == changed
    return dict(passed=True, rows=rows, albums=changed, paging50=True, private_hidden_expired=True,
        owner_only=True, projections_unchanged=True, full_title48=True, ordered_members=True,
        media_reads_unchanged=True, no_op_rollback=True, restart=True)


def verify_candidates_cli(root: Path, kind: str) -> None:
    root.mkdir()
    storage = {"state_file" if kind == "json" else "db_file":
               str(root / ("state.json" if kind == "json" else "state.sqlite3"))}
    expected = verify_candidates(storage, root / "blobs")
    evidence = root / "evidence"
    evidence.mkdir()
    pids = []
    for index in range(2):
        with cli_server(root, evidence, kind + "-candidates-" + str(index), kind, None) as (process, endpoint):
            pids.append(process.pid)
            with Peer(endpoint) as alice:
                alice.login("alice")
                assert candidate_rows(alice) == expected["rows"]
                assert alice.request(MessageType.STORY_ALBUMS_REQUEST, {})["payload"] == expected["albums"]
        assert process.poll() is not None
    assert len(set(pids)) == 2



if __name__ == "__main__":
    with TemporaryDirectory(prefix="story-albums-") as tmp:
        verify(db_file=str(Path(tmp) / "albums.sqlite"))
        verify(state_file=str(Path(tmp) / "albums.json"))
        verify_presence({"db_file": str(Path(tmp) / "presence.sqlite")}, Path(tmp) / "media-sqlite")
        verify_presence({"state_file": str(Path(tmp) / "presence.json")}, Path(tmp) / "media-json")
        for kind in ("json", "sqlite"):
            verify_candidates_cli(Path(tmp) / ("candidates-cli-" + kind), kind)
    print("[ok] Story album ownership, ordering, visibility, stale writes, rollback and restart")
