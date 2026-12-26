"""Verify real own-archive APIs, independent profile membership and durable replay.

Past publication time and staged-save failure are explicit owned fixtures. All
requests use the actual authenticated TCP service; process replacement uses its
public CLI. PostgreSQL is opt-in and receives a unique disposable schema.
"""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
import json
from pathlib import Path
import sys
import tempfile
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_server_entrypoint import cli_server
from scripts.validate_stories import png
from scripts.validate_story_management import acknowledge, batch, domain_state, reject, request
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T
from server.server.services.story_management_receipts import FEATURE_KEY


def seed_archive(app: ServerApplication, peer: Peer, count: int = 3, *,
                 mixed: bool = True, video: bool = False) -> list[str]:
    clock = [int(time.time() * 1000) - 12 * 3600_000]

    def past_publication() -> int:
        clock[0] += 1000
        return clock[0]

    identifiers = []
    with patch.object(app.stories_service, "_now", side_effect=past_publication):
        for index in range(count):
            is_video = video and index == count - 1
            contents = (ROOT / "scripts/fixtures/story-blue.mp4").read_bytes() if is_video else png()
            item = request(peer, T.STORY_PUBLISH_REQUEST, {
                "caption": "Owned archive " + str(index), "audience": "only_me",
                "on_profile": not mixed or index % 2 == 1, "duration_hours": 6,
                "mime_type": "video/mp4" if is_video else "image/png",
                "content_b64": base64.b64encode(contents).decode("ascii"),
            }, "story_updated")
            identifiers.append(item["story_id"])
    return identifiers


def archive_rows(peer: Peer) -> list[dict]:
    rows = []
    cursor = ""
    cursors = set()
    while True:
        page = request(peer, T.STORY_LIST_REQUEST, {
            "owner_user_id": peer.actor, "section": "archive", "before": cursor,
        }, "story_list_response")
        assert "pin_limit" not in page and "pinned_count" not in page
        assert len(page["stories"]) <= 50
        rows.extend(page["stories"])
        cursor = page["next_before"]
        if not cursor:
            break
        assert cursor not in cursors
        cursors.add(cursor)
    assert len({row["story_id"] for row in rows}) == len(rows)
    return rows


def profile_page(peer: Peer) -> dict:
    return request(peer, T.STORY_LIST_REQUEST,
                   {"owner_user_id": peer.actor, "section": "profile"}, "story_list_response")


def verify_component(storage: dict, media: Path) -> dict:
    app = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        own = seed_archive(app, alice, 52)
        foreign, = seed_archive(app, bob, 1)
        original = archive_rows(alice)
        natural = list(reversed(own))
        assert [row["story_id"] for row in original] == natural
        assert all(row["owner_user_id"] == "u_alice" and row["expires_at_ms"] < int(time.time() * 1000)
                   for row in original)
        before = domain_state(app)
        denied = alice.request(T.STORY_LIST_REQUEST, {"owner_user_id": "u_bob", "section": "archive"})
        assert denied["type"] == "error" and denied["payload"]["code"] == "conversation_access_denied"
        assert domain_state(app) == before
        with Peer(endpoint) as unauthenticated:
            response = unauthenticated.request(T.STORY_LIST_REQUEST, {
                "owner_user_id": "u_alice", "section": "archive",
            })
            assert response["type"] == "error" and response["payload"]["code"] == "invalid_session"
        boundary = deepcopy(app.state.story_read_boundaries)
        order = deepcopy(app.state.story_source_orders)
        selected = own[:2]
        post = batch(selected, "add_to_profile")
        acknowledge(alice, post)
        posted = archive_rows(alice)
        assert [row["story_id"] for row in posted] == natural
        assert all(row["on_profile"] for row in posted if row["story_id"] in selected)
        acknowledge(alice, batch([own[0]], "pin_to_top"))
        profile = profile_page(alice)
        assert profile["pin_limit"] == 3 and profile["pinned_count"] == 1
        assert profile["stories"][0]["story_id"] == own[0]
        pinned = archive_rows(alice)
        assert [row["story_id"] for row in pinned] == natural
        assert pinned[-1]["story_id"] == own[0] and pinned[-1]["pinned_to_top"]
        remove = batch(selected, "remove_from_profile")
        acknowledge(alice, remove)
        assert [row["story_id"] for row in archive_rows(alice)] == natural
        assert profile_page(alice)["pinned_count"] == 0
        assert all(not app.state.stories[value].on_profile for value in selected)
        reject(app, alice, batch([own[2], foreign], "delete"), "unknown_message")
        reject(app, alice, batch([own[2], "story_" + "0" * 32], "delete"), "unknown_message")
        deletion = batch([own[2]], "delete")
        before = domain_state(app)
        original_save = app.state.save_runtime_state
        staged_failures = []

        def fail_staged_save() -> None:
            if own[2] not in app.state.stories:
                assert deletion["request_id"] in app.state.account_features["u_alice"][FEATURE_KEY]
                staged_failures.append(True)
                raise OSError("Owned archive staged-save failure")
            original_save()

        with patch.object(app.state, "save_runtime_state", side_effect=fail_staged_save):
            reject(app, alice, deletion, "unknown")
        assert staged_failures == [True] and domain_state(app) == before
        media_response = request(alice, T.STORY_PHOTO_REQUEST,
                                 {"story_id": own[2], "mark_viewed": False}, "story_photo_response")
        assert base64.b64decode(media_response["content_b64"], validate=True) == png()
        acknowledge(alice, deletion)
        assert [row["story_id"] for row in archive_rows(alice)] == [value for value in natural if value != own[2]]
        assert app.state.story_read_boundaries == boundary and app.state.story_source_orders == order
    restored = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        before = domain_state(restored)
        acknowledge(alice, post)
        acknowledge(alice, remove)
        acknowledge(alice, deletion)
        assert domain_state(restored) == before
        assert [row["story_id"] for row in archive_rows(alice)] == [value for value in natural if value != own[2]]
        assert all(not restored.state.stories[value].on_profile for value in selected)
        assert foreign in restored.state.stories
        assert restored.state.story_read_boundaries == boundary and restored.state.story_source_orders == order
    return dict(passed=True, own_rows=52, archive_rows_after_delete=51, page_size=50,
                pinned_oldest_after_first_page=True, independent_profile_membership=True,
                foreign_denied=True, staged_save_rollback=True, durable_receipt_replay=True,
                publication_clock_fixture=True, wire_contract_unchanged=True)


