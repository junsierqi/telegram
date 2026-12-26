"""Exercise real native Story album tabs/member sources and durable tab reorder.

Save/drop/read-hold/external-mutation controls are explicit owned fixtures.
Original process exits, service observations and unedited PNGs are retained.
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

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_stories import png
from scripts.validate_story_archive import seed_archive
from scripts.validate_story_album_reorder import albums
from scripts.validate_story_management import request
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType as T, ServiceError, StoryAlbumRequestPayload

CASES = ("tabs", "empty", "reorder", "cancel", "rollback", "conflict", "drop", "load-failure",
         "refresh", "close", "covered", "switch")


def run_case(args: argparse.Namespace, evidence: Path, kind: str, theme: str, mode: str) -> dict:
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="native-story-albums-") as temporary:
        workspace = Path(temporary)
        storage = {"state_file" if kind == "json" else "db_file": str(workspace / ("state." + kind))}
        media = workspace / "media"
        app = ServerApplication(**storage, attachment_dir=str(media))
        original_dispatch = app.dispatch
        original_save = app.state.save_runtime_state
        reads, mutations, failures, held, conflicts, source_mutations, fixture_errors = [], [], [], [], [], [], []
        dropped = []
        stopped = threading.Event()

        def dispatch(message: dict, **kwargs) -> dict:
            payload = message.get("payload", {})
            listing = message.get("type") == T.STORY_ALBUMS_REQUEST.value
            mutation = message.get("type") == T.STORY_ALBUMS_REORDER_REQUEST.value
            own = message.get("actor_user_id") == "u_alice"
            if mode == "load-failure" and listing and own and not failures:
                failures.append("list")
                return app._error_response(correlation_id=message["correlation_id"],
                    session_id=message["session_id"], actor_user_id=message["actor_user_id"],
                    message=ServiceError(ErrorCode.UNKNOWN, "Owned album list failure"))
            if mode == "conflict" and mutation and not conflicts:
                current = app.stories_service.albums("u_alice", "u_alice")
                first = current["albums"][0]
                app.stories_service.mutate_album("u_alice", StoryAlbumRequestPayload(
                    "u_alice", first["album_id"], "update", current["revision"], "Changed elsewhere",
                    [row["story_id"] for row in first["stories"]]))
                conflicts.append(True)
            response = original_dispatch(message, **kwargs)
            if listing:
                reads.append(dict(actor=message.get("actor_user_id"), owner=payload.get("owner_user_id"),
                    revision=response.get("payload", {}).get("revision")))
            if mutation:
                mutations.append(dict(actor=message.get("actor_user_id"), payload=payload,
                    response_type=response.get("type"), revision=response.get("payload", {}).get("revision"),
                    error=response.get("payload", {}).get("code")))
            if (listing and own and mode in ("close", "covered", "switch") and not held
                    and (evidence / "album-refresh-ready").is_file()):
                held.append(True)
                (evidence / "album-read-held").write_text("ready", encoding="utf-8")
                deadline = time.monotonic() + 3
                while not (evidence / "album-read-release").is_file():
                    if stopped.wait(.005) or time.monotonic() > deadline:
                        raise TimeoutError("Owned album read hold exceeded RPC budget")
                (evidence / "album-read-released").write_text("ready", encoding="utf-8")
            return response

        def save() -> None:
            revision = app.state.account_features.get("u_alice", {}).get("story_albums", {}).get("revision")
            if mode == "rollback" and revision == 4 and not failures:
                failures.append("save")
                raise OSError("Owned staged album reorder failure")
            original_save()

        def configure(server) -> None:
            nonlocal dropped
            if mode == "drop":
                dropped = drop_first_reply(server, lambda envelope:
                    envelope.get("type") == T.STORY_ALBUMS_RESPONSE.value
                    and envelope.get("payload", {}).get("revision") == 4, "owner_user_id")

        with local_server(app, configure) as endpoint:
            with Peer(endpoint) as alice, Peer(endpoint) as bob:
                alice.login("alice")
                bob.login("bob")
                options = {"caption": "Actual native album photo", "audience": "only_me", "on_profile": True,
                           "content_b64": base64.b64encode(png()).decode("ascii")}
                own = [request(alice, T.STORY_PUBLISH_REQUEST, options, "story_updated")["story_id"] for _ in range(2)]
                own.extend(seed_archive(app, alice, 1))
                initial = albums(alice)
                for title, ids in (("Trips", [own[1], own[0], own[2]]), ("Home", own[1:2]), ("Empty", [])):
                    initial = request(alice, T.STORY_ALBUM_MUTATE_REQUEST,
                        {"operation": "create", "revision": initial["revision"], "title": title,
                         "story_ids": ids}, "story_albums_response")
                bob_story = request(bob, T.STORY_PUBLISH_REQUEST, options, "story_updated")["story_id"]
                request(bob, T.STORY_ALBUM_MUTATE_REQUEST,
                    {"operation": "create", "revision": 0, "title": "Bob only", "story_ids": [bob_story]},
                    "story_albums_response")
            hidden = initial["albums"][0]["stories"][-1]
            assert hidden["story_id"] == own[2] and not hidden["on_profile"]
            assert hidden["expires_at_ms"] < int(time.time() * 1000)
            before_stories = set(app.state.stories)
            (evidence / "profile-stories-input.json").write_text(json.dumps({"case": "album-" + mode}), encoding="utf-8")
            settings = evidence / "Telegram-like"
            settings.mkdir()
            (settings / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n", encoding="utf-8")

            def change_source() -> None:
                if mode != "refresh":
                    return
                try:
                    while not (evidence / "album-source-ready").is_file():
                        if stopped.wait(.005):
                            return
                    with Peer(endpoint) as alice:
                        alice.login("alice")
                        current = albums(alice)
                        changed = request(alice, T.STORY_ALBUM_MUTATE_REQUEST, {
                            "operation": "update", "revision": current["revision"],
                            "album_id": current["albums"][0]["album_id"], "title": "Trips",
                            "story_ids": [own[2], own[0], own[1]],
                        }, "story_albums_response")
                        source_mutations.append(changed["revision"])
                    (evidence / "album-source-changed").write_text("ready", encoding="utf-8")
                except Exception as failure:
                    fixture_errors.append(type(failure).__name__ + ": " + str(failure))

            worker = threading.Thread(target=change_source)
            environment = {key: value for key, value in os.environ.items()
                           if not key.upper().startswith(("QT_", "QML_", "TELEGRAM_"))}
            environment.update(XDG_CONFIG_HOME=str(evidence), QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1",
                QT_PLUGIN_PATH=str(args.qt_bin.parent / "plugins"),
                QT_QPA_PLATFORM_PLUGIN_PATH=str(args.qt_bin.parent / "plugins/platforms"))
            environment["PATH"] = str(args.qt_bin) + os.pathsep + environment.get("PATH", "")
            command = [str(args.binary.resolve()), "--ui-profile-stories-smoke", "--host", endpoint[0],
                "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw", "--device", "story-albums-native",
                "--cache-file", "", "--smoke-save-dir", str(evidence)]
            started = time.monotonic()
            worker.start()
            try:
                with patch.object(app, "dispatch", side_effect=dispatch), patch.object(app.state, "save_runtime_state", side_effect=save):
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
                    (evidence / "original-native-status.json").write_text(json.dumps(status, indent=2) + "\n")
                (evidence / "service-observations.json").write_text(json.dumps(dict(
                    reads=reads, mutations=mutations, failures=failures, conflicts=conflicts,
                    dropped=dropped, held=held, source_mutations=source_mutations,
                    fixture_errors=fixture_errors, worker_stopped=not worker.is_alive()), indent=2) + "\n")
            print(output, end="", flush=True)
            assert result.returncode == 0 and "[ok] actual native Story albums " + mode in output
            qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", output)
            assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
            assert not worker.is_alive() and not fixture_errors
            assert set(app.state.stories) == before_stories and all(not story.views for story in app.state.stories.values())
            expected_requests = 2 if mode in ("rollback", "conflict") else 1 if mode in ("reorder", "drop") else 0
            assert len(mutations) == expected_requests
            assert len(failures) == int(mode in ("load-failure", "rollback"))
            assert len(conflicts) == int(mode == "conflict") and len(dropped) == int(mode == "drop")
            assert len(held) == int(mode in ("close", "covered", "switch"))
            with Peer(endpoint) as alice:
                alice.login("alice")
                final = albums(alice)
            assert all(set(item["payload"]["album_ids"]) == {row["album_id"] for row in initial["albums"]}
                       for item in mutations)
            expected_revision = 5 if mode == "conflict" else 4 if mode in ("reorder", "drop", "rollback", "refresh") else 3
            assert final["revision"] == expected_revision
            if not mutations and mode != "refresh":
                assert final == initial
            if mode in ("tabs", "refresh", "load-failure"):
                assert json.loads((evidence / "album-source-before.json").read_text()) == [own[1], own[0], own[2]]
            if mode == "refresh":
                assert json.loads((evidence / "album-source-after.json").read_text()) == [own[2], own[0], own[1]]
                periodic = json.loads((evidence / "album-periodic-refresh.json").read_text())
                assert periodic["interval_ms"] == 15000 and periodic["observed_ticks"] > 0
        restored = ServerApplication(**storage, attachment_dir=str(media))
        with local_server(restored) as endpoint, Peer(endpoint) as alice:
            alice.login("alice")
            assert albums(alice) == final
        frames = [dict(name=path.name, bytes=path.stat().st_size,
            sha256=hashlib.sha256(path.read_bytes()).hexdigest()) for path in sorted(evidence.glob("*.png"))]
        assert frames
        proof = dict(passed=True, case=mode, storage=kind, theme=theme, status=status, frames=frames,
            images_personally_viewed=False, durable_reload=True, hidden_expired_member=True,
            boundary="Actual native tabs/grid/player/Core/TCP/durable order and explicit owned controls. Raw images require separate inspection; native CRUD/member drag/full viewer/platform/system/install/stages remain open.")
        (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n")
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
        boundary="Requested real native album matrix only; images and whole-stage acceptance separate."), indent=2) + "\n")
    print(f"[ok] {len(rows)} actual native Story album workflows", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
