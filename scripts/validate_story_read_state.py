"""Verify durable Story read boundaries separately from actual views and media."""

from __future__ import annotations

import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack, closing
from copy import deepcopy
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import threading
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_contact_batch import seed_users, sign_in
from scripts.validate_story_feed_updates import check_events, request
from scripts.validate_stories import png
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.repositories import POSTGRES_SCHEMA_VERSION, PostgresStateRepository


def publish(peer: Peer, audience: str = "contacts") -> dict:
    return request(peer, MessageType.STORY_PUBLISH_REQUEST, {
        "content_b64": base64.b64encode(png()).decode("ascii"), "audience": audience,
        "duration_hours": 6, "on_profile": False, "caption": "Actual ordered read fixture",
    }, "story_updated")


def listed(peer: Peer, owner: str) -> list[dict]:
    result = request(peer, MessageType.STORY_LIST_REQUEST, {
        "owner_user_id": owner, "section": "active",
    }, "story_list_response")
    assert not result["next_before"], "Owned read fixture unexpectedly needs another page"
    return sorted(result["stories"], key=lambda row: row["publication_order"])


def receipt(peer: Peer, story_id: str, record_view: object, expected: str = "story_updated") -> dict:
    return request(peer, MessageType.STORY_READ_REQUEST, {
        "story_id": story_id, "record_view": record_view,
    }, expected)


def private_state(app: ServerApplication) -> tuple:
    return deepcopy((app.state.stories, app.state.story_source_orders, app.state.story_read_boundaries))


