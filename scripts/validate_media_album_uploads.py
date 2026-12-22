"""Owned ordinary photo/video albums over real durable services.

Generated PNGs and the hash-bound synthetic H264/AAC MP4 are fixtures. Document
metadata follows the existing client-probed contract; no server decoding is claimed.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from copy import deepcopy
import json
import hashlib
import multiprocessing
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_attachment_send_once import send_upload_chunks
from scripts.validate_business_bot_video import video_fixture
from scripts.validate_chat_photo_albums import PHOTOS, rejection
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_scheduled_photo_album_forward import expect, history, photo_bytes
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import ErrorCode, MessageType
from server.server.services.group_policy import GroupPermission
from server.server.state import ConversationRecord

TARGET = "conv_alice_bob"
INIT = MessageType.MEDIA_ALBUM_UPLOAD_INIT_REQUEST
COMPLETE = MessageType.MEDIA_ALBUM_UPLOAD_COMPLETE_REQUEST
DOCUMENT = {"kind": "regular", "width": 128, "height": 72, "duration_ms": 1000}


def parts(shape: str, count: int) -> list[dict]:
    video, _ = video_fixture()
    result = []
    for index in range(count):
        is_video = shape == "videos" or index % 2 == 1
        photo = PHOTOS[index % len(PHOTOS)]
        body = video if is_video else photo[1]
        part = {"filename": f"media-source-{index}." + ("mp4" if is_video else "png"),
                "mime_type": "video/mp4" if is_video else "image/png", "body": body,
                "size_bytes": len(body), "text": f"Media {index}", "formatting": photo[3]}
        if is_video:
            part["document_media"] = dict(DOCUMENT)
        result.append(part)
    return result


def payload(key: str, members: list[dict], **options) -> dict:
    return {"conversation_id": TARGET, "request_id": key,
            "files": [{name: value for name, value in part.items() if name != "body"}
                      for part in members], "options": {"clear_draft": False, **options}}


def prepare(peer: Peer, key: str, members: list[dict], **options) -> str:
    result = peer.request(INIT, payload(key, members, **options))
    assert result["type"] == "attachment_upload_init_response", result
    assert result["payload"]["request_id"] == key
    identifier = result["payload"]["upload_id"]
    send_upload_chunks(peer, identifier, key, b"".join(part["body"] for part in members), 65536)
    return identifier


def complete(peer: Peer, upload_id: str, key: str) -> dict:
    return peer.request(COMPLETE, {"upload_id": upload_id, "request_id": key})


def send(peer: Peer, key: str, members: list[dict], **options) -> dict:
    result = complete(peer, prepare(peer, key, members, **options), key)
    assert result["type"] == "media_album_send_response", result
    return result["payload"]


def canonical_row(row: dict) -> dict:
    result = dict(row)
    if "conversation_id" in result:
        assert result.pop("conversation_id") == TARGET
    # Sync supplies these existing defaults; delivery uses a smaller projection.
    for name, default in (("edited", False), ("deleted", False), ("pinned", False),
                          ("reaction_summary", "")):
        result.setdefault(name, default)
    return result


def api_checks(records: list[dict], evidence: Path) -> None:
    for backend in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="owned-media-album-api-") as temporary:
            directory = Path(temporary)
            storage = {"state_file" if backend == "json" else "db_file": str(directory / "state"),
                       "attachment_dir": str(directory / "blobs")}
            app = ServerApplication(**storage)
            all_members = {}
            with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                features = expect(alice, MessageType.ACCOUNT_FEATURES_GET_REQUEST,
                                  {}, "account_features_response")
                assert features["media_album_send_supported"] is True
                app.drafts_service.save("u_alice", TARGET, "Retain media cloud draft")
                draft = deepcopy(app.drafts_service.get("u_alice", TARGET))
                for shape, count, silent in (("mixed", 2, False), ("videos", 2, True),
                                             ("mixed", 10, True)):
                    members = parts(shape, count)
                    key = f"media.album.{shape}.{count}"
                    options = {"silent": silent, "reply_to_message_id": "msg_1"}
                    result = send(alice, key, members, **options)
                    assert not result["replayed"] and len(result["messages"]) == count
                    assert result["message_ids"] == [row["message_id"] for row in result["messages"]]
                    assert len(set(result["message_ids"])) == count
                    assert len({row["grouped_id"] for row in result["messages"]}) == 1
                    for row, part in zip(result["messages"], members):
                        assert row["mime_type"] == part["mime_type"] and row["filename"] == part["filename"]
                        assert row.get("document_media") == part.get("document_media")
                        assert row["text"] == part["text"] and row["silent"] is silent
                        assert row["reply_to_message_id"] == "msg_1"
                        assert not row["scheduled"] and not row["scheduled_at_ms"]
                        expected = part["formatting"]
                        assert row.get("formatting") == (expected if expected["spans"] or expected["blocks"] else None)
                        assert photo_bytes(bob, row) == part["body"]
                        all_members[row["message_id"]] = (row, part["body"])
                    replay = send(alice, key, members, **options, scheduled_at_ms=0)
                    assert replay["replayed"] and replay["message_ids"] == result["message_ids"]
                    assert replay["messages"] == result["messages"]
                    assert app.drafts_service.get("u_alice", TARGET) == draft
                    records.append({"backend": backend, "case": "ordinary-canonical-replay",
                                    "shape": shape, "count": count, "passed": True})
                    print("[ok] media album API", backend, shape, count, flush=True)
                before = deepcopy(app.state._runtime_payload())
                invalid = []
                for change in (None, {**DOCUMENT, "kind": "animation"},
                               {**DOCUMENT, "kind": "video_note"}, {**DOCUMENT, "width": True},
                               {**DOCUMENT, "width": 0, "height": 0}, {**DOCUMENT, "duration_ms": 0},
                               {**DOCUMENT, "width": 67108865, "height": 1},
                               {**DOCUMENT, "duration_ms": 9007199254740992},
                               {**DOCUMENT, "duration_ms": True}):
                    members = parts("videos", 2)
                    members[0]["document_media"] = change
                    invalid.append(payload(f"invalid.media.{len(invalid)}", members))
                for count in (1, 11):
                    invalid.append(payload(f"invalid.media.count.{count}", parts("videos", count)))
                for field, value in (("filename", "../outside.mp4"), ("filename", "x" * 256),
                                     ("size_bytes", True), ("size_bytes", 64 * 1024 * 1024 + 1),
                                     ("mime_type", "video/webm")):
                    members = parts("videos", 2)
                    members[0][field] = value
                    invalid.append(payload(f"invalid.media.part.{len(invalid)}", members))
                photos = parts("mixed", 2)
                photos[1] = {**photos[0], "filename": "other.png"}
                invalid.append(payload("invalid.media.photos.only", photos))
                for option in ({"scheduled_at_ms": -1}, {"scheduled_at_ms": True},
                               {"schedule_repeat_period": 86400}, {"clear_draft": True}):
                    invalid.append(payload(f"invalid.media.option.{len(invalid)}", parts("mixed", 2), **option))
                for request in invalid:
                    too_large = any(type(part["size_bytes"]) is int and part["size_bytes"] > 64 * 1024 * 1024
                                    for part in request["files"])
                    rejection(alice.request(INIT, request),
                              ErrorCode.UPLOAD_TOO_LARGE if too_large else ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
                    assert app.state._runtime_payload() == before
                rejection(alice.request(MessageType.PHOTO_ALBUM_UPLOAD_INIT_REQUEST,
                                        payload("strict.old.photo", parts("mixed", 2))))
                assert app.state._runtime_payload() == before
                records.append({"backend": backend, "case": "typed-refusal-old-photo-strict",
                                "negative_requests": len(invalid) + 1, "passed": True})
                originals = parts("mixed", 2)
                upload = prepare(alice, "media.binding", originals)
                before = deepcopy(app.state._runtime_payload())
                rejection(complete(bob, upload, "media.binding"), ErrorCode.UNKNOWN_UPLOAD)
                rejection(complete(alice, upload, "media.wrong.key"), ErrorCode.UNKNOWN_UPLOAD)
                for route in (MessageType.PHOTO_ALBUM_UPLOAD_COMPLETE_REQUEST,
                              MessageType.ATTACHMENT_UPLOAD_COMPLETE_ONCE_REQUEST):
                    rejection(alice.request(route, {"upload_id": upload, "request_id": "media.binding"}),
                              ErrorCode.UNKNOWN_UPLOAD)
                assert app.state._runtime_payload() == before
                bound = complete(alice, upload, "media.binding")["payload"]
                for row, part in zip(bound["messages"], originals):
                    all_members[row["message_id"]] = (row, part["body"])
                changed = deepcopy(originals)
                changed[1]["document_media"]["duration_ms"] += 1
                upload = prepare(alice, "media.binding", changed)
                rejection(complete(alice, upload, "media.binding"), ErrorCode.INVALID_INPUT_PAYLOAD)
                for permission, members in ((GroupPermission.PHOTO, parts("mixed", 2)),
                                             (GroupPermission.VIDEO, parts("videos", 2))):
                    conversation = "media-authority-" + permission.name.lower()
                    app.state.conversations[conversation] = ConversationRecord(conversation,
                        ["u_alice", "u_bob"], roles={"u_bob": "owner"}, peer_kind="group")
                    key = "media.authority." + permission.name.lower()
                    request = payload(key, members)
                    request["conversation_id"] = conversation
                    initialized = expect(alice, INIT, request, "attachment_upload_init_response")
                    upload = initialized["upload_id"]
                    send_upload_chunks(alice, upload, key, b"".join(part["body"] for part in members), 65536)
                    policy = app.chat_service.group_policy(conversation, "u_bob", None, None, None)[0]
                    app.chat_service.group_policy(conversation, "u_bob",
                        policy.allowed & ~int(permission), 0, policy.revision)
                    before = deepcopy(app.state._runtime_payload())
                    files = {path.name for path in Path(storage["attachment_dir"]).glob("*.bin")}
                    rejection(complete(alice, upload, key), ErrorCode.GROUP_SEND_FORBIDDEN)
                    assert app.state._runtime_payload() == before
                    assert {path.name for path in Path(storage["attachment_dir"]).glob("*.bin")} == files
                records.append({"backend": backend, "case": "actor-purpose-key-and-current-photo-video-permissions",
                                "partial_effects": False, "passed": True})
                originals = parts("mixed", 2)
                upload = prepare(alice, "media.atomic.save", originals)
                before = deepcopy(app.state._runtime_payload())
                existing = {path.name for path in Path(storage["attachment_dir"]).glob("*.bin")}
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned media save fault")):
                    rejection(complete(alice, upload, "media.atomic.save"), ErrorCode.UNKNOWN)
                assert app.state._runtime_payload() == before
                assert {path.name for path in Path(storage["attachment_dir"]).glob("*.bin")} == existing
                put = app.chat_service._attachment_store.put
                calls = []

                def fail_second(identifier: str, content: bytes) -> str:
                    calls.append(identifier)
                    if len(calls) == 2:
                        raise OSError("Owned media second blob fault")
                    return put(identifier, content)

                upload = prepare(alice, "media.atomic.blob", originals)
                with patch.object(app.chat_service._attachment_store, "put", side_effect=fail_second):
                    rejection(complete(alice, upload, "media.atomic.blob"), ErrorCode.UNKNOWN)
                assert len(calls) == 2 and app.state._runtime_payload() == before
                assert {path.name for path in Path(storage["attachment_dir"]).glob("*.bin")} == existing

                def concurrent(_: int) -> dict:
                    with Peer(address) as other:
                        other.credential, other.actor = alice.credential, alice.actor
                        return send(other, "media.concurrent", originals)

                with ThreadPoolExecutor(max_workers=4) as executor:
                    results = list(executor.map(concurrent, range(4)))
                assert all(result["message_ids"] == results[0]["message_ids"] for result in results)
                assert sum(not result["replayed"] for result in results) == 1
                for row, part in zip(results[0]["messages"], originals):
                    all_members[row["message_id"]] = (row, part["body"])
                records.append({"backend": backend, "case": "save-blob-rollback-and-concurrency",
                                "single_canonical_effect": True, "passed": True})
                receipts = deepcopy(app.state.message_send_receipts)
            restored = ServerApplication(**storage)
            with local_server(restored) as address, Peer(address) as bob:
                bob.login("bob")
                snapshot = expect(bob, MessageType.CONVERSATION_SYNC,
                    {"conversation_ids": [TARGET], "history_limits": {TARGET: 100}}, "conversation_sync")
                assert len(snapshot["conversations"]) == 1
                room = snapshot["conversations"][0]
                assert room["conversation_id"] == TARGET
                visible = {row["message_id"]: row for row in room["messages"]}
                assert set(all_members).issubset(visible)
                for identifier, (original, body) in all_members.items():
                    if canonical_row(visible[identifier]) != canonical_row(original):
                        (evidence / (backend + "-restart-difference.json")).write_bytes(json.dumps({
                            "message_id": identifier, "original": original, "restored": visible[identifier],
                            "changed_fields": [key for key in original.keys() | visible[identifier].keys()
                                               if original.get(key) != visible[identifier].get(key)],
                        }, indent=2).encode("utf-8"))
                    assert canonical_row(visible[identifier]) == canonical_row(original)
                    assert photo_bytes(bob, visible[identifier]) == body
                assert restored.state.message_send_receipts == receipts
                assert restored.drafts_service.get("u_alice", TARGET) == draft
            records.append({"backend": backend, "case": "durable-reconstruction-byte-order",
                            "members": len(all_members), "passed": True})


def sdk_checks(binary: Path, records: list[dict], evidence: Path) -> None:
    fixture = evidence / "sdk-fixtures"
    fixture.mkdir()
    photo = fixture / "first.png"
    video = fixture / "second.mp4"
    photo.write_bytes(PHOTOS[0][1])
    video.write_bytes(video_fixture()[0])
    modes = ("normal", "videos", "ten", "invalid", "drop", "cap-missing", "cap-false",
             "bad-document", "bad-mime", "bad-order", "bad-actor", "bad-type")
    for backend in ("json", "sqlite"):
        for mode in modes:
            with tempfile.TemporaryDirectory(prefix="owned-media-sdk-") as temporary:
                directory = Path(temporary)
                app = ServerApplication(**{
                    "state_file" if backend == "json" else "db_file": str(directory / "state"),
                    "attachment_dir": str(directory / "blobs")})
                dispatch = app.dispatch
                calls = []
                witnessed = []
                dropped = []

                def mutate(message: dict, **options) -> dict:
                    result = dispatch(message, **options)
                    if message.get("type") == INIT.value:
                        calls.append(deepcopy(message["payload"]))
                    if mode.startswith("cap-") and result.get("type") == "account_features_response":
                        result = deepcopy(result)
                        if mode == "cap-missing":
                            result["payload"].pop("media_album_send_supported")
                        else:
                            result["payload"]["media_album_send_supported"] = False
                    if mode.startswith("bad-") and result.get("type") == "media_album_send_response" and not witnessed:
                        result = deepcopy(result)
                        witnessed.append(mode)
                        if mode == "bad-document":
                            result["payload"]["messages"][1]["document_media"]["duration_ms"] += 1
                        elif mode == "bad-mime":
                            result["payload"]["messages"][1]["mime_type"] = "application/octet-stream"
                        elif mode == "bad-order":
                            result["payload"]["messages"].reverse()
                        elif mode == "bad-actor":
                            result["actor_user_id"] = "u_bob"
                        elif mode == "bad-type":
                            result["type"] = "photo_album_send_response"
                    return result

                app.dispatch = mutate

                def configure(server) -> None:
                    nonlocal dropped
                    if mode == "drop":
                        dropped = drop_first_reply(server,
                            lambda frame: frame.get("type") == "media_album_send_response", "request_id")

                with local_server(app, configure=configure) as address:
                    result = subprocess.run([str(binary), str(address[1]), "media-" + mode,
                        str(photo), str(video)], capture_output=True, text=True, timeout=90)
                (evidence / f"sdk-{backend}-{mode}.log").write_bytes(
                    (result.stdout + result.stderr).encode("utf-8"))
                assert result.returncode == 0, (backend, mode, result.stdout, result.stderr)
                if mode.startswith("cap-") or mode == "invalid":
                    assert not calls
                if mode.startswith("bad-"):
                    assert witnessed == [mode]
                if mode == "drop":
                    # Initial send, reconnect retry, then explicit committed replay.
                    assert dropped == ["sdk.ordinary.album"] and len(calls) == 3, (dropped, len(calls))
                restored = ServerApplication(**{
                    "state_file" if backend == "json" else "db_file": str(directory / "state"),
                    "attachment_dir": str(directory / "blobs")})
                assert restored.state.message_send_receipts == app.state.message_send_receipts
                records.append({"backend": backend, "case": "real-sdk", "mode": mode,
                                "init_count": len(calls), "passed": True})
                print("[ok] media SDK", backend, mode, flush=True)


def native_serve(pipe, database: str, port: int, drop: bool, old_capability: bool,
                 clock_offset: float = 0, old_schedule_capability: bool = False,
                 drop_excluded_request_id: str = "", feature_overrides: dict | None = None) -> None:
    try:
        clock = lambda: time.time() + clock_offset
        app = ServerApplication(db_file=database, clock=clock)
        app.chat_service._now_ms = lambda: int(clock() * 1000)
        if clock_offset:
            app.chat_service.release_due_scheduled(now_ms=int(clock() * 1000))
        original = app.dispatch
        observations = {"init_keys": [], "replays": [], "scalar_init": 0}

        def dispatch(message: dict, **options) -> dict:
            kind = message.get("type")
            if kind == INIT.value:
                observations["init_keys"].append(message["payload"]["request_id"])
            elif kind in ("attachment_upload_init_once_request", "photo_album_upload_init_request"):
                observations["scalar_init"] += 1
            response = original(message, **options)
            if response.get("type") == "account_features_response":
                if old_capability:
                    response["payload"].pop("media_album_send_supported", None)
                if old_schedule_capability:
                    response["payload"].pop("media_album_send_schedule_supported", None)
                for name, value in (feature_overrides or {}).items():
                    if value is None:
                        response["payload"].pop(name, None)
                    else:
                        response["payload"][name] = value
            if response.get("type") == "media_album_send_response":
                observations["replays"].append(response["payload"]["replayed"])
            return response

        app.dispatch = dispatch
        with ThreadedControlPlaneServer(("127.0.0.1", port), app) as server:
            dropped = drop_first_reply(server, lambda frame: (
                frame.get("type") == "media_album_send_response"
                and (not drop_excluded_request_id
                     or frame.get("payload", {}).get("request_id") != drop_excluded_request_id)
                and not frame.get("correlation_id", "").startswith("push_")), "request_id") if drop else []
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            pipe.send(("ready", server.server_address[1], os.getpid()))
            try:
                assert pipe.recv() == "stop"
            finally:
                server.shutdown()
                worker.join(5)
                assert not worker.is_alive()
        pipe.send(("stopped", {**observations, "dropped": dropped}))
    finally:
        pipe.close()


@contextmanager
def native_service(database: Path, port: int = 0, *, drop: bool = False,
                   old_capability: bool = False, clock_offset: float = 0,
                   old_schedule_capability: bool = False, drop_excluded_request_id: str = "",
                   feature_overrides: dict | None = None):
    context = multiprocessing.get_context("spawn")
    parent, child = context.Pipe()
    process = context.Process(target=native_serve,
        args=(child, str(database), port, drop, old_capability, clock_offset,
              old_schedule_capability, drop_excluded_request_id, feature_overrides))
    process.start()
    child.close()
    state = {}
    try:
        assert parent.poll(15), "Owned media service did not start"
        kind, actual_port, pid = parent.recv()
        assert kind == "ready" and pid == process.pid
        state.update(port=actual_port, pid=pid)
        yield state
    finally:
        if process.is_alive():
            parent.send("stop")
        process.join(10)
        if process.is_alive():
            process.terminate()  # Only the child created by this fixture.
            process.join(5)
            raise AssertionError("Owned media service did not stop")
        assert process.exitcode == 0 and parent.poll(3)
        kind, observed = parent.recv()
        assert kind == "stopped"
        state["observed"] = observed
        parent.close()


def native_checks(args, records: list[dict], evidence: Path) -> None:
    binary = args.native_binary.resolve()
    qt_bin = args.qt_bin.resolve()
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    environment = os.environ.copy()
    environment.update(QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    fixture = evidence / "native-video.mp4"
    fixture.write_bytes(video_fixture()[0])
    cases = (("ordinary", 2, False), ("ordinary", 2, True), ("ordinary", 10, False),
             ("stash", 2, False), ("stash", 10, False), ("offline", 2, False),
             ("cache-save-failure", 2, False), ("corrupt-body", 2, False),
             ("old-capability", 2, False), ("schedule-refusal", 2, False))
    for case, count, videos_only in cases:
        label = f"native-{case}-{count}-" + ("videos" if videos_only else "mixed")
        if args.native_case and label not in args.native_case:
            continue
        destination = evidence / label
        destination.mkdir()
        with tempfile.TemporaryDirectory(prefix="owned-native-media-") as temporary:
            directory = Path(temporary)
            ui = directory / "ui"
            preferences = ui / "Telegram-like"
            preferences.mkdir(parents=True)
            (preferences / "app_desktop_workflow_test.ini").write_bytes((
                "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n"
            ).encode("utf-8"))
            database = directory / "service.sqlite"

            def launch(phase: str, port: int) -> dict:
                (ui / "photo-album-input.json").write_bytes(json.dumps({
                    "phase": phase, "case": case, "count": count, "media_album": True,
                    "videos_only": videos_only, "video_fixture": str(fixture.resolve()),
                    "scheduled_at_ms": ((int(time.time() * 1000) + 179999) // 60000) * 60000
                        if case == "schedule-refusal" else 0,
                }).encode("utf-8"))
                command = [str(binary), "--ui-photo-album-outbox-smoke", "--host", "127.0.0.1",
                    "--port", str(port), "--user", "alice", "--password", "alice_pw",
                    "--device", "owned-native-media-album", "--cache-file", str(ui / "owned-media-cache"),
                    "--smoke-save-dir", str(ui)]
                with (destination / (phase + ".log")).open("w", encoding="utf-8") as log:
                    result = subprocess.run(command, cwd=ROOT, env=environment,
                        stdout=log, stderr=subprocess.STDOUT, timeout=90)
                for pattern in ("photo-album-*", "media-album-video-*"):
                    for path in ui.glob(pattern):
                        if path.is_file():
                            shutil.copy2(path, destination / path.name)
                assert result.returncode == 0, (label, phase, str(destination))
                log = (destination / (phase + ".log")).read_text(encoding="utf-8")
                assert "[qt-version] compile=6.11.3 runtime=6.11.3" in log
                return json.loads((ui / f"photo-album-{phase}.json").read_text(encoding="utf-8"))

            lost = case in {"ordinary", "stash", "corrupt-body"}
            with native_service(database, drop=lost, old_capability=case == "old-capability",
                    old_schedule_capability=case == "schedule-refusal") as first:
                sent = launch("first", first["port"])
            assert first["observed"]["scalar_init"] == 0
            if case == "cache-save-failure":
                assert sent["cache_save_failed"] and not first["observed"]["init_keys"]
                records.append({"case": label, "passed": True, "admission_refused_before_transport": True})
                continue
            if case in {"old-capability", "schedule-refusal"}:
                assert sent["refused"] and sent["prepared_sheet_kept"]
                assert first["observed"] == {"init_keys": [], "replays": [], "scalar_init": 0, "dropped": []}
                records.append({"case": label, "passed": True, "no_send_rpc": True,
                                "prepared_sheet_kept": True})
                continue
            key = sent["request_id"]
            assert sent["member_count"] == count and sent["protected_cache_verified"]
            assert sent["original_sources_removed"] and sent["pending_original_previews_verified"]
            assert first["observed"]["dropped"] == ([key] if lost else [])
            with native_service(database, first["port"]) as restored:
                recovered = launch("restore", restored["port"])
                if case != "corrupt-body":
                    with Peer(("127.0.0.1", restored["port"])) as bob:
                        bob.login("bob")
                        room = expect(bob, MessageType.CONVERSATION_SYNC,
                            {"conversation_ids": [TARGET]}, "conversation_sync")["conversations"][0]
                        members = [row for row in room["messages"] if row["message_id"] in recovered["message_ids"]]
                        assert [row["message_id"] for row in members] == recovered["message_ids"]
                        assert len(members) == count and len({row["grouped_id"] for row in members}) == 1
                        for index, row in enumerate(members):
                            video = videos_only or index % 2 == 1
                            assert row["mime_type"] == ("video/mp4" if video else "image/png")
                            assert row.get("document_media") == (DOCUMENT if video else None)
                            assert row["silent"] and row["reply_to_message_id"] == "msg_1"
                            body = photo_bytes(bob, row)
                            assert hashlib.sha256(body).hexdigest() == sent["body_sha256"][index]
                            if video:
                                assert body == video_fixture()[0]
            assert first["pid"] != restored["pid"] and sent["client_pid"] != recovered["client_pid"]
            assert recovered["request_id"] == key and not restored["observed"]["scalar_init"]
            if case == "corrupt-body":
                assert recovered["body_read_refused"] and not restored["observed"]["init_keys"]
            else:
                assert recovered["actual_retry_action"] and recovered["canonical_previews_verified"]
                assert restored["observed"]["init_keys"] == [key]
                assert restored["observed"]["replays"] == [lost]
            records.append({"case": label, "passed": True, "request_id": key,
                "client_pids": [sent["client_pid"], recovered["client_pid"]],
                "service_pids": [first["pid"], restored["pid"]], "exact_original_bytes": True})
            print("[ok]", label, "native member playback and protected process recovery", flush=True)
    assert hashlib.sha256(binary.read_bytes()).hexdigest() == binary_hash


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--sdk-only", action="store_true")
    parser.add_argument("--native-binary", type=Path)
    parser.add_argument("--native-only", action="store_true")
    parser.add_argument("--native-case", action="append")
    parser.add_argument("--qt-bin", type=Path, default=Path("C:/Qt/6.11.3/msvc2022_64/bin"))
    parser.add_argument("--platform", default="windows")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--source-manifest", type=Path)
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    expected = None
    if args.source_manifest:
        expected = json.loads(args.source_manifest.read_text(encoding="utf-8"))["frozen_inputs"]
        names = list(expected)
    else:
        repository = subprocess.check_output(["git", "rev-parse", "--show-toplevel"], cwd=ROOT, text=True).strip()
        assert Path(repository).resolve() == ROOT, "Isolated source requires its explicit manifest"
        names = subprocess.check_output(["git", "ls-files"], cwd=ROOT, text=True).splitlines()
        names.append(str(Path(__file__).resolve().relative_to(ROOT)))
    frozen = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in names}
    assert expected is None or frozen == expected, "Source differs from the declared manifest"
    records = []
    proof = {"passed": False, "cases": records, "whole_stages_accepted": False,
             "validation_type": ("real-product-path native Qt/Core/SDK/TCP/SQLite/protected cache/processes"
                                 if args.native_only else "real-product-path owned TCP JSON/SQLite with named fixtures"),
             "fixtures": "Synthetic PNG/MP4, client-declared existing regular metadata and owned save/blob faults"}
    try:
        if not args.sdk_only and not args.native_only:
            api_checks(records, args.evidence_dir)
        if args.sdk_binary:
            sdk_checks(args.sdk_binary.resolve(), records, args.evidence_dir)
        else:
            assert not args.sdk_only, "SDK-only requires a binary"
        if args.native_binary:
            native_checks(args, records, args.evidence_dir)
        else:
            assert not args.native_only, "Native-only requires a binary"
        assert all(hashlib.sha256((ROOT / name).read_bytes()).hexdigest() == digest
                   for name, digest in frozen.items()), "Runtime source changed during validation"
        proof["passed"] = True
    except BaseException as error:
        proof["error"] = {"type": type(error).__name__, "message": str(error)}
        raise
    finally:
        proof["source_sha256"] = frozen
        proof["source_unchanged"] = all(hashlib.sha256((ROOT / name).read_bytes()).hexdigest() == digest
                                        for name, digest in frozen.items())
        (args.evidence_dir / "proof.json").write_bytes(json.dumps(proof, indent=2).encode("utf-8"))
    print("[ok] media album validation", len(records), flush=True)


if __name__ == "__main__":
    main()
