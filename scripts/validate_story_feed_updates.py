"""Verify private Stories feed hints through real TCP, persistence and optional SDK."""

from __future__ import annotations

import argparse
import base64
from contextlib import ExitStack
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_contact_batch import sign_in
from scripts.validate_stories import png
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def request(peer: Peer, kind: MessageType, payload: dict, expected: str) -> dict:
    response = peer.request(kind, payload)
    assert response["type"] == expected, response.get("payload", {}).get("code")
    return response["payload"]


def check_events(peers: list[Peer], expected: set[str]) -> None:
    for peer in peers:
        request(peer, MessageType.CONTACT_LIST_REQUEST, {}, "contact_list_response")
        events = [row for row in peer.pending if row["type"] == "story_feed_changed"]
        assert len(events) == int(peer.actor in expected), (
            "Wrong private feed recipient/count", peer.actor, len(events), sorted(expected),
        )
        for event in events:
            assert event["session_id"] == peer.credential
            assert event["actor_user_id"] == peer.actor
            assert event["correlation_id"].startswith("push_")
            assert event["payload"] == {"user_id": peer.actor}, "Source details leaked in hint"
        peer.pending.clear()


def publish(peer: Peer, audience: str = "contacts", selected: list[str] | None = None) -> str:
    result = request(peer, MessageType.STORY_PUBLISH_REQUEST, {
        "content_b64": base64.b64encode(png()).decode("ascii"),
        "caption": "Owned feed fixture", "audience": audience,
        "selected_user_ids": selected or [], "duration_hours": 6, "on_profile": False,
    }, "story_updated")
    return result["story_id"]


def feed(peer: Peer) -> list[dict]:
    return request(peer, MessageType.STORY_LIST_REQUEST, {
        "owner_user_id": "", "section": "active",
    }, "story_list_response")["stories"]


