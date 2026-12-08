"""Exercise actual Contacts Stories, independent devices and durable private state."""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_contact_batch import seed_users, sign_in
from scripts.validate_contact_selection_sdk import seed_contacts
from scripts.validate_stories import png
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--platform", choices=("windows", "offscreen"), default="windows")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--read-failure", action="store_true")
    parser.add_argument("--playback", action="store_true")
    parser.add_argument("--video", action="store_true")
    args = parser.parse_args()
    assert not args.video or args.playback, "Video playback requires the actual owner-sequence scenario"
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    database = evidence / "service.sqlite3"
    assert not database.exists(), "Use a fresh evidence directory; existing data is preserved"
    media = evidence / "media"
    app = ServerApplication(db_file=str(database), attachment_dir=str(media))
    ids = seed_users(app)
    photo = evidence / "story.png"
    photo.write_bytes(png())
    requests = []
    failures = []
    media_failed = False
    receipt_failed = False
    original = app.dispatch

    def dispatch(message: dict, **kwargs) -> dict:
        nonlocal media_failed, receipt_failed
        kind = message["type"]
        payload = message.get("payload", {})
        if kind in (MessageType.STORY_LIST_REQUEST, MessageType.STORY_MEDIA_REQUEST,
                    MessageType.STORY_PHOTO_REQUEST, MessageType.STORY_READ_REQUEST,
                    MessageType.STORY_LIKE_REQUEST, MessageType.STORY_REPLY_REQUEST):
            requests.append({"type": kind, "actor": message.get("actor_user_id"),
                             "before": payload.get("before", ""), "story_id": payload.get("story_id", ""),
                             "mark_viewed": payload.get("mark_viewed", False),
                             "record_view": payload.get("record_view", None)})
        if (args.playback and not media_failed and kind == MessageType.STORY_PHOTO_REQUEST
                and payload.get("story_id") == initial):
            media_failed = True
            failures.append("Declared owned first selected-media failure")
            return app._error_response(
                correlation_id=message["correlation_id"], session_id=message["session_id"],
                actor_user_id=message["actor_user_id"],
                message=ServiceError(ErrorCode.UNKNOWN, "Owned media failure; retry this Story."),
            )
        if (args.read_failure and not failures and kind == MessageType.STORY_LIST_REQUEST
                and payload.get("before") and not payload.get("owner_user_id")):
            failures.append("Declared owned first older-page read failure")
            return app._error_response(
                correlation_id=message["correlation_id"], session_id=message["session_id"],
                actor_user_id=message["actor_user_id"],
                message=ServiceError(ErrorCode.UNKNOWN, "Owned Story feed read failure"),
            )
        response = original(message, **kwargs)
        if (args.playback and not receipt_failed and kind == MessageType.STORY_READ_REQUEST
                and payload.get("story_id") == initial and payload.get("record_view") is False):
            assert response["type"] == "story_updated"
            receipt_failed = True
            failures.append("Declared committed first cursor receipt with malformed read response")
            response["payload"]["read"] = "malformed-owned-response"
        if (args.playback and kind in (MessageType.STORY_PHOTO_REQUEST, MessageType.STORY_MEDIA_REQUEST)
                and response.get("type") in ("story_photo_response", "story_media_response")):
            for index, label in ((1, "second"), (2, "third")):
                if payload.get("story_id") == ordered[index]["story_id"] and not payload.get("mark_viewed"):
                    (evidence / ("story-prefetch-" + label)).touch()
        if args.playback and kind == MessageType.STORY_REPLY_REQUEST:
            assert payload["story_id"] == ordered[1]["story_id"]
            assert response["type"] == "message_deliver"
            (evidence / "story-reply-held").touch()
            deadline = time.monotonic() + 8
            while not (evidence / "story-release-reply").exists():
                assert time.monotonic() < deadline, "Owned delayed reply fixture was not released"
                time.sleep(0.01)
            (evidence / "story-reply-released").touch()
        return response

    with local_server(app) as address:
        seed_contacts(app, address, ids)
        with Peer(address) as bob, Peer(address) as carol, Peer(address) as alice:
            sign_in(bob, "bob", "contact-story-seed-author")
            sign_in(carol, "carol", "contact-story-seed-hidden")
            sign_in(alice, "alice", "contact-story-seed-reader")
            assert bob.request(MessageType.CONTACT_ADD, {
                "target_user_id": ids["alice"],
            })["type"] == "contact_list_response"
            for index in range(52):
                is_video = args.video and index == 2
                contents = (ROOT / "scripts/fixtures/story-blue.mp4").read_bytes() if is_video else photo.read_bytes()
                result = bob.request(MessageType.STORY_PUBLISH_REQUEST, {
                    "content_b64": base64.b64encode(contents).decode("ascii"),
                    "caption": "Owned paged Story " + str(index), "audience": "contacts",
                    "duration_hours": 6, "on_profile": False,
                    "mime_type": "video/mp4" if is_video else "image/png",
                })
                assert result["type"] == "story_updated", result.get("payload", {}).get("code")
            hidden = carol.request(MessageType.STORY_PUBLISH_REQUEST, {
                "content_b64": base64.b64encode(photo.read_bytes()).decode("ascii"),
                "caption": "Private hidden author", "audience": "selected",
                "selected_user_ids": [ids["bob"]], "duration_hours": 6, "on_profile": False,
            })
            assert hidden["type"] == "story_updated"
            snapshot = alice.request(MessageType.STORY_LIST_REQUEST, {
                "owner_user_id": "", "section": "active",
            })["payload"]
            assert len(snapshot["stories"]) == 50 and snapshot["next_before"]
            older = alice.request(MessageType.STORY_LIST_REQUEST, {
                "owner_user_id": "", "section": "active", "before": snapshot["next_before"],
            })["payload"]
            assert len(older["stories"]) == 2 and not older["next_before"]
            ordered = sorted(snapshot["stories"] + older["stories"], key=lambda row: row["publication_order"])
            assert [row["publication_order"] for row in ordered] == list(range(1, 53))
            initial = ordered[0]["story_id"]
        config = {**ids, "case": "stories", "host": address[0], "port": address[1],
                  "initial_story": initial, "next_story": ordered[1]["story_id"],
                  "alias_story": ordered[2]["story_id"], "last_story": ordered[-1]["story_id"],
                  "fourth_story": ordered[3]["story_id"], "playback": args.playback,
                  "png_file": str(photo)}
        (evidence / "contact-selection-input.json").write_text(json.dumps(config), encoding="utf-8")
        preferences = evidence / "Telegram-like"
        preferences.mkdir()
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
            encoding="utf-8",
        )
        env = dict(os.environ, PATH=str(args.qt_bin) + os.pathsep + os.environ["PATH"],
                   QT_PLUGIN_PATH=str(args.qt_bin.parent / "plugins"),
                   QT_QPA_PLATFORM_PLUGIN_PATH=str(args.qt_bin.parent / "plugins/platforms"),
                   QT_QPA_PLATFORM=args.platform, QT_FORCE_STDERR_LOGGING="1", QT_SCALE_FACTOR="1")
        env.pop("QT_SCREEN_SCALE_FACTORS", None)
        command = [str(args.binary.resolve()), "--ui-contact-selection-smoke", "--host", address[0],
                   "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                   "--device", "contact-stories-desktop", "--conversation", "conv_alice_bob",
                   "--cache-file", "", "--smoke-save-dir", str(evidence)]
        with patch.object(app, "dispatch", side_effect=dispatch):
            result = subprocess.run(command, env=env, capture_output=True, text=True,
                                    encoding="utf-8", errors="replace", timeout=180)
        output = result.stdout + result.stderr
        (evidence / "application.log").write_text(output, encoding="utf-8")
        assert not result.returncode, output[-5000:]
        versions = re.search(r"\[qt-version\] compile=([^ ]+) runtime=([^\s]+)", output)
        assert versions and versions.groups() == (args.expected_qt_version, args.expected_qt_version)
        assert len(failures) == int(args.read_failure) + 2 * int(args.playback)
        assert any(row["type"] == MessageType.STORY_LIST_REQUEST and row["before"] for row in requests)
        reads = [row for row in requests
                 if row["type"] in (MessageType.STORY_MEDIA_REQUEST, MessageType.STORY_PHOTO_REQUEST)
                 and row["mark_viewed"]]
        assert not reads, "Media loading/prefetch must not mark an actual view"
        receipts = [row for row in requests if row["type"] == MessageType.STORY_READ_REQUEST]
        assert receipts and all(row["actor"] == ids["alice"] for row in receipts)
        if args.playback:
            assert media_failed and receipt_failed
            assert any(row["story_id"] == initial and row["record_view"] is False for row in receipts)
            assert not any(row["story_id"] == initial and row["record_view"] is True for row in receipts)
            assert any(row["story_id"] == ordered[2]["story_id"] and row["record_view"] is True for row in receipts)
            assert len([row for row in requests if row["type"] == MessageType.STORY_LIKE_REQUEST]) == 1
            assert len([row for row in requests if row["type"] == MessageType.STORY_REPLY_REQUEST]) == 1
        else:
            assert len(receipts) == 4
            assert {row["story_id"] for row in receipts if row["record_view"] is True} == {
                ordered[index]["story_id"] for index in (0, 1, 2)
            }
            assert len([row for row in receipts if row["record_view"] is False]) == 1
    reloaded = ServerApplication(db_file=str(database), attachment_dir=str(media))
    rows = [story for story in reloaded.state.stories.values() if story.owner_user_id == ids["bob"]]
    if args.playback:
        assert len(rows) == 51 and sum(ids["alice"] in story.views for story in rows) == 1
        assert reloaded.state.story_source_orders[ids["bob"]] == 52
        assert reloaded.state.story_read_boundaries[(ids["alice"], ids["bob"])] == 3
        assert not reloaded.state.stories[initial].views
        assert ids["alice"] in reloaded.state.stories[ordered[1]["story_id"]].likes
        replies = [message for conversation in reloaded.state.conversations.values()
                   for message in conversation.messages
                   if message.get("story_reply_to_id") == ordered[1]["story_id"]]
        assert len(replies) == 1 and replies[0]["text"] == "Reply to the second Story"
    else:
        assert len(rows) == 52 and sum(ids["alice"] in story.views for story in rows) == 3
        assert reloaded.state.story_source_orders[ids["bob"]] == 53
        assert reloaded.state.story_read_boundaries[(ids["alice"], ids["bob"])] == 52
        assert reloaded.state.contact_aliases[ids["alice"]][ids["bob"]] == "Story Bob alias"
    assert not reloaded.state.blocked_users.get(ids["bob"])
    assert len(reloaded.stories_service.list(ids["alice"], "", "active", "")["stories"]) == 50
    visible = reloaded.stories_service.list(ids["alice"], "", "active", "")["stories"]
    assert all(story["owner_user_id"] == ids["bob"] for story in visible)
    proof = {"validation_type": "real-product-path", "theme": args.theme,
             "native_remote_publication_read_delete": True, "private_audience_and_block_revoke": True,
             "multi_page_feed": True, "read_failure_retry": args.read_failure,
             "selection_text_avatar_boundaries": True, "durable_reload": True,
             "source_earliest_unread_oldest_fallback": True, "read_boundary_without_fake_views": True,
             "owner_playback_current_actions": args.playback,
             "actual_video_playback": args.video,
             "story_requests": requests, "declared_faults": failures,
             "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
             "boundary": "Actual Contacts/controller/SDK/TCP/SQLite and existing native viewer, first unread media. Controller scope/expiry are separate fixtures. No complete page/owner-sequence or full desktop acceptance."}
    (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("[ok] Actual Contacts Stories paging, remote updates, native viewer, private permissions and SQLite reload")


if __name__ == "__main__":
    main()
