"""Exercise real native Story album tabs/member sources and durable tab reorder.

Save/drop/read-hold/external-mutation controls are explicit owned fixtures.
Original process exits, service observations and unedited PNGs are retained.
"""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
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
from scripts.validate_story_albums import candidate_rows
from scripts.validate_story_album_reorder import albums
from scripts.validate_story_management import request
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType as T, ServiceError, StoryAlbumRequestPayload

CRUD_CASES = ("crud-basic", "crud-legacy-name", "crud-add-only", "crud-no-own", "crud-foreign-only",
              "crud-deleted-last", "crud-limit", "crud-legacy-capability", "crud-conflict", "crud-rollback",
              "crud-drop", "crud-close", "crud-covered", "crud-switch")
MEMBER_CASES = ("members-basic", "members-empty", "members-noop", "members-cancel", "members-clear",
                "members-paging", "members-limit", "members-video", "members-load-failure",
                "members-media-failure", "members-foreign", "members-duplicate", "members-cycle",
                "members-rollback", "members-conflict", "members-drop", "members-close",
                "members-covered", "members-switch", "members-read-close", "members-read-covered",
                "members-read-switch", "members-video-failure", "members-video-gesture",
                "members-video-close", "members-video-switch", "members-video-quit")
EMPTY_CASES = ("empty-add", "empty-close", "empty-covered", "empty-switch")
CASES = ("tabs", "empty", "reorder", "cancel", "rollback", "conflict", "drop", "load-failure",
         "refresh", "close", "covered", "switch") + CRUD_CASES + MEMBER_CASES + EMPTY_CASES