def verify(storage: dict, attachment_dir: str) -> None:
    app = ServerApplication(attachment_dir=attachment_dir, **storage)
    watcher = app.auth_service.register(
        username="watcher", password="watcher_pw", display_name="Watcher",
        device_id="story-feed-seed",
    )["user_id"]
    with ExitStack() as stack:
        endpoint = stack.enter_context(local_server(app))
        peers = []
        for index, name in enumerate(("alice", "alice", "bob", "bob", "watcher")):
            peer = stack.enter_context(Peer(endpoint))
            sign_in(peer, name, "story-feed-" + str(index))
            peers.append(peer)
        alice, observer, bob, reader, hidden = peers
        for peer, target in ((alice, bob.actor), (bob, alice.actor), (hidden, alice.actor)):
            request(peer, MessageType.CONTACT_ADD, {"target_user_id": target}, "contact_list_response")
        check_events(peers, set())
        first = publish(alice)
        check_events(peers, {alice.actor, bob.actor})
        assert len(feed(bob)) == 1 and not feed(bob)[0]["viewed"]
        assert not feed(hidden), "Private audience leaked through feed"
        address = {"story_id": first, "mark_viewed": False}
        request(bob, MessageType.STORY_MEDIA_REQUEST, address, "story_media_response")
        check_events(peers, set())
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned read failure")):
            request(bob, MessageType.STORY_MEDIA_REQUEST, {**address, "mark_viewed": True}, "error")
        check_events(peers, set())
        assert not feed(reader)[0]["viewed"], "Failed read persisted"
        request(bob, MessageType.STORY_MEDIA_REQUEST, {**address, "mark_viewed": True}, "story_media_response")
        check_events(peers, {bob.actor})
        assert feed(reader)[0]["viewed"]
        request(bob, MessageType.STORY_MEDIA_REQUEST, {**address, "mark_viewed": True}, "story_media_response")
        check_events(peers, set())
        second = publish(alice)
        check_events(peers, {alice.actor, bob.actor})
        reaction = {"story_id": second, "liked": True}
        request(bob, MessageType.STORY_LIKE_REQUEST, reaction, "story_updated")
        check_events(peers, {bob.actor})
        for liked in (True, False):
            request(bob, MessageType.STORY_LIKE_REQUEST, {**reaction, "liked": liked}, "story_updated")
            check_events(peers, set())
        selected = publish(alice, "selected", [watcher])
        check_events(peers, {alice.actor, watcher})
        assert [row["story_id"] for row in feed(hidden)] == [selected]
        assert selected not in {row["story_id"] for row in feed(bob)}
        # A reader subscription and an author's contact audience are independent.
        request(bob, MessageType.CONTACT_REMOVE, {"target_user_id": alice.actor}, "contact_list_response")
        check_events(peers, {bob.actor})
        assert not feed(bob)
        request(bob, MessageType.CONTACT_ADD, {"target_user_id": alice.actor}, "contact_list_response")
        check_events(peers, {bob.actor})
        request(alice, MessageType.CONTACT_REMOVE, {"target_user_id": bob.actor}, "contact_list_response")
        check_events(peers, {bob.actor})
        assert not feed(bob)
        request(alice, MessageType.CONTACT_ADD, {"target_user_id": bob.actor}, "contact_list_response")
        check_events(peers, {bob.actor})
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned contact failure")):
            request(alice, MessageType.CONTACT_REMOVE, {"target_user_id": bob.actor}, "error")
        check_events(peers, set())
        assert len(feed(reader)) == 2, "Failed contact write changed audience"
        request(bob, MessageType.CONTACT_REMOVE_MANY, {
            "target_user_ids": [alice.actor],
        }, "contact_list_response")
        check_events(peers, {bob.actor})
        assert not feed(reader)
        request(bob, MessageType.CONTACT_ADD, {"target_user_id": alice.actor}, "contact_list_response")
        check_events(peers, {bob.actor})
        reverse = publish(bob)
        check_events(peers, {alice.actor, bob.actor})
        for kind in (MessageType.BLOCK_USER_REQUEST, MessageType.UNBLOCK_USER_REQUEST):
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned privacy failure")):
                request(alice, kind, {"target_user_id": bob.actor}, "error")
            check_events(peers, set())
            request(alice, kind, {"target_user_id": bob.actor}, "block_user_ack")
            check_events(peers, {alice.actor, bob.actor})
            request(alice, kind, {"target_user_id": bob.actor}, "error")
            check_events(peers, set())
        request(bob, MessageType.STORY_MANAGE_REQUEST, {
            "story_id": reverse, "operation": "delete",
        }, "story_updated")
        check_events(peers, {alice.actor, bob.actor})
        request(alice, MessageType.CONTACT_EDIT, {
            "target_user_id": bob.actor, "display_name": "Private alias",
        }, "contact_list_response")
        check_events(peers, set())
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned publish failure")):
            request(alice, MessageType.STORY_PUBLISH_REQUEST, {
                "content_b64": base64.b64encode(png()).decode("ascii"), "audience": "contacts",
            }, "error")
        check_events(peers, set())
        assert len(feed(observer)) == 3, "Failed publication left a ghost"
        request(alice, MessageType.STORY_MANAGE_REQUEST, {
            "story_id": first, "operation": "delete",
        }, "story_updated")
        check_events(peers, {alice.actor, bob.actor})
        request(alice, MessageType.STORY_MANAGE_REQUEST, {
            "story_id": first, "operation": "delete",
        }, "error")
        check_events(peers, set())
    reloaded = ServerApplication(attachment_dir=attachment_dir, **storage)
    with local_server(reloaded) as endpoint, Peer(endpoint) as bob, Peer(endpoint) as hidden:
        sign_in(bob, "bob", "story-feed-reload-reader")
        sign_in(hidden, "watcher", "story-feed-reload-hidden")
        rows = feed(bob)
        assert len(rows) == 1 and rows[0]["story_id"] == second and rows[0]["viewed"]
        assert [row["story_id"] for row in feed(hidden)] == [selected]


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk-exe", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="story-feed-updates-") as directory:
        root = Path(directory)
        for kind in ("json", "sqlite"):
            storage = {"state_file" if kind == "json" else "db_file": str(root / ("state." + kind))}
            verify(storage, str(root / ("media-" + kind)))
        if args.sdk_exe:
            app = ServerApplication(db_file=str(root / "sdk.sqlite"), attachment_dir=str(root / "sdk-media"))
            for owner, target in (("u_alice", "u_bob"), ("u_bob", "u_alice")):
                app.contacts_service.add(owner_user_id=owner, target_user_id=target)
            photo = root / "sdk.png"
            photo.write_bytes(png())
            with local_server(app) as endpoint:
                subprocess.run([str(args.sdk_exe.resolve()), endpoint[0], str(endpoint[1]),
                                str(photo)], check=True, timeout=45)
    print("Private Stories feed TCP JSON/SQLite privacy/rollback/reload and requested SDK checks passed")


if __name__ == "__main__":
    main()
