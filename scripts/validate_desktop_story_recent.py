"""Exercise real own Recent Stories rows through native UI/Core/durable TCP.

Publication time, one-shot list/media failures, source mutations and bounded read
holds are named owned fixtures. Original exits and unedited raw frames are kept.
"""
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
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_stories import png
from scripts.validate_story_archive import seed_archive
from scripts.validate_story_management import acknowledge, batch, domain_state, request
from scripts.validate_story_recent import recent_rows, seed_recent
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType as T, ServiceError

CASES = ("photo", "video", "pagination", "empty", "load-failure", "preview-failure",
         "refresh", "close", "covered", "switch")


def run_case(args: argparse.Namespace, evidence: Path, kind: str, theme: str, mode: str) -> dict:
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="native-story-recent-") as temporary:
        workspace = Path(temporary)
        storage = {"state_file" if kind == "json" else "db_file": str(workspace / ("state." + kind))}
        media = workspace / "media"
        app = ServerApplication(**storage, attachment_dir=str(media))
        original_dispatch = app.dispatch
        reads, media_reads, read_receipts = [], [], []
        load_failures, preview_failures, held, source_mutations, fixture_errors = [], [], [], [], []
        new_story = [""]
        stopped = threading.Event()

        def error(message: dict, text: str) -> dict:
            return app._error_response(correlation_id=message["correlation_id"],
                session_id=message["session_id"], actor_user_id=message["actor_user_id"],
                message=ServiceError(ErrorCode.UNKNOWN, text))

        def dispatch(message: dict, **kwargs) -> dict:
            payload = message.get("payload", {})
            listing = message.get("type") == T.STORY_LIST_REQUEST.value
            own_active = listing and payload.get("section") == "active" and message.get("actor_user_id") == "u_alice"
            if mode == "load-failure" and own_active and not load_failures:
                load_failures.append(True)
                return error(message, "Owned recent list failure")
            response = original_dispatch(message, **kwargs)
            if (mode == "preview-failure" and new_story[0] and not preview_failures
                    and message.get("type") == T.STORY_PHOTO_REQUEST.value
                    and payload.get("story_id") == new_story[0]):
                preview_failures.append(True)
                response = error(message, "Owned recent preview failure")
            result = response.get("payload", {})
            if listing:
                reads.append(dict(actor=message.get("actor_user_id"), owner=payload.get("owner_user_id"),
                    section=payload.get("section"), before=payload.get("before"),
                    ids=[row["story_id"] for row in result.get("stories", [])]))
            if message.get("type") in (T.STORY_PHOTO_REQUEST.value, T.STORY_MEDIA_REQUEST.value):
                contents = base64.b64decode(result.get("content_b64", ""), validate=True)
                media_reads.append(dict(type=message["type"], actor=message.get("actor_user_id"),
                    story_id=payload.get("story_id"), mark_viewed=payload.get("mark_viewed"),
                    response_type=response.get("type"), code=result.get("code"), mime_type=result.get("mime_type"),
                    bytes=len(contents), sha256=hashlib.sha256(contents).hexdigest()))
            if message.get("type") == T.STORY_READ_REQUEST.value:
                read_receipts.append(dict(actor=message.get("actor_user_id"), story_id=payload.get("story_id"),
                    record_view=payload.get("record_view"), response_type=response.get("type")))
            if (own_active and mode in ("close", "covered", "switch") and not held
                    and (evidence / "recent-refresh-ready").is_file()):
                held.append(True)
                (evidence / "recent-read-held").write_text("ready", encoding="utf-8")
                deadline = time.monotonic() + 3
                while not (evidence / "recent-read-release").is_file():
                    if stopped.wait(.005) or time.monotonic() > deadline:
                        raise TimeoutError("Owned recent read hold exceeded RPC budget")
                (evidence / "recent-read-released").write_text("ready", encoding="utf-8")
            return response

        with local_server(app) as endpoint:
            with Peer(endpoint) as alice, Peer(endpoint) as bob:
                alice.login("alice")
                bob.login("bob")
                own = seed_recent(app, alice, 0 if mode == "empty" else 52 if mode == "pagination" else 3,
                                  video=mode == "video")
                foreign = seed_recent(app, bob, 2, mixed=False)
                expired = seed_archive(app, alice, 1) if mode == "empty" else []
                if mode == "pagination":
                    acknowledge(alice, batch([own[1]], "pin_to_top"))
            before = domain_state(app)
            boundaries = dict(app.state.story_read_boundaries)
            (evidence / "profile-stories-input.json").write_text(json.dumps({"case": "recent-" + mode}), encoding="utf-8")
            settings = evidence / "Telegram-like"
            settings.mkdir()
            (settings / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n", encoding="utf-8")

            def mutate_source() -> None:
                if mode not in ("preview-failure", "refresh"):
                    return
                marker = "recent-preview-ready" if mode == "preview-failure" else "recent-refresh-ready"
                try:
                    while not (evidence / marker).is_file():
                        if stopped.wait(.005):
                            return
                    with Peer(endpoint) as alice:
                        alice.login("alice")
                        removed = []
                        if mode == "refresh":
                            request(alice, T.STORY_MANAGE_REQUEST,
                                    {"story_id": own[0], "operation": "delete"}, "story_updated")
                            removed.append(own[0])
                        created = request(alice, T.STORY_PUBLISH_REQUEST, {
                            "caption": "Actual changed recent source", "audience": "only_me", "on_profile": False,
                            "duration_hours": 6, "mime_type": "image/png",
                            "content_b64": base64.b64encode(png()).decode("ascii"),
                        }, "story_updated")
                        new_story[0] = created["story_id"]
                        source_mutations.append(dict(added=new_story[0], removed=removed))
                    (evidence / ("recent-preview-published" if mode == "preview-failure"
                                 else "recent-source-changed")).write_text("ready", encoding="utf-8")
                except Exception as failure:
                    fixture_errors.append(type(failure).__name__ + ": " + str(failure))

            worker = threading.Thread(target=mutate_source)
            environment = {key: value for key, value in os.environ.items()
                           if not key.upper().startswith(("QT_", "QML_", "TELEGRAM_"))}
            environment.update(XDG_CONFIG_HOME=str(evidence), QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1",
                QT_PLUGIN_PATH=str(args.qt_bin.parent / "plugins"),
                QT_QPA_PLATFORM_PLUGIN_PATH=str(args.qt_bin.parent / "plugins/platforms"))
            environment["PATH"] = str(args.qt_bin) + os.pathsep + environment.get("PATH", "")
            command = [str(args.binary.resolve()), "--ui-profile-stories-smoke", "--host", endpoint[0],
                "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw", "--device", "story-recent-native",
                "--cache-file", "", "--smoke-save-dir", str(evidence)]
            started = time.monotonic()
            worker.start()
            try:
                with patch.object(app, "dispatch", side_effect=dispatch):
                    result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                        text=True, encoding="utf-8", errors="replace", timeout=60)
                output = result.stdout + result.stderr
                status = dict(exit=result.returncode, timed_out=False, timeout_seconds=60,
                              elapsed_seconds=time.monotonic() - started)
            except subprocess.TimeoutExpired as failure:
                output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                                 else value or "" for value in (failure.stdout, failure.stderr))
                status = dict(exit=None, timed_out=True, timeout_seconds=60,
                              elapsed_seconds=time.monotonic() - started)
                raise
            finally:
                stopped.set()
                worker.join(timeout=5)
                if "output" in locals():
                    (evidence / "original-native.log").write_text(output, encoding="utf-8")
                    (evidence / "original-native-status.json").write_text(json.dumps(status, indent=2) + "\n", encoding="utf-8")
                (evidence / "service-observations.json").write_text(json.dumps(dict(
                    reads=reads, media_reads=media_reads, read_receipts=read_receipts,
                    load_failures=load_failures, preview_failures=preview_failures, held=held,
                    source_mutations=source_mutations, fixture_errors=fixture_errors,
                    worker_stopped=not worker.is_alive()), indent=2) + "\n", encoding="utf-8")
            print(output, end="", flush=True)
            assert result.returncode == 0, (mode, result.returncode)
            assert not worker.is_alive() and not fixture_errors
            assert "[ok] actual native Story recent " + mode in output
            qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", output)
            assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
            assert app.state.story_read_boundaries == boundaries
            assert all(not story.views for story in app.state.stories.values())
            if mode not in ("preview-failure", "refresh"):
                assert domain_state(app) == before
        restored = ServerApplication(**storage, attachment_dir=str(media))
        removed = {own[0]} if mode == "refresh" else set()
        expected = [value for value in own if value not in removed]
        if new_story[0]:
            expected.append(new_story[0])
        assert set(restored.state.stories) == set(expected) | set(foreign) | set(expired)
        with local_server(restored) as endpoint, Peer(endpoint) as alice:
            alice.login("alice")
            assert [row["story_id"] for row in recent_rows(alice)] == list(reversed(expected))
        assert len(load_failures) == int(mode == "load-failure")
        assert len(preview_failures) == int(mode == "preview-failure")
        assert len(held) == int(mode in ("close", "covered", "switch"))
        assert len(source_mutations) == int(mode in ("preview-failure", "refresh"))
        if mode != "empty":
            source = json.loads((evidence / "recent-source-before.json").read_text())
            assert [row["story_id"] for row in source] == own
            assert all(row["owner_user_id"] == "u_alice" and row["read"] and row["viewed"] for row in source)
        if mode == "pagination":
            assert any(row["before"] for row in reads if row["section"] == "active")
            assert (evidence / "recent-tail.png").is_file()
        if mode == "video":
            digest = hashlib.sha256((ROOT / "scripts/fixtures/story-blue.mp4").read_bytes()).hexdigest()
            videos = [row for row in media_reads if row["type"] == T.STORY_MEDIA_REQUEST.value]
            assert len(videos) >= 2 and all(row["story_id"] == own[0] and row["actor"] == "u_alice"
                and row["sha256"] == digest and row["mime_type"] == "video/mp4" and not row["mark_viewed"] for row in videos)
            assert (evidence / "recent-media-activation.json").is_file()
        frames = [dict(name=path.name, bytes=path.stat().st_size,
            sha256=hashlib.sha256(path.read_bytes()).hexdigest()) for path in sorted(evidence.glob("*.png"))]
        assert frames
        proof = dict(passed=True, case=mode, storage=kind, theme=theme, status=status,
            frames=frames, images_personally_viewed=False, durable_reload=True,
            service_observations_sha256=hashlib.sha256((evidence / "service-observations.json").read_bytes()).hexdigest(),
            boundary="Requested real recent native/UI/Core/authenticated durable source with named fixtures. Original60s/native statuses and raw images retained; personal raw review/full viewer/OS/system/install/platform/stage acceptance separate.")
        (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
        return proof


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--case", choices=CASES, action="append")
    parser.add_argument("--storage", choices=("json", "sqlite"), action="append")
    parser.add_argument("--theme", choices=("light", "dark"), action="append")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    args.qt_bin = args.qt_bin.resolve()
    if not args.binary.is_file() or not (args.qt_bin.parent / "plugins/platforms").is_dir():
        parser.error("Actual App binary and selected Qt runtime/plugins required")
    root = args.evidence_dir.resolve()
    root.mkdir(parents=True, exist_ok=True)
    rows = []
    for kind in args.storage or ("json", "sqlite"):
        for theme in args.theme or ("light", "dark"):
            for mode in args.case or CASES:
                proof = run_case(args, root / (kind + "-" + theme + "-" + mode), kind, theme, mode)
                rows.append(dict(case=mode, storage=kind, theme=theme, exit=proof["status"]["exit"]))
    (root / "verification.json").write_text(json.dumps(dict(passed=True, cases=rows,
        boundary="Requested recent native matrix only; raw images need separate review."), indent=2) + "\n", encoding="utf-8")
    print(f"[ok] {len(rows)} actual native Story recent workflows", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
