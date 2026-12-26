"""Verify active own Story sources over actual authenticated durable TCP APIs.

Publication/expiry clocks are explicit owned fixtures. No native UI or external
platform acceptance is inferred from this API check.
"""
from __future__ import annotations

import argparse
import base64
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
from scripts.validate_story_archive import seed_archive
from scripts.validate_story_management import acknowledge, batch, domain_state, request
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T


def seed_recent(app: ServerApplication, peer: Peer, count: int = 3, *, mixed: bool = True,
                video: bool = False, public_first: bool = False) -> list[str]:
    now = int(time.time() * 1000)
    identifiers = []
    for index in range(count):
        is_video = video and index == 0
        contents = (ROOT / "scripts/fixtures/story-blue.mp4").read_bytes() if is_video else png()
        with patch.object(app.stories_service, "_now", return_value=now - (count - index) * 1000):
            item = request(peer, T.STORY_PUBLISH_REQUEST, {
                "caption": "Owned recent " + str(index),
                "audience": "public" if public_first and index == 0 else "only_me",
                "on_profile": not mixed or index % 2 == 1, "duration_hours": 6,
                "mime_type": "video/mp4" if is_video else "image/png",
                "content_b64": base64.b64encode(contents).decode("ascii"),
            }, "story_updated")
        identifiers.append(item["story_id"])
    return identifiers


def recent_rows(peer: Peer, owner: str = "") -> list[dict]:
    rows = []
    cursor = ""
    cursors = set()
    while True:
        page = request(peer, T.STORY_LIST_REQUEST, {
            "owner_user_id": owner or peer.actor, "section": "active", "before": cursor,
        }, "story_list_response")
        assert all(row["owner_user_id"] == (owner or peer.actor) for row in page["stories"])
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


def verify_component(storage: dict, media: Path) -> dict:
    app = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        own = seed_recent(app, alice, 52, public_first=True)
        expired, = seed_archive(app, alice, 1)
        foreign = seed_recent(app, bob, 2, mixed=False)
        acknowledge(alice, batch([own[1]], "pin_to_top"))
        before = domain_state(app)
        rows = recent_rows(alice)
        assert [row["story_id"] for row in rows] == list(reversed(own))
        assert all(row["owner_user_id"] == "u_alice" and row["read"] and row["viewed"]
                   and row["view_count"] == 0 and row["expires_at_ms"] > int(time.time() * 1000) for row in rows)
        assert any(not row["on_profile"] for row in rows)
        assert expired not in {row["story_id"] for row in rows}
        assert not set(foreign) & {row["story_id"] for row in rows}
        assert rows[-2]["story_id"] == own[1] and rows[-2]["pinned_to_top"]
        outsider = recent_rows(bob, "u_alice")
        assert [row["story_id"] for row in outsider] == own[:1]
        assert outsider[0]["audience"] == "" and outsider[0]["view_count"] == -1
        denied = bob.request(T.STORY_PHOTO_REQUEST, {"story_id": own[2], "mark_viewed": False})
        assert denied["type"] == "error" and denied["payload"]["code"] == "unknown_message"
        with Peer(endpoint) as unauthenticated:
            denied = unauthenticated.request(T.STORY_LIST_REQUEST, {
                "owner_user_id": "u_alice", "section": "active",
            })
            assert denied["type"] == "error" and denied["payload"]["code"] == "invalid_session"
        for identifier in own[:3]:
            result = request(alice, T.STORY_PHOTO_REQUEST,
                             {"story_id": identifier, "mark_viewed": False}, "story_photo_response")
            assert base64.b64decode(result["content_b64"], validate=True) == png()
            read = request(alice, T.STORY_READ_REQUEST,
                           {"story_id": identifier, "record_view": True}, "story_updated")
            assert read["read"] and read["viewed"] and read["view_count"] == 0
        assert domain_state(app) == before
    restored = ServerApplication(**storage, attachment_dir=str(media))
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert [row["story_id"] for row in recent_rows(alice)] == list(reversed(own))
        assert domain_state(restored) == before
    return dict(passed=True, active_rows=52, page_size=50, expired_excluded=True,
                independent_profile_membership_and_pin_order=True, public_private_visibility=True,
                own_read_and_view_state_unchanged=True, durable_application_reload=True,
                publication_clock_fixture=True, protocol_unchanged=True)


def verify_cli_restart(root: Path, evidence: Path, kind: str) -> dict:
    root.mkdir()
    storage = {"state_file" if kind == "json" else "db_file":
               str(root / ("state.json" if kind == "json" else "state.sqlite3"))}
    app = ServerApplication(**storage, attachment_dir=str(root / "blobs"))
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        own = seed_recent(app, alice, 3, video=True)
    pids = []
    expected = list(reversed(own))
    for index in range(2):
        with cli_server(root, evidence, kind + "-recent-" + str(index), kind, None) as (process, endpoint):
            pids.append(process.pid)
            with Peer(endpoint) as alice:
                alice.login("alice")
                assert [row["story_id"] for row in recent_rows(alice)] == expected
                video = request(alice, T.STORY_MEDIA_REQUEST,
                                {"story_id": own[0], "mark_viewed": False}, "story_media_response")
                assert video["mime_type"] == "video/mp4"
                assert base64.b64decode(video["content_b64"], validate=True) == (
                    ROOT / "scripts/fixtures/story-blue.mp4").read_bytes()
                if index == 0:
                    created = request(alice, T.STORY_PUBLISH_REQUEST, {
                        "caption": "Actual CLI recent publication", "audience": "only_me",
                        "on_profile": False, "duration_hours": 6, "mime_type": "image/png",
                        "content_b64": base64.b64encode(png()).decode("ascii"),
                    }, "story_updated")
                    expected.insert(0, created["story_id"])
                assert [row["story_id"] for row in recent_rows(alice)] == expected
        assert process.poll() is not None
    assert len(set(pids)) == 2
    return dict(passed=True, storage=kind, public_cli=True, owned_pids=pids,
                all_owned_processes_stopped=True, actual_new_publication_persisted=True,
                original_video_bytes_preserved=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--pg-dsn", help="Explicit owned PostgreSQL parent; isolated disposable schema")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="story-recent-") as temporary:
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
            print("[ok] actual TCP " + kind + " recent ownership/active52/order/read-state/CLI persistence", flush=True)
        if args.pg_dsn:
            from scripts.validate_message_send_idempotency import disposable_pg_schema

            with disposable_pg_schema(args.pg_dsn) as scoped_dsn:
                components["postgres"] = verify_component({"pg_dsn": scoped_dsn}, root / "media-postgres")
            print("[ok] actual TCP physical PostgreSQL recent/source reload; owned schema cleaned", flush=True)
        else:
            print("[unverified] physical PostgreSQL not requested; use --pg-dsn", flush=True)
        (evidence / "verification.json").write_text(json.dumps(dict(
            passed=True, component=components, public_cli_replacements=replacements,
            physical_postgresql=bool(args.pg_dsn),
            boundary="Actual authenticated active source/media/read APIs and durable/public CLI replacement. Publication/expiry clocks are named fixtures. No native UI, compiled Core, full platform/viewer/system/install or whole-stage acceptance."), indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