def verify(storage: dict, media: Path) -> None:
    # Frozen wall-clock intentionally proves source order does not depend on
    # UUID lexical order or distinct millisecond timestamps.
    app = ServerApplication(clock=lambda: 1_800_000_000, attachment_dir=str(media), **storage)
    ids = seed_users(app)
    with ExitStack() as stack:
        endpoint = stack.enter_context(local_server(app))
        peers = []
        for index, name in enumerate(("alice", "alice", "bob", "bob", "carol")):
            peer = stack.enter_context(Peer(endpoint))
            sign_in(peer, name, "read-boundary-" + str(index))
            peers.append(peer)
        alice, author, bob, reader, carol = peers
        for peer, target in ((alice, bob.actor), (bob, alice.actor), (bob, carol.actor)):
            request(peer, MessageType.CONTACT_ADD, {"target_user_id": target}, "contact_list_response")
        check_events(peers, set())
        rows = [publish(alice) for _ in range(3)]
        # Publication emits three legitimate events; discard them through a
        # barrier before checking the one-operation invalidation contract.
        for peer in peers:
            request(peer, MessageType.CONTACT_LIST_REQUEST, {}, "contact_list_response")
            peer.pending.clear()
        assert [row["publication_order"] for row in rows] == [1, 2, 3]
        assert len({row["created_at_ms"] for row in rows}) == 1
        with patch.object(app.stories_service._blobs, "get", side_effect=AssertionError("Receipt fetched media")) as blobs:
            acknowledged = receipt(bob, rows[1]["story_id"], False)
            assert acknowledged["read"] and not acknowledged["viewed"] and "content_b64" not in acknowledged
            assert acknowledged["view_count"] == -1 and acknowledged["audience"] == ""
            blobs.assert_not_called()
        check_events(peers, {bob.actor})
        actual = listed(reader, alice.actor)
        assert [row["read"] for row in actual] == [True, True, False]
        assert not any(row["viewed"] for row in actual)
        assert all(not story.views for story in app.state.stories.values())
        original = private_state(app)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned read write failure")):
            receipt(bob, rows[2]["story_id"], True, "error")
        assert private_state(app) == original, "Failed boundary/view update retained staged state"
        check_events(peers, set())
        for value in ("true", 0, None, [], {}):
            receipt(bob, rows[2]["story_id"], value, "error")
        check_events(peers, set())
        assert private_state(app) == original
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("No-op must not save")) as saves:
            assert receipt(bob, rows[0]["story_id"], False)["read"]
            assert receipt(bob, rows[1]["story_id"], False)["read"]
            assert receipt(alice, rows[2]["story_id"], True)["read"]
            saves.assert_not_called()
        check_events(peers, set())
        assert receipt(bob, rows[1]["story_id"], True)["viewed"]
        check_events(peers, set())  # Actual view changed, read boundary did not.
        assert [row["view_count"] for row in listed(author, alice.actor)] == [0, 1, 0]
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Repeated view must not save")) as saves:
            assert receipt(bob, rows[1]["story_id"], True)["viewed"]
            saves.assert_not_called()
        check_events(peers, set())

        entered = threading.Event()
        release = threading.Event()
        snapshot_started = threading.Event()
        snapshot_finished = threading.Event()
        save = app.state.save_runtime_state

        def fail_staged_write() -> None:
            if not entered.is_set():
                entered.set()
                assert release.wait(5), "Owned concurrent write fixture was not released"
                raise OSError("Owned paused receipt failure")
            save()

        def independent_snapshot() -> None:
            snapshot_started.set()
            app.state.save_runtime_state()
            snapshot_finished.set()

        with ThreadPoolExecutor(max_workers=2) as executor:
            with patch.object(app.state, "save_runtime_state", side_effect=fail_staged_write):
                failed = executor.submit(receipt, bob, rows[2]["story_id"], True, "error")
                assert entered.wait(5)
                other = executor.submit(independent_snapshot)
                assert snapshot_started.wait(5)
                try:
                    assert not snapshot_finished.wait(0.1), "Another snapshot published staged receipt state"
                finally:
                    release.set()
                failed.result(timeout=5)
                other.result(timeout=5)
        assert app.state.story_read_boundaries[(bob.actor, alice.actor)] == 2
        assert bob.actor not in app.state.stories[rows[2]["story_id"]].views
        check_events(peers, set())
        cold = ServerApplication(clock=lambda: 1_800_000_000, attachment_dir=str(media), **storage)
        assert cold.state.story_read_boundaries[(bob.actor, alice.actor)] == 2
        assert bob.actor not in cold.state.stories[rows[2]["story_id"]].views

        assert receipt(bob, rows[2]["story_id"], False)["read"]
        check_events(peers, {bob.actor})
        request(alice, MessageType.STORY_MANAGE_REQUEST, {
            "story_id": rows[2]["story_id"], "operation": "delete",
        }, "story_updated")
        check_events(peers, {alice.actor, bob.actor})
        fresh = publish(alice)
        assert fresh["publication_order"] == 4
        check_events(peers, {alice.actor, bob.actor})
        assert not listed(reader, alice.actor)[-1]["read"], "New publication inherited the deleted ordinal"
        assert receipt(bob, fresh["story_id"], False)["read"]
        check_events(peers, {bob.actor})
        for row in (rows[0], rows[1], fresh):
            request(alice, MessageType.STORY_MANAGE_REQUEST, {
                "story_id": row["story_id"], "operation": "delete",
            }, "story_updated")
            check_events(peers, {alice.actor, bob.actor})
        assert app.state.story_source_orders[alice.actor] == 4
        assert app.state.story_read_boundaries[(bob.actor, alice.actor)] == 4
        newest = publish(alice)
        assert newest["publication_order"] == 5 and not listed(reader, alice.actor)[0]["read"]
        check_events(peers, {alice.actor, bob.actor})

        hidden = publish(carol)
        public = publish(carol, "public")
        for peer in peers:
            request(peer, MessageType.CONTACT_LIST_REQUEST, {}, "contact_list_response")
            peer.pending.clear()
        receipt(bob, hidden["story_id"], False, "error")
        assert receipt(bob, public["story_id"], False)["read"]
        check_events(peers, {bob.actor})
        assert [row["story_id"] for row in listed(reader, carol.actor)] == [public["story_id"]]
        request(carol, MessageType.CONTACT_ADD, {"target_user_id": bob.actor}, "contact_list_response")
        check_events(peers, {bob.actor})
        granted = listed(reader, carol.actor)
        assert all(row["read"] and not row["viewed"] for row in granted)
        assert [row["view_count"] for row in listed(carol, carol.actor)] == [0, 0]
        receipt(alice, public["story_id"], True)
        check_events(peers, set())  # Alice does not subscribe to Carol's active feed.
        before_delete = private_state(app)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned account delete failure")):
            request(alice, MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"}, "error")
        assert private_state(app) == before_delete
        check_events(peers, set())
        request(alice, MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"}, "account_delete_response")
        # The deleted account's authenticated barrier is no longer valid.
        check_events([bob, reader, carol], {bob.actor})
        assert "u_alice" not in app.state.story_source_orders
        assert not any("u_alice" in key for key in app.state.story_read_boundaries)
        assert "u_alice" not in app.state.stories[public["story_id"]].views
    cold = ServerApplication(clock=lambda: 1_800_000_000, attachment_dir=str(media), **storage)
    assert "u_alice" not in cold.state.users and "u_alice" not in cold.state.story_source_orders
    assert not any("u_alice" in key for key in cold.state.story_read_boundaries)
    assert cold.state.story_read_boundaries[(ids["bob"], ids["carol"])] == 2


def verify_legacy(root: Path, kind: str) -> None:
    path = root / ("legacy." + kind)
    storage = {"state_file" if kind == "json" else "db_file": str(path)}
    media = root / ("legacy-media-" + kind)
    clock = [1_800_000_000]
    app = ServerApplication(clock=lambda: clock[0], attachment_dir=str(media), **storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        items = []
        for _ in range(3):
            items.append(publish(alice, "public"))
            clock[0] += 1
    payload = app.state._runtime_payload()
    payload.pop("story_source_orders")
    payload.pop("story_read_boundaries")
    for index, item in enumerate(payload["stories"]):
        item.pop("publication_order")
        item["views"] = {"u_bob": 1_800_000_001_000} if index == 1 else {}
    if kind == "json":
        path.write_text(json.dumps(payload), encoding="utf-8")
    else:
        assert path.resolve().is_relative_to(root.resolve())
        with closing(sqlite3.connect(path)) as connection, connection:
            connection.execute("DELETE FROM story_source_orders")
            connection.execute("DELETE FROM story_read_boundaries")
            connection.executemany("UPDATE stories SET payload = ? WHERE story_id = ?", [
                (json.dumps(item), item["story_id"]) for item in payload["stories"]
            ])
    migrated = ServerApplication(clock=lambda: clock[0], attachment_dir=str(media), **storage)
    assert migrated.state.story_source_orders["u_alice"] == 3
    assert migrated.state.story_read_boundaries[("u_bob", "u_alice")] == 2
    with local_server(migrated) as endpoint, Peer(endpoint) as bob, Peer(endpoint) as alice:
        bob.login("bob")
        alice.login("alice")
        actual = listed(bob, "u_alice")
        assert [row["publication_order"] for row in actual] == [1, 2, 3]
        assert [row["read"] for row in actual] == [True, True, False]
        assert [row["viewed"] for row in actual] == [False, True, False]
        assert publish(alice, "public")["publication_order"] == 4
    reloaded = ServerApplication(clock=lambda: clock[0], attachment_dir=str(media), **storage)
    assert reloaded.state.story_source_orders["u_alice"] == 4
    assert reloaded.state.story_read_boundaries[("u_bob", "u_alice")] == 2
    assert sum(bool(story.views) for story in reloaded.state.stories.values()) == 1


def verify_postgres_mapping() -> None:
    # This fixture checks emitted SQL/data mappings only. It is deliberately
    # separate from actual PostgreSQL acceptance, which needs an owned DSN.
    class Cursor:
        def __init__(self, schema_version: int) -> None:
            self.last = ""
            self.commands = []
            self.schema_version = schema_version

        def __enter__(self):
            return self

        def __exit__(self, *_):
            return False

        def execute(self, sql, params=None):
            self.last = " ".join(sql.split())
            self.commands.append((self.last, params))
            if self.last.startswith("INSERT INTO schema_migrations "):
                self.schema_version = max(self.schema_version, params[0])

        def executemany(self, sql, rows):
            self.commands.append((" ".join(sql.split()), list(rows)))

        def fetchone(self):
            if "MAX(version)" in self.last:
                return (self.schema_version,)
            if "runtime_snapshots" in self.last:
                return ({},)
            return None

        def fetchall(self):
            if self.last.endswith("FROM users"):
                user = {
                    "user_id": "u_alice", "username": "alice", "password_hash": "unused",
                    "display_name": "Alice Fixture", "two_fa_secret": "",
                    "avatar_attachment_id": "", "email": "", "bio": "",
                    "profile_username": None, "profile_photos": "[]",
                    "profile_photo_revision": 0, "personal_channel_id": "",
                    "personal_channel_revision": 0, "first_name": "Alice", "last_name": "Fixture",
                }
                assert self.last.startswith("SELECT ")
                columns = self.last.removeprefix("SELECT ").removesuffix(" FROM users")
                columns = [column.strip() for column in columns.split(",")]
                assert len(columns) == len(user) and set(columns) == set(user)
                return [tuple(user[column] for column in columns)]
            if "FROM story_source_orders" in self.last:
                return [("u_alice", 5)]
            if "FROM story_read_boundaries" in self.last:
                return [("u_bob", "u_alice", 3)]
            return []

    class Connection:
        def __init__(self, cursor):
            self.instance = cursor

        def __enter__(self):
            return self

        def __exit__(self, *_):
            return False

        def cursor(self):
            return self.instance

    for initial_version in (37, POSTGRES_SCHEMA_VERSION):
        cursor = Cursor(initial_version)
        repository = PostgresStateRepository("fixture-only-no-connection")
        with patch.object(repository, "_connect", return_value=Connection(cursor)):
            repository.save({"story_source_orders": {"u_alice": 5}, "story_read_boundaries": [
                {"viewer_user_id": "u_bob", "owner_user_id": "u_alice", "last_order": 3},
            ]})
            loaded = repository.load()
            assert repository.schema_version() == POSTGRES_SCHEMA_VERSION
        assert any(sql.startswith("INSERT INTO schema_migrations ")
                   and rows[0] == POSTGRES_SCHEMA_VERSION for sql, rows in cursor.commands)
        assert loaded["story_source_orders"] == {"u_alice": 5}
        assert loaded["users"][0]["first_name"] == "Alice"
        assert loaded["users"][0]["last_name"] == "Fixture"
        assert loaded["story_read_boundaries"] == [
            {"viewer_user_id": "u_bob", "owner_user_id": "u_alice", "last_order": 3},
        ]
        assert any("INSERT INTO story_source_orders" in sql and rows == [("u_alice", 5)]
                   for sql, rows in cursor.commands)
        assert any("INSERT INTO story_read_boundaries" in sql and rows == [("u_bob", "u_alice", 3)]
                   for sql, rows in cursor.commands)
    print("[ok] fixture-only legacy37/current PostgreSQL metadata and exact Story SQL mappings; physical database acceptance pending")


def verify_sdk(root: Path, binary: Path) -> None:
    modes = ("happy", "legacy", "bad-read", "bad-order-bool", "bad-order-fraction",
             "bad-order-negative", "bad-receipt-read", "bad-receipt-id")
    for mode in modes:
        folder = root / ("sdk-" + mode)
        folder.mkdir()
        app = ServerApplication(db_file=str(folder / "state.sqlite"), attachment_dir=str(folder / "media"))
        for owner, target in (("u_alice", "u_bob"), ("u_bob", "u_alice")):
            app.contacts_service.add(owner_user_id=owner, target_user_id=target)
        original = app.dispatch

        def dispatch(message, **kwargs):
            response = original(message, **kwargs)
            if message.get("actor_user_id") != "u_bob":
                return response
            rows = response.get("payload", {}).get("stories", [])
            if message["type"] == MessageType.STORY_LIST_REQUEST:
                for row in rows:
                    if mode == "legacy":
                        row.pop("read", None)
                        row.pop("publication_order", None)
                    elif mode == "bad-read":
                        row["read"] = "true"
                    elif mode.startswith("bad-order-"):
                        row["publication_order"] = {
                            "bad-order-bool": True, "bad-order-fraction": 1.5, "bad-order-negative": -1,
                        }[mode]
            if message["type"] == MessageType.STORY_READ_REQUEST:
                if mode == "bad-receipt-read":
                    response["payload"]["read"] = "true"
                elif mode == "bad-receipt-id":
                    response["payload"]["story_id"] = "story_" + "f" * 32
            return response

        photo = folder / "photo.png"
        photo.write_bytes(png())
        with local_server(app) as endpoint, patch.object(app, "dispatch", side_effect=dispatch):
            subprocess.run([str(binary.resolve()), endpoint[0], str(endpoint[1]), str(photo), mode],
                           check=True, timeout=60)
        print("[ok] actual static SDK " + mode, flush=True)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk-exe", type=Path)
    parser.add_argument("--pg-dsn", help="Owned PostgreSQL connection; creates and cleans its own schema")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="story-read-state-") as directory:
        root = Path(directory)
        for kind in ("json", "sqlite"):
            storage = {"state_file" if kind == "json" else "db_file": str(root / ("state." + kind))}
            verify(storage, root / ("media-" + kind))
            verify_legacy(root, kind)
            print("[ok] actual TCP " + kind + " read/view/privacy/rollback/migration/high-water/delete/reload", flush=True)
        verify_postgres_mapping()
        if args.pg_dsn:
            from scripts.validate_message_send_idempotency import disposable_pg_schema

            with disposable_pg_schema(args.pg_dsn) as scoped_dsn:
                verify({"pg_dsn": scoped_dsn}, root / "media-postgres")
            print("[ok] actual TCP PostgreSQL read/view/privacy/rollback/high-water/delete/reload; owned schema cleaned", flush=True)
        else:
            print("[unverified] physical PostgreSQL was not requested; use --pg-dsn", flush=True)
        if args.sdk_exe:
            verify_sdk(root, args.sdk_exe)
    print("Story read-state requested checks passed; full playback remains separate")


if __name__ == "__main__":
    main()