def run_case(args: argparse.Namespace, evidence: Path, kind: str, theme: str, mode: str) -> dict:
    if mode in MEMBER_CASES:
        return run_members_case(args, evidence, kind, theme, mode)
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
        crud_mode = mode in CRUD_CASES
        crud_mutations, crud_failures, crud_conflicts, crud_held, legacy_omissions = [], [], [], [], []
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
            crud_write = message.get("type") == T.STORY_ALBUM_MUTATE_REQUEST.value
            write_held = False
            if mode == "crud-conflict" and crud_write and own and not crud_conflicts:
                current = app.stories_service.albums("u_alice", "u_alice")
                first = current["albums"][0]
                app.stories_service.mutate_album("u_alice", StoryAlbumRequestPayload(
                    "u_alice", first["album_id"], "update", current["revision"], "Changed elsewhere",
                    [row["story_id"] for row in first["stories"]]))
                crud_conflicts.append(True)
            if crud_write and own and mode in ("crud-close", "crud-covered", "crud-switch") and not crud_held:
                crud_held.append(True)
                write_held = True
                (evidence / "crud-write-held").write_text("ready", encoding="utf-8")
                deadline = time.monotonic() + 3
                while not (evidence / "crud-write-release").is_file():
                    if stopped.wait(.005) or time.monotonic() > deadline:
                        raise TimeoutError("Owned native CRUD hold exceeded original RPC budget")
            response = original_dispatch(message, **kwargs)
            if mode == "crud-legacy-capability" and listing and own:
                assert response["payload"]["has_own_stories"] is True
                legacy_omissions.append(True)
                del response["payload"]["has_own_stories"]
            if crud_write:
                crud_mutations.append(dict(actor=message.get("actor_user_id"), payload=deepcopy(payload),
                    response_type=response.get("type"), revision=response.get("payload", {}).get("revision"),
                    error=response.get("payload", {}).get("code")))
            if write_held:
                (evidence / "crud-write-released").write_text("ready", encoding="utf-8")
            if listing:
                reads.append(dict(actor=message.get("actor_user_id"), owner=payload.get("owner_user_id"),
                    revision=response.get("payload", {}).get("revision")))
            if mutation:
                mutations.append(dict(actor=message.get("actor_user_id"), payload=payload,
                    response_type=response.get("type"), revision=response.get("payload", {}).get("revision"),
                    error=response.get("payload", {}).get("code")))
            if (listing and own and mode in ("close", "covered", "switch", "empty-switch") and not held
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
            if mode == "crud-rollback" and revision == 4 and not crud_failures:
                crud_failures.append("save")
                raise OSError("Owned native CRUD staged-save failure")
            original_save()

        def configure(server) -> None:
            nonlocal dropped
            if mode in ("drop", "crud-drop"):
                dropped = drop_first_reply(server, lambda envelope:
                    envelope.get("type") == T.STORY_ALBUMS_RESPONSE.value
                    and envelope.get("payload", {}).get("revision") == 4, "owner_user_id")

        with local_server(app, configure) as endpoint:
            with Peer(endpoint) as alice, Peer(endpoint) as bob:
                alice.login("alice")
                bob.login("bob")
                options = {"caption": "Actual native album photo", "audience": "only_me", "on_profile": True,
                           "content_b64": base64.b64encode(png()).decode("ascii")}
                own = []
                if mode not in ("crud-no-own", "crud-foreign-only"):
                    own = [request(alice, T.STORY_PUBLISH_REQUEST, options, "story_updated")["story_id"] for _ in range(2)]
                    own.extend(seed_archive(app, alice, 1))
                initial = albums(alice)
                if mode in ("crud-add-only", "crud-foreign-only"):
                    entries = []
                elif mode == "crud-no-own":
                    entries = [("Empty", [])]
                elif mode == "crud-limit":
                    entries = [("Album" + str(index), []) for index in range(100)]
                else:
                    entries = [("L" * 48 if mode == "crud-legacy-name" else "Trips", [own[1], own[0], own[2]]),
                               ("Home", own[1:2]), ("Empty", [])]
                for title, ids in entries:
                    initial = request(alice, T.STORY_ALBUM_MUTATE_REQUEST,
                        {"operation": "create", "revision": initial["revision"], "title": title,
                         "story_ids": ids}, "story_albums_response")
                bob_options = {**options, "audience": "public"} if mode == "crud-foreign-only" else options
                bob_story = request(bob, T.STORY_PUBLISH_REQUEST, bob_options, "story_updated")["story_id"]
                request(bob, T.STORY_ALBUM_MUTATE_REQUEST,
                    {"operation": "create", "revision": 0, "title": "Bob only", "story_ids": [bob_story]},
                    "story_albums_response")
            hidden = None
            if mode not in ("crud-add-only", "crud-no-own", "crud-foreign-only", "crud-limit"):
                hidden = initial["albums"][0]["stories"][-1]
                assert hidden["story_id"] == own[2] and not hidden["on_profile"]
                assert hidden["expires_at_ms"] < int(time.time() * 1000)
            before_stories = set(app.state.stories)
            before_story_state = deepcopy(app.state.stories)
            (evidence / "profile-stories-input.json").write_text(json.dumps({"case": "album-" + mode}), encoding="utf-8")
            settings = evidence / "Telegram-like"
            settings.mkdir()
            (settings / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n", encoding="utf-8")

            def change_source() -> None:
                if mode == "crud-deleted-last":
                    try:
                        while not (evidence / "crud-delete-source-ready").is_file():
                            if stopped.wait(.005):
                                return
                        with Peer(endpoint) as alice:
                            alice.login("alice")
                            for identifier in own:
                                request(alice, T.STORY_MANAGE_REQUEST,
                                    {"story_id": identifier, "operation": "delete"}, "story_updated")
                                source_mutations.append(identifier)
                        (evidence / "crud-source-deleted").write_text("ready", encoding="utf-8")
                    except Exception as failure:
                        fixture_errors.append(type(failure).__name__ + ": " + str(failure))
                    return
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
            if os.name == "nt" and args.platform == "offscreen":
                fonts = Path(environment.get("SystemRoot", "C:/Windows")) / "Fonts"
                if fonts.is_dir():
                    environment["QT_QPA_FONTDIR"] = str(fonts)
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
                    fixture_errors=fixture_errors, worker_stopped=not worker.is_alive(),
                    crud_mutations=crud_mutations, crud_failures=crud_failures, crud_conflicts=crud_conflicts,
                    crud_held=crud_held, legacy_omissions=legacy_omissions), indent=2) + "\n")
            print(output, end="", flush=True)
            assert result.returncode == 0 and "[ok] actual native Story albums " + mode in output
            qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", output)
            assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
            assert not worker.is_alive() and not fixture_errors
            if mode != "crud-deleted-last":
                assert set(app.state.stories) == before_stories and all(not story.views for story in app.state.stories.values())
            if not crud_mode:
                expected_requests = 2 if mode in ("rollback", "conflict") else 1 if mode in ("reorder", "drop") else 0
                assert len(mutations) == expected_requests
                assert len(failures) == int(mode in ("load-failure", "rollback"))
                assert len(conflicts) == int(mode == "conflict") and len(dropped) == int(mode == "drop")
                assert len(held) == int(mode in ("close", "covered", "switch", "empty-switch"))
            with Peer(endpoint) as alice:
                alice.login("alice")
                final = albums(alice)
                empty_candidate_ids = ([row["story_id"] for row in candidate_rows(alice)]
                                       if mode == "empty-add" else [])
            if crud_mode:
                assert not mutations
                assert all(row["actor"] == "u_alice" and row["payload"].get("owner_user_id") == "u_alice"
                           for row in crud_mutations)
                expected_operations = {
                    "crud-basic": ["create", "update", "update", "delete"],
                    "crud-legacy-name": ["update"], "crud-add-only": ["create"],
                    "crud-no-own": ["update", "delete"], "crud-foreign-only": [],
                    "crud-deleted-last": [], "crud-limit": [], "crud-legacy-capability": [],
                    "crud-conflict": ["create", "create"], "crud-rollback": ["create", "create"],
                    "crud-drop": ["create"], "crud-close": ["create"], "crud-covered": ["create"], "crud-switch": ["create"],
                }
                assert [row["payload"]["operation"] for row in crud_mutations] == expected_operations[mode]
                offsets = {"crud-basic": 4, "crud-legacy-name": 1, "crud-add-only": 1, "crud-no-own": 2,
                           "crud-foreign-only": 0, "crud-deleted-last": len(own), "crud-limit": 0,
                           "crud-legacy-capability": 0, "crud-conflict": 2, "crud-rollback": 1,
                           "crud-drop": 1, "crud-close": 1, "crud-covered": 1, "crud-switch": 1}
                assert final["revision"] == initial["revision"] + offsets[mode]
                assert final["has_own_stories"] is (mode not in ("crud-no-own", "crud-foreign-only", "crud-deleted-last"))
                assert len(crud_failures) == int(mode == "crud-rollback")
                assert len(crud_conflicts) == int(mode == "crud-conflict")
                assert len(crud_held) == int(mode in ("crud-close", "crud-covered", "crud-switch"))
                assert len(dropped) == int(mode == "crud-drop")
                assert bool(legacy_omissions) == (mode == "crud-legacy-capability")
                assert not failures and not conflicts and not held
                original_ids = [row["album_id"] for row in initial["albums"]]
                final_ids = [row["album_id"] for row in final["albums"]]
                if mode == "crud-deleted-last":
                    assert source_mutations == own
                    assert set(app.state.stories) == before_stories - set(own)
                    assert app.state.stories == {key: value for key, value in before_story_state.items() if key not in own}
                    assert final_ids == original_ids and all(not row["stories"] for row in final["albums"])
                else:
                    assert not source_mutations
                    assert app.state.stories == before_story_state
                if mode in ("crud-basic", "crud-legacy-name"):
                    assert final_ids == original_ids
                    assert [row["stories"] for row in final["albums"]] == [row["stories"] for row in initial["albums"]]
                    assert final["albums"][0]["title"] == ("مرحبا 🌟" if mode == "crud-basic" else "Native title")
                    assert final["albums"][1:] == initial["albums"][1:]
                    rename = crud_mutations[2 if mode == "crud-basic" else 0]["payload"]
                    assert rename["album_id"] == original_ids[0]
                    assert rename["story_ids"] == [row["story_id"] for row in initial["albums"][0]["stories"]]
                    if mode == "crud-basic":
                        assert crud_mutations[0]["payload"]["title"] == "🌟" * 6
                        assert crud_mutations[1]["payload"]["title"] == "Album 🌟"
                        deleted = crud_mutations[-1]["payload"]["album_id"]
                        assert deleted not in original_ids and deleted.startswith("album_")
                        assert crud_mutations[1]["payload"]["album_id"] == deleted
                elif mode == "crud-no-own":
                    assert final["albums"] == []
                    assert crud_mutations[0]["payload"]["title"] == "Kept"
                    assert crud_mutations[0]["payload"].get("story_ids", []) == []
                elif mode in ("crud-foreign-only", "crud-limit", "crud-legacy-capability"):
                    assert final == initial
                elif mode != "crud-deleted-last":
                    assert len(final["albums"]) == len(initial["albums"]) + 1
                    assert final_ids[:-1] == original_ids and final_ids[-1] not in original_ids
                    assert not final["albums"][-1]["stories"]
                    assert final["albums"][-1]["title"] == ("First Album" if mode == "crud-add-only"
                        else "Held Album" if mode in ("crud-close", "crud-covered", "crud-switch") else "Native Album")
                    if mode == "crud-conflict":
                        assert final["albums"][0]["title"] == "Changed elsewhere"
                        assert final["albums"][0]["stories"] == initial["albums"][0]["stories"]
                        assert final["albums"][1:-1] == initial["albums"][1:]
                        assert crud_mutations[0]["error"] == "story_album_conflict"
                    else:
                        assert final["albums"][:-1] == initial["albums"]
                    if mode == "crud-rollback":
                        assert crud_mutations[0]["error"] == "unknown"
            else:
                assert all(set(item["payload"]["album_ids"]) == {row["album_id"] for row in initial["albums"]}
                           for item in mutations)
                expected_revision = (5 if mode == "conflict" else 4
                    if mode in ("reorder", "drop", "rollback", "refresh", "empty-add") else 3)
                assert final["revision"] == expected_revision
                if not mutations and mode not in ("refresh", "empty-add"):
                    assert final == initial
                if mode == "empty-add":
                    expected_id = empty_candidate_ids[0]
                    assert len(crud_mutations) == 1
                    write = crud_mutations[0]
                    assert write["actor"] == "u_alice"
                    assert write["response_type"] == T.STORY_ALBUMS_RESPONSE.value
                    assert write["payload"]["owner_user_id"] == "u_alice"
                    assert write["payload"]["operation"] == "update"
                    assert write["payload"]["revision"] == initial["revision"]
                    assert write["payload"]["album_id"] == initial["albums"][-1]["album_id"]
                    assert write["payload"]["story_ids"] == [expected_id]
                    assert write["payload"]["title"] == "Empty"
                    assert final["albums"][:-1] == initial["albums"][:-1]
                    assert final["albums"][-1]["album_id"] == initial["albums"][-1]["album_id"]
                    assert [row["story_id"] for row in final["albums"][-1]["stories"]] == [expected_id]
                    observed = json.loads((evidence / "album-source-empty-added.json")
                                          .read_text(encoding="utf-8"))
                    assert observed == [expected_id]
                elif mode in EMPTY_CASES or mode == "empty":
                    assert not crud_mutations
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
            platform=args.platform, font_directory=environment.get("QT_QPA_FONTDIR"),
            images_personally_viewed=False, durable_reload=True, hidden_expired_member=bool(hidden),
            native_crud_case=crud_mode, named_legacy_response_fixture=(mode == "crud-legacy-capability"),
            boundary="Actual requested native case through Core/TCP/durable state, with explicit named save/drop/hold/legacy/source controls. Raw images need separate personal inspection. Other native actions/member editing/drag/full viewer/platform/system/install/whole stages remain separate.")
        (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n")
        return proof



def run_members_case(args: argparse.Namespace, evidence: Path, kind: str, theme: str, mode: str) -> dict:
    """Real member route; malformed responses and hold/save/drop controls are named fixtures."""
    evidence.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="native-album-members-") as temporary:
        workspace = Path(temporary)
        storage = {"state_file" if kind == "json" else "db_file": str(workspace / ("state." + kind))}
        media = workspace / "media"
        app = ServerApplication(**storage, attachment_dir=str(media))
        original_dispatch = app.dispatch
        original_save = app.state.save_runtime_state
        writes, pages, faults, held, dropped, conflicts = [], [], [], [], [], []
        video_reads = []
        stopped = threading.Event()
        read_hold = mode in ("members-read-close", "members-read-covered", "members-read-switch")
        write_hold = mode in ("members-close", "members-covered", "members-switch")
        video_mode = mode.startswith("members-video")
        video_hold = mode in ("members-video-gesture", "members-video-close", "members-video-switch", "members-video-quit")

        def dispatch(message: dict, **kwargs) -> dict:
            payload = message.get("payload", {})
            own = message.get("actor_user_id") == "u_alice"
            listing = own and message.get("type") == T.STORY_LIST_REQUEST.value and payload.get("section") == "album_candidates"
            writing = own and message.get("type") == T.STORY_ALBUM_MUTATE_REQUEST.value
            video_read = (own and pages and message.get("type") == T.STORY_MEDIA_REQUEST.value
                          and payload.get("story_id") == add_id and video_mode)
            holding = not held and ((listing and read_hold) or (writing and write_hold) or (video_read and video_hold))
            if holding:
                held.append("video" if video_read else "read" if listing else "write")
                (evidence / "members-held").write_text("ready", encoding="utf-8")
                deadline = time.monotonic() + 3
                while not (evidence / "members-release").is_file():
                    if stopped.wait(.005) or time.monotonic() > deadline:
                        raise TimeoutError("Owned member hold exceeded original RPC budget")
            if writing and mode == "members-conflict" and not conflicts:
                current = app.stories_service.albums("u_alice", "u_alice")
                first = current["albums"][0]
                app.stories_service.mutate_album("u_alice", StoryAlbumRequestPayload(
                    "u_alice", first["album_id"], "update", current["revision"], "Changed elsewhere",
                    [row["story_id"] for row in first["stories"]]))
                conflicts.append(True)
            if listing and mode == "members-load-failure" and not faults:
                faults.append("load")
                response = app._error_response(correlation_id=message["correlation_id"],
                    session_id=message["session_id"], actor_user_id=message["actor_user_id"],
                    message=ServiceError(ErrorCode.UNKNOWN, "Owned candidate load failure"))
            elif (own and message.get("type") == T.STORY_PHOTO_REQUEST.value
                  and mode == "members-media-failure" and pages and not faults
                  and payload.get("story_id") == add_id):
                faults.append("media")
                response = app._error_response(correlation_id=message["correlation_id"],
                    session_id=message["session_id"], actor_user_id=message["actor_user_id"],
                    message=ServiceError(ErrorCode.UNKNOWN, "Owned candidate thumbnail failure"))
            else:
                response = original_dispatch(message, **kwargs)
            if video_read:
                original = base64.b64decode(response["payload"]["content_b64"])
                assert original == (ROOT / "scripts/fixtures/story-blue.mp4").read_bytes()
                assert payload.get("mark_viewed") is False and response["payload"]["mime_type"] == "video/mp4"
                corrupt = mode == "members-video-failure" and not faults
                video_reads.append(dict(actor=message["actor_user_id"], request=deepcopy(payload),
                    mime_type=response["payload"]["mime_type"], bytes=len(original),
                    sha256=hashlib.sha256(original).hexdigest(), named_invalid_media_fixture=corrupt))
                if corrupt:
                    response["payload"]["content_b64"] = base64.b64encode(b"Owned unprobeable video fixture").decode("ascii")
                    faults.append("video-decode")
                    (evidence / "video-invalid-returned").write_text("ready", encoding="utf-8")
            if listing and not faults:
                if mode == "members-foreign":
                    response["payload"]["stories"][0]["owner_user_id"] = "u_bob"
                    faults.append("foreign-response")
                elif mode == "members-duplicate":
                    response["payload"]["stories"].append(deepcopy(response["payload"]["stories"][0]))
                    faults.append("duplicate-response")
                elif mode == "members-cycle" and payload.get("before"):
                    response["payload"]["next_before"] = payload["before"]
                    faults.append("cyclic-response")
            if listing:
                pages.append(dict(request=deepcopy(payload), response=deepcopy(response)))
            if writing:
                writes.append(dict(actor=message["actor_user_id"], payload=deepcopy(payload), response=deepcopy(response)))
            if holding:
                (evidence / "members-released").write_text("ready", encoding="utf-8")
            return response

        def save() -> None:
            revision = app.state.account_features.get("u_alice", {}).get("story_albums", {}).get("revision")
            if mode == "members-rollback" and revision == 4 and not faults:
                faults.append("save")
                raise OSError("Owned member staged-save failure")
            original_save()

        def configure(server) -> None:
            nonlocal dropped
            if mode == "members-drop":
                dropped = drop_first_reply(server, lambda envelope:
                    envelope.get("type") == T.STORY_ALBUMS_RESPONSE.value
                    and envelope.get("payload", {}).get("revision") == 4, "owner_user_id")

        with local_server(app, configure) as endpoint:
            with Peer(endpoint) as alice, Peer(endpoint) as bob:
                alice.login("alice")
                bob.login("bob")
                options = {"caption": "Real member candidate", "audience": "only_me", "on_profile": False,
                           "content_b64": base64.b64encode(png()).decode("ascii")}
                own = []
                if mode != "members-empty":
                    own = [request(alice, T.STORY_PUBLISH_REQUEST, options, "story_updated")["story_id"] for _ in range(2)]
                    count = 100 if mode == "members-limit" else 52 if mode in ("members-paging", "members-cycle") else 2
                    own.extend(seed_archive(app, alice, count, video=video_mode))
                candidates = candidate_rows(alice)
                candidate_ids = [row["story_id"] for row in candidates]
                initial_ids = []
                add_id = ""
                remove_id = ""
                if candidates:
                    initial_ids = candidate_ids[2:] if mode == "members-limit" else [candidate_ids[-1], candidate_ids[0]]
                    add_id = next(identifier for identifier in candidate_ids if identifier not in initial_ids)
                    if video_mode:
                        add_id = next(row["story_id"] for row in candidates if row["mime_type"] == "video/mp4")
                        initial_ids = [identifier for identifier in initial_ids if identifier != add_id]
                    if mode == "members-limit":
                        remove_id = candidate_ids[2]
                    else:
                        remove_id = initial_ids[0] if mode in ("members-paging", "members-cycle") else initial_ids[-1]
                initial = albums(alice)
                for title, ids in (("L" * 48, initial_ids), ("Other", own[:1]), ("Empty", [])):
                    initial = request(alice, T.STORY_ALBUM_MUTATE_REQUEST,
                        {"operation": "create", "revision": initial["revision"], "title": title,
                         "story_ids": ids}, "story_albums_response")
                foreign = request(bob, T.STORY_PUBLISH_REQUEST, options, "story_updated")["story_id"]
                request(bob, T.STORY_ALBUM_MUTATE_REQUEST,
                    {"operation": "create", "revision": 0, "title": "Bob only", "story_ids": [foreign]},
                    "story_albums_response")
            before_stories = deepcopy(app.state.stories)
            before_reads = deepcopy(app.state.story_read_boundaries)
            (evidence / "profile-stories-input.json").write_text(json.dumps(dict(case="album-" + mode,
                candidate_ids=candidate_ids, add_id=add_id, remove_id=remove_id)), encoding="utf-8")
            settings = evidence / "Telegram-like"
            settings.mkdir()
            (settings / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n", encoding="utf-8")
            environment = {key: value for key, value in os.environ.items()
                           if not key.upper().startswith(("QT_", "QML_", "TELEGRAM_"))}
            environment.update(XDG_CONFIG_HOME=str(evidence), QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1",
                QT_PLUGIN_PATH=str(args.qt_bin.parent / "plugins"),
                QT_QPA_PLATFORM_PLUGIN_PATH=str(args.qt_bin.parent / "plugins/platforms"))
            if os.name == "nt" and args.platform == "offscreen":
                fonts = Path(environment.get("SystemRoot", "C:/Windows")) / "Fonts"
                if fonts.is_dir():
                    environment["QT_QPA_FONTDIR"] = str(fonts)
            environment["PATH"] = str(args.qt_bin) + os.pathsep + environment.get("PATH", "")
            command = [str(args.binary.resolve()), "--ui-profile-stories-smoke", "--host", endpoint[0],
                "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw", "--device", "album-members-native",
                "--cache-file", "", "--smoke-save-dir", str(evidence)]
            started = time.monotonic()
            quit_release = None
            if mode == "members-video-quit":
                def release_at_quit() -> None:
                    while not stopped.wait(.005):
                        if (evidence / "video-quit-armed").is_file():
                            if not stopped.wait(.1):
                                (evidence / "members-release").write_text("ready", encoding="utf-8")
                            return
                quit_release = threading.Thread(target=release_at_quit)
                quit_release.start()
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
                if quit_release:
                    quit_release.join()
                if "output" in locals():
                    (evidence / "original-native.log").write_text(output, encoding="utf-8")
                    (evidence / "original-native-status.json").write_text(json.dumps(status, indent=2) + "\n")
                (evidence / "service-observations.json").write_text(json.dumps(dict(
                    writes=writes, pages=pages, faults=faults, held=held, dropped=dropped,
                    conflicts=conflicts, video_reads=video_reads), indent=2) + "\n")
            print(output, end="", flush=True)
            assert result.returncode == 0 and "[ok] actual native Story albums " + mode in output
            qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", output)
            assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
            assert app.state.stories == before_stories and app.state.story_read_boundaries == before_reads
            assert all(row["actor"] == "u_alice" and row["payload"]["owner_user_id"] == "u_alice"
                       and row["payload"]["operation"] == "update"
                       and row["payload"]["album_id"] == initial["albums"][0]["album_id"]
                       and row["payload"]["title"] == "L" * 48 for row in writes)
            read_only = read_hold or mode in ("members-noop", "members-cancel", "members-empty",
                                            "members-video-close", "members-video-switch", "members-video-quit")
            expected_writes = 0 if read_only else 2 if mode in ("members-paging", "members-cycle", "members-rollback") else 1
            assert len(writes) == expected_writes
            assert len(dropped) == int(mode == "members-drop")
            assert len(conflicts) == int(mode == "members-conflict")
            assert len(held) == int(read_hold or write_hold or video_hold)
            if video_mode:
                assert video_reads and len(faults) == int(mode == "members-video-failure")
            if mode == "members-video-quit":
                drain = json.loads((evidence / "video-quit-drained.json").read_text())
                assert drain["active_before"] > 0 and drain["active_after"] == 0 and drain["released"]
            with Peer(endpoint) as alice:
                alice.login("alice")
                final = albums(alice)
                assert candidate_rows(alice) == candidates
            if read_only:
                assert final == initial
            elif mode == "members-conflict":
                assert writes[0]["response"]["payload"]["code"] == "story_album_conflict"
                assert final["albums"][0]["title"] == "Changed elsewhere"
                assert final["albums"][0]["stories"] == initial["albums"][0]["stories"]
                assert final["revision"] == 4
            else:
                expected_ids = [] if mode == "members-clear" else [*initial_ids, add_id]
                if mode in ("members-paging", "members-cycle", "members-limit"):
                    expected_ids.remove(remove_id)
                assert [row["story_id"] for row in final["albums"][0]["stories"]] == expected_ids
                assert final["albums"][0]["title"] == "L" * 48
                assert final["revision"] == (5 if mode in ("members-paging", "members-cycle") else 4)
            assert final["albums"][1:] == initial["albums"][1:]
            assert [row["album_id"] for row in final["albums"]] == [row["album_id"] for row in initial["albums"]]
        restored = ServerApplication(**storage, attachment_dir=str(media))
        with local_server(restored) as endpoint, Peer(endpoint) as alice:
            alice.login("alice")
            assert albums(alice) == final and candidate_rows(alice) == candidates
        frames = [dict(name=path.name, bytes=path.stat().st_size,
            sha256=hashlib.sha256(path.read_bytes()).hexdigest()) for path in sorted(evidence.glob("*.png"))]
        assert frames
        proof = dict(passed=True, case=mode, storage=kind, theme=theme, status=status, frames=frames,
            platform=args.platform, font_directory=environment.get("QT_QPA_FONTDIR"),
            images_personally_viewed=False, durable_reload=True, native_members_case=True,
            named_response_fixture=mode in ("members-foreign", "members-duplicate", "members-cycle"),
            boundary="Actual own member UI/Core/TCP/durable update and catalogue; video cases use actual decoded MP4 frame/time with named invalid/held media fixtures. Other clock/save/drop/hold/malformed-response controls are explicit. Original images require separate inspection; drag/sharing/full viewer/system/install/whole stages remain open.")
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