def verify_cli_restart(root: Path, evidence: Path, kind: str) -> dict:
    root.mkdir()
    storage = {"state_file" if kind == "json" else "db_file":
               str(root / ("state.json" if kind == "json" else "state.sqlite3"))}
    app = ServerApplication(**storage, attachment_dir=str(root / "blobs"))
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        own = seed_archive(app, alice, 2)
    pids = []
    with cli_server(root, evidence, kind + "-archive-before", kind, None) as (process, endpoint):
        pids.append(process.pid)
        with Peer(endpoint) as alice:
            alice.login("alice")
            assert {row["story_id"] for row in archive_rows(alice)} == set(own)
            post = batch(own, "add_to_profile")
            acknowledge(alice, post)
    assert process.poll() is not None
    with cli_server(root, evidence, kind + "-archive-after", kind, None) as (process, endpoint):
        pids.append(process.pid)
        with Peer(endpoint) as alice:
            alice.login("alice")
            before = archive_rows(alice)
            assert {row["story_id"] for row in before} == set(own) and all(row["on_profile"] for row in before)
            acknowledge(alice, post)
            assert archive_rows(alice) == before
            deletion = batch([own[0]], "delete")
            acknowledge(alice, deletion)
    assert process.poll() is not None
    with cli_server(root, evidence, kind + "-archive-final", kind, None) as (process, endpoint):
        pids.append(process.pid)
        with Peer(endpoint) as alice:
            alice.login("alice")
            acknowledge(alice, deletion)
            assert [row["story_id"] for row in archive_rows(alice)] == [own[1]]
            assert [row["story_id"] for row in profile_page(alice)["stories"]] == [own[1]]
    assert process.poll() is not None and len(set(pids)) == 3
    return dict(passed=True, storage=kind, public_cli=True, owned_pids=pids,
                all_owned_processes_stopped=True, profile_and_delete_receipts_reloaded=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--pg-dsn", help="Explicit owned PostgreSQL parent; creates an isolated schema")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="story-archive-") as temporary:
        root = Path(temporary)
        evidence = args.evidence_dir.resolve() if args.evidence_dir else root / "evidence"
        evidence.mkdir(parents=True, exist_ok=True)
        components = {}
        replacements = []
        for kind in ("json", "sqlite"):
            components[kind] = verify_component(
                {"state_file" if kind == "json" else "db_file": str(root / ("component." + kind))},
                root / ("media-" + kind))
            replacements.append(verify_cli_restart(root / ("cli-" + kind), evidence, kind))
            print("[ok] actual TCP " + kind + " archive ownership/paging52/profile/pin/rollback/replay/public CLI", flush=True)
        if args.pg_dsn:
            from scripts.validate_message_send_idempotency import disposable_pg_schema

            with disposable_pg_schema(args.pg_dsn) as scoped_dsn:
                components["postgres"] = verify_component({"pg_dsn": scoped_dsn}, root / "media-postgres")
            print("[ok] actual TCP physical PostgreSQL archive/reload; owned schema cleaned", flush=True)
        else:
            print("[unverified] physical PostgreSQL not requested; use --pg-dsn", flush=True)
        (evidence / "verification.json").write_text(json.dumps(dict(
            passed=True, component=components, public_cli_replacements=replacements,
            physical_postgresql=bool(args.pg_dsn),
            boundary="Actual authenticated TCP and durable archive APIs/public CLI replacement. Past publication clock and staged-save failure are explicit owned fixtures. No native UI, compiled Core, current platform or whole-stage acceptance."), indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
