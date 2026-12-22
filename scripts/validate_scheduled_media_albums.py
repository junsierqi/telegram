"""Exercise ordinary scheduled media groups through owned real services and UI.

PNG/H264-AAC inputs, captured Stash, instance clocks, response malformations and
owned persistence/reply faults are explicit fixtures. No server video decoder or
atomic all-member due publication is claimed.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_attachment_send_once import send_upload_chunks
from scripts.validate_business_bot_video import video_fixture
from scripts.validate_chat_photo_albums import PHOTOS, rejection
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_media_album_uploads import (
    COMPLETE, DOCUMENT, INIT, TARGET, complete, native_service, parts, payload, prepare, send,
)
from scripts.validate_scheduled_photo_album_forward import expect, history, photo_bytes, queue
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType
from server.server.services.group_policy import GroupPermission
from server.server.state import ConversationRecord

CAPABILITY = "media_album_send_schedule_supported"
GALLERY_SEED_KEY = "fixture.gallery.seed"


def storage_options(folder: Path, backend: str) -> dict:
    assert folder.resolve().parent == Path(tempfile.gettempdir()).resolve()
    return {"state_file" if backend == "json" else "db_file": str(folder / "state"),
            "attachment_dir": str(folder / "blobs")}


def clocked_app(storage: dict, offset: list[float]) -> ServerApplication:
    clock = lambda: time.time() + offset[0]
    app = ServerApplication(clock=clock, **storage)
    app.chat_service._now_ms = lambda: int(clock() * 1000)
    return app


def assert_member(row: dict, part: dict, options: dict) -> None:
    assert row["filename"] == part["filename"] and row["mime_type"] == part["mime_type"]
    assert row.get("document_media") == part.get("document_media")
    assert row["text"] == part["text"] and row["silent"] is options.get("silent", False)
    assert row["reply_to_message_id"] == options.get("reply_to_message_id", "")
    formatting = part["formatting"]
    assert row.get("formatting") == (formatting if formatting["spans"] or formatting["blocks"] else None)


def api_checks(records: list[dict]) -> None:
    for backend in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="owned-scheduled-media-api-") as temporary:
            storage = storage_options(Path(temporary), backend)
            offset = [0.0]
            app = clocked_app(storage, offset)
            groups = []
            deleted = set()
            originals = {}
            with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                features = expect(alice, MessageType.ACCOUNT_FEATURES_GET_REQUEST,
                                  {}, "account_features_response")
                assert features[CAPABILITY] is True
                app.drafts_service.save("u_alice", TARGET, "Retain scheduled media cloud draft")
                draft = deepcopy(app.drafts_service.get("u_alice", TARGET))
                before = {row["message_id"] for row in history(bob)}
                due = int(time.time() * 1000) + 120000
                for shape, count, silent in (("mixed", 2, False), ("videos", 2, True),
                                             ("mixed", 10, True), ("videos", 10, False)):
                    members = parts(shape, count)
                    key = f"scheduled.media.{shape}.{count}"
                    options = {"scheduled_at_ms": due, "silent": silent, "reply_to_message_id": "msg_1"}
                    result = send(alice, key, members, **options)
                    ids = result["message_ids"]
                    assert not result["replayed"] and ids == [row["message_id"] for row in result["messages"]]
                    assert len(ids) == len(set(ids)) == count
                    assert len({row["grouped_id"] for row in result["messages"]}) == 1
                    for row, part in zip(result["messages"], members):
                        assert_member(row, part, options)
                        assert row["scheduled"] and row["scheduled_at_ms"] == row["created_at_ms"] == due
                        assert photo_bytes(alice, row) == part["body"]
                        rejection(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                            {"attachment_id": row["attachment_id"]}), ErrorCode.ATTACHMENT_ACCESS_DENIED)
                        originals[row["message_id"]] = part["body"]
                    replay = send(alice, key, members, **options)
                    assert replay["replayed"] and replay["message_ids"] == ids
                    assert replay["messages"] == result["messages"]
                    assert {row["message_id"] for row in history(bob)} == before and not queue(bob)
                    groups.append((key, members, options, result))
                    records.append({"backend": backend, "case": "private-canonical-original-replay",
                                    "shape": shape, "count": count, "passed": True})
                assert {row["message_id"] for row in queue(alice)} == set(originals)
                unchanged = deepcopy(app.state._runtime_payload())
                for index, value in enumerate((True, 1.5, -1, 253402300800000,
                                               int(time.time() * 1000) - 1)):
                    rejection(alice.request(INIT, payload(f"scheduled.media.invalid.{index}",
                        parts("mixed", 2), scheduled_at_ms=value)))
                    assert app.state._runtime_payload() == unchanged
                rejection(alice.request(INIT, payload("scheduled.media.repeat", parts("mixed", 2),
                    scheduled_at_ms=due, schedule_repeat_period=86400)))
                assert app.state._runtime_payload() == unchanged
                key, members, options, original = groups[0]
                conflict = complete(alice, prepare(alice, key, members,
                    **{**options, "scheduled_at_ms": due + 1}), key)
                rejection(conflict, ErrorCode.INVALID_INPUT_PAYLOAD)
                first, released = original["message_ids"]
                expect(alice, MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST,
                       {"conversation_id": TARGET, "message_id": first,
                        "scheduled_at_ms": due + 60000}, "message_deliver")
                expect(alice, MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
                       {"conversation_id": TARGET, "message_id": released}, "message_deliver")
                replay = send(alice, key, members, **options)
                assert replay["message_ids"] == original["message_ids"] and replay["replayed"]
                assert replay["messages"][0]["scheduled_at_ms"] == due + 60000
                assert not replay["messages"][1]["scheduled"]
                key, members, options, original = groups[1]
                for identifier in original["message_ids"]:
                    expect(alice, MessageType.MESSAGE_DELETE,
                           {"conversation_id": TARGET, "message_id": identifier}, "message_deleted")
                    deleted.add(identifier)
                    replay = send(alice, key, members, **options)
                    assert replay["replayed"] and replay["message_ids"] == original["message_ids"]
                    assert [row["message_id"] for row in replay["messages"]] == [
                        item for item in original["message_ids"] if item not in deleted]
                assert app.drafts_service.get("u_alice", TARGET) == draft
                records.append({"backend": backend, "case": "typed-times-current-actions-and-deleted-replay",
                                "passed": True})
            restored = clocked_app(storage, offset)
            assert restored.state.message_send_receipts == app.state.message_send_receipts
            with local_server(restored) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                assert {row["message_id"] for row in queue(alice)} == set(originals) - deleted - {released}
                offset[0] = 240
                restored.maintain()
                assert not queue(alice)
                delivered = history(bob)
                assert {row["message_id"] for row in delivered} == before | (set(originals) - deleted)
                assert len(delivered) == len({row["message_id"] for row in delivered})
                for row in delivered:
                    if row["message_id"] in originals:
                        assert not row["scheduled"] and not row["scheduled_at_ms"]
                        assert photo_bytes(bob, row) == originals[row["message_id"]]
                for key, members, options, original in groups:
                    replay = send(alice, key, members, **options)
                    assert replay["replayed"] and replay["message_ids"] == original["message_ids"]
                    assert [row["message_id"] for row in replay["messages"]] == [
                        item for item in original["message_ids"] if item not in deleted]
                    assert all(not row["scheduled"] for row in replay["messages"])
                assert restored.drafts_service.get("u_alice", TARGET) == draft
                records.append({"backend": backend, "case": "durable-reconstruction-due-original-bytes",
                                "members": len(originals) - len(deleted), "passed": True})
            print("[ok] scheduled media canonical/private/current/durable/due", backend, flush=True)

    app = ServerApplication()
    members = parts("mixed", 2)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        before = {row["message_id"] for row in history(bob)}
        result = send(alice, "scheduled.media.wallclock", members,
            scheduled_at_ms=int(time.time() * 1000) + 1500)
        assert all(row["scheduled"] for row in result["messages"])
        assert {row["message_id"] for row in history(bob)} == before
        deadline = time.monotonic() + 5
        while queue(alice) and time.monotonic() < deadline:
            time.sleep(0.05)
        assert not queue(alice)
        delivered = [row for row in history(bob) if row["message_id"] not in before]
        assert [row["message_id"] for row in delivered] == result["message_ids"]
        assert all(photo_bytes(bob, row) == part["body"] for row, part in zip(delivered, members))
        records.append({"case": "real-wall-clock-media-release", "no_clock_override": True, "passed": True})


def prepare_target(peer: Peer, target: str, key: str, members: list[dict], options: dict) -> str:
    request = payload(key, members, **options)
    request["conversation_id"] = target
    initialized = expect(peer, INIT, request, "attachment_upload_init_response")
    identifier = initialized["upload_id"]
    send_upload_chunks(peer, identifier, key, b"".join(item["body"] for item in members), 65536)
    return identifier


def set_permissions(app: ServerApplication, target: str, allowed: int) -> None:
    current = app.chat_service.group_policy(target, "u_bob", None, None, None)[0]
    app.chat_service.group_policy(target, "u_bob", allowed, 0, current.revision)


def authority_checks(records: list[dict]) -> None:
    for backend in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="owned-scheduled-media-authority-") as temporary:
            storage = storage_options(Path(temporary), backend)
            offset = [0.0]
            app = clocked_app(storage, offset)
            with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                members = parts("mixed", 2)
                due = int(time.time() * 1000) + 120000
                options = {"scheduled_at_ms": due}
                before = deepcopy(app.state._runtime_payload())
                upload = prepare(alice, "scheduled.media.save", members, **options)
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned media schedule save fault")):
                    rejection(complete(alice, upload, "scheduled.media.save"), ErrorCode.UNKNOWN)
                assert app.state._runtime_payload() == before and not queue(alice)
                assert not list(Path(storage["attachment_dir"]).glob("*.bin"))
                original_put = app.chat_service._attachment_store.put
                calls = []

                def fail_second(identifier: str, content: bytes) -> str:
                    calls.append(identifier)
                    if len(calls) == 2:
                        raise OSError("Owned media schedule second blob fault")
                    return original_put(identifier, content)

                upload = prepare(alice, "scheduled.media.blob", members, **options)
                with patch.object(app.chat_service._attachment_store, "put", side_effect=fail_second):
                    rejection(complete(alice, upload, "scheduled.media.blob"), ErrorCode.UNKNOWN)
                assert len(calls) == 2 and app.state._runtime_payload() == before
                assert not list(Path(storage["attachment_dir"]).glob("*.bin"))
                assert not ServerApplication(**storage).state.message_send_receipts

                def concurrent(_: int) -> dict:
                    with Peer(address) as other:
                        other.credential, other.actor = alice.credential, alice.actor
                        return send(other, "scheduled.media.race", members, **options)

                with ThreadPoolExecutor(max_workers=4) as executor:
                    results = list(executor.map(concurrent, range(4)))
                ids = results[0]["message_ids"]
                assert all(row["message_ids"] == ids for row in results)
                assert sum(not row["replayed"] for row in results) == 1
                upload = prepare(alice, "scheduled.media.binding", members, **options)
                unchanged = deepcopy(app.state._runtime_payload())
                rejection(complete(bob, upload, "scheduled.media.binding"), ErrorCode.UNKNOWN_UPLOAD)
                rejection(complete(alice, upload, "scheduled.media.wrong"), ErrorCode.UNKNOWN_UPLOAD)
                rejection(alice.request(MessageType.PHOTO_ALBUM_UPLOAD_COMPLETE_REQUEST,
                    {"upload_id": upload, "request_id": "scheduled.media.binding"}), ErrorCode.UNKNOWN_UPLOAD)
                assert app.state._runtime_payload() == unchanged
                bound = complete(alice, upload, "scheduled.media.binding")
                assert bound["type"] == "media_album_send_response"
                target_ids = set(ids) | set(bound["payload"]["message_ids"])
                groups = {}
                for permission, shape in ((GroupPermission.PHOTO, "mixed"), (GroupPermission.VIDEO, "videos")):
                    target = "scheduled-media-" + permission.name.lower()
                    app.state.conversations[target] = ConversationRecord(target, ["u_alice", "u_bob"],
                        roles={"u_bob": "owner"}, peer_kind="group")
                    policy = app.chat_service.group_policy(target, "u_bob", None, None, None)[0]
                    key = "scheduled.media.revoke." + permission.name.lower()
                    upload = prepare_target(alice, target, key, parts(shape, 2), options)
                    set_permissions(app, target, policy.allowed & ~int(permission))
                    unchanged = deepcopy(app.state._runtime_payload())
                    files = {path.name for path in Path(storage["attachment_dir"]).glob("*.bin")}
                    rejection(complete(alice, upload, key), ErrorCode.GROUP_SEND_FORBIDDEN)
                    assert app.state._runtime_payload() == unchanged
                    assert {path.name for path in Path(storage["attachment_dir"]).glob("*.bin")} == files
                    set_permissions(app, target, policy.allowed)
                    groups[permission] = (target, policy.allowed)
                target, allowed = groups[GroupPermission.VIDEO]
                upload = prepare_target(alice, target, "scheduled.media.due.video", members, options)
                queued = complete(alice, upload, "scheduled.media.due.video")
                assert queued["type"] == "media_album_send_response"
                group_rows = queued["payload"]["messages"]
                set_permissions(app, target, allowed & ~int(GroupPermission.VIDEO))
                late = prepare(alice, "scheduled.media.late.block", members, **options)
                app.block_mute_service.block("u_bob", "u_alice")
                rejection(complete(alice, late, "scheduled.media.late.block"), ErrorCode.BLOCKED_BY_RECIPIENT)
                offset[0] = 240
                app.maintain()
                assert {row["message_id"] for row in queue(alice)} == target_ids
                assert not any(row["message_id"] in target_ids for row in history(bob))
                # Restore conversation delivery while retaining the independent video denial.
                app.block_mute_service.unblock("u_bob", "u_alice")
                app.maintain()
                assert not queue(alice)
                assert {row["message_id"] for row in queue(alice, target)} == {group_rows[1]["message_id"]}
                assert not queue(bob, target)
                visible = history(bob, target)
                assert {row["message_id"] for row in visible} == {group_rows[0]["message_id"]}
                assert photo_bytes(bob, visible[0]) == members[0]["body"]
                rejection(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                    {"attachment_id": group_rows[1]["attachment_id"]}), ErrorCode.ATTACHMENT_ACCESS_DENIED)
                set_permissions(app, target, allowed)
                app.maintain()
                assert not queue(alice, target)
                visible = history(bob, target)
                assert [row["message_id"] for row in visible] == [row["message_id"] for row in group_rows]
                assert all(photo_bytes(bob, row) == part["body"] for row, part in zip(visible, members))
                assert len([row for row in history(bob) if row["message_id"] in target_ids]) == len(target_ids)
                records.append({"backend": backend, "case": "atomic-binding-current-admission-and-due-authority",
                    "save_and_second_blob_rollback": True, "one_racing_commit": True,
                    "private_denied_video_held_while_allowed_photo_released": True,
                    "per_message_due_semantics": True, "passed": True})
            print("[ok] scheduled media rollback/binding/concurrency/current rights", backend, flush=True)


def sdk_checks(binary: Path, records: list[dict], evidence: Path) -> None:
    binary = binary.resolve()
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    paths = [evidence / "sdk-first.png", evidence / "sdk-second.mp4"]
    paths[0].write_bytes(PHOTOS[0][1])
    paths[1].write_bytes(video_fixture()[0])
    modes = ("normal", "videos", "ten", "current", "elapsed", "drop", "drop-due",
             "cap-missing", "cap-false", "cap-type", "independent-photo-cap",
             "bad-bool", "bad-date", "bad-premature", "bad-mixed", "bad-repeat",
             "bad-created", "bad-document", "bad-actor", "bad-order")
    for backend in ("json", "sqlite"):
        for variant in (*modes, "drop-due-after-disconnect"):
            mode = "drop-due" if variant == "drop-due-after-disconnect" else variant
            with tempfile.TemporaryDirectory(prefix="owned-scheduled-media-sdk-") as temporary:
                storage = storage_options(Path(temporary), backend)
                offset = [0.0]
                app = clocked_app(storage, offset)
                original = app.dispatch
                requests, responses, witnessed = [], [], []
                first_completion, reply_writes = [], []

                def dispatch(message: dict, *, _first_completion=first_completion, **options) -> dict:
                    if message.get("type") == COMPLETE.value and not _first_completion:
                        _first_completion.append((message["session_id"], message["correlation_id"]))
                    if message.get("type") == INIT.value:
                        requests.append(deepcopy(message["payload"]))
                    response = original(message, **options)
                    kind = response.get("type")
                    if kind == "account_features_response":
                        response = deepcopy(response)
                        if mode == "cap-missing":
                            response["payload"].pop(CAPABILITY, None)
                        elif mode == "cap-false":
                            response["payload"][CAPABILITY] = False
                        elif mode == "cap-type":
                            response["payload"][CAPABILITY] = "true"
                        elif mode == "independent-photo-cap":
                            response["payload"]["photo_album_send_schedule_supported"] = False
                    elif kind == "attachment_upload_init_response" and mode == "elapsed":
                        offset[0] = 240
                    elif kind == "media_album_send_response":
                        responses.append(deepcopy(response["payload"]))
                        if mode == "drop-due":
                            offset[0] = 240
                            app.maintain()
                        if mode.startswith("bad-"):
                            response = deepcopy(response)
                            witnessed.append(mode)
                            row = response["payload"]["messages"][0]
                            if mode == "bad-bool":
                                row["scheduled"] = 1
                            elif mode == "bad-date":
                                row["scheduled_at_ms"] = True
                            elif mode == "bad-premature":
                                for member in response["payload"]["messages"]:
                                    member.update(scheduled=False, scheduled_at_ms=0,
                                        created_at_ms=int(time.time() * 1000))
                            elif mode == "bad-mixed":
                                row.update(scheduled=False, scheduled_at_ms=0)
                            elif mode == "bad-repeat":
                                row["schedule_repeat_period"] = 86400
                            elif mode == "bad-created":
                                row["created_at_ms"] -= 1
                            elif mode == "bad-document":
                                response["payload"]["messages"][1]["document_media"]["duration_ms"] += 1
                            elif mode == "bad-actor":
                                response["actor_user_id"] = "u_bob"
                            elif mode == "bad-order":
                                response["payload"]["messages"].reverse()
                    return response

                if variant != mode:
                    release = app.chat_service.release_due_scheduled
                    delayed = []

                    def delayed_release(*args, _release=release, _offset=offset, _delayed=delayed, **kwargs):
                        if _offset[0] and not _delayed:
                            _delayed.append(True)
                            time.sleep(0.65)  # Owned due-release control; client limits stay unchanged.
                        return _release(*args, **kwargs)

                    app.chat_service.release_due_scheduled = delayed_release
                app.dispatch = dispatch
                dropped = []

                def configure(server, _first_completion=first_completion, _reply_writes=reply_writes) -> None:
                    nonlocal dropped

                    def first_reply(frame: dict) -> bool:
                        if (frame.get("type") != "media_album_send_response"
                                or frame.get("correlation_id", "").startswith("push_")):
                            return False
                        identity = (frame.get("session_id"), frame.get("correlation_id"))
                        targeted = bool(_first_completion) and identity == _first_completion[0]
                        _reply_writes.append({"correlation": frame.get("correlation_id"),
                            "replayed": frame["payload"]["replayed"], "targeted": targeted})
                        return targeted

                    if mode in ("drop", "drop-due"):
                        dropped = drop_first_reply(server, first_reply, "request_id")

                sdk_mode = "old-capability" if mode.startswith("cap-") else (
                    "normal" if mode == "independent-photo-cap" else mode)
                log_path = evidence / f"sdk-{backend}-{variant}.log"
                with local_server(app, configure) as address:
                    with log_path.open("w", encoding="utf-8") as log:
                        result = subprocess.run([str(binary), str(address[1]),
                            "media-scheduled-" + sdk_mode, *map(str, paths)],
                            stdout=log, stderr=subprocess.STDOUT, timeout=45)
                fixture = {"backend": backend, "mode": variant, "sdk_mode": mode,
                    "process_exit": result.returncode, "request_payloads": requests,
                    "response_payloads": responses, "wire_replies": reply_writes, "dropped": dropped,
                    "first_complete_correlation": first_completion[0][1] if first_completion else None,
                    "owned_due_release_delay_ms": 650 if variant != mode else 0,
                    "client_first_timeout_ms": 300 if mode in ("drop", "drop-due") else 3000,
                    "client_retry_timeout_ms": 3000, "process_timeout_seconds": 45}
                (evidence / f"sdk-{backend}-{variant}-fixture.json").write_bytes(
                    json.dumps(fixture, indent=2).encode())
                assert result.returncode == 0, (backend, variant, result.returncode, str(log_path))
                if mode.startswith("cap-"):
                    assert not requests and not app.state.message_send_receipts
                else:
                    assert requests and responses and len(app.state.message_send_receipts) == 1
                    assert len({row["options"]["scheduled_at_ms"] for row in requests}) == 1
                    assert all(row == requests[0] for row in requests)
                if mode.startswith("bad-"):
                    assert witnessed == [mode]
                if mode in ("drop", "drop-due"):
                    # The first bounded attempt must fail in the unchanged compiled SDK.
                    # A disconnected original outbox may never reach wfile; never consume
                    # the owned fault on the successful canonical replay instead.
                    assert first_completion and len(responses) == 2
                    assert not responses[0]["replayed"] and responses[-1]["replayed"]
                    assert dropped in ([], ["sdk.ordinary.album"])
                    targets = [row for row in reply_writes if row["targeted"]]
                    assert all(not row["replayed"] for row in targets)
                    assert bool(targets) == bool(dropped)
                assert hashlib.sha256(binary.read_bytes()).hexdigest() == digest
                records.append({"backend": backend, "case": "scheduled-media-sdk", "mode": variant,
                    "init_count": len(requests), "request_payloads": requests,
                    "response_payloads": responses, "binary_sha256": digest, "passed": True,
                    "fixture": fixture, "first_reply_loss": ("wire-drop" if dropped
                        else "closed-before-write") if mode in ("drop", "drop-due") else None})
                print("[ok] scheduled media SDK", backend, variant, flush=True)


def native_checks(args, records: list[dict], evidence: Path) -> None:
    binary = args.native_binary.resolve()
    qt_bin = args.qt_bin.resolve()
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    environment = os.environ.copy()
    environment.update(QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    fixture = evidence / "native-video.mp4"
    fixture.write_bytes(video_fixture()[0])
    cases = (("ordinary", 2, False, False), ("ordinary", 2, True, False),
             ("ordinary", 2, True, True), ("ordinary", 10, True, False),
             ("stash", 2, True, False), ("retry", 2, True, False),
             ("pending-restart", 2, True, False), ("cancel", 2, False, False),
             ("schedule-refusal", 2, False, False))
    for case, count, silent, videos_only in cases:
        label = f"{case}-{count}-" + ("videos" if videos_only else "mixed") + ("-quiet" if silent else "-normal")
        if args.native_case and label not in args.native_case:
            continue
        destination = evidence / label
        destination.mkdir()
        with tempfile.TemporaryDirectory(prefix="owned-native-scheduled-media-") as temporary:
            directory = Path(temporary).resolve()
            assert directory.parent == Path(tempfile.gettempdir()).resolve()
            ui = directory / "ui"
            preferences = ui / "Telegram-like"
            preferences.mkdir(parents=True)
            (preferences / "app_desktop_workflow_test.ini").write_bytes((
                "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n"
            ).encode())
            database = directory / "service.sqlite"
            # Ample future minute for PID recovery; due uses an explicit owned clock, not longer waits.
            due = ((int(time.time() * 1000) + 659999) // 60000) * 60000
            pending_restart = case == "pending-restart"

            def launch(phase: str, port: int) -> dict:
                config = {"phase": phase, "case": case, "count": count, "media_album": True,
                    "videos_only": videos_only, "video_fixture": str(fixture.resolve()),
                    "scheduled_at_ms": due, "silent": silent,
                    "schedule_control": "cancel" if case == "cancel" else "",
                    "lost_reply": case in ("retry", "pending-restart"), "pending_restart": pending_restart}
                (ui / "photo-album-input.json").write_bytes(json.dumps(config).encode())
                phase_folder = destination / phase
                phase_folder.mkdir()
                # Earlier phase originals are already copied; require fresh viewer evidence now.
                for path in ui.glob("media-album-video-*"):
                    assert path.resolve().parent == ui.resolve()
                    if path.is_file():
                        path.unlink()
                command = [str(binary), "--ui-photo-album-outbox-smoke", "--host", "127.0.0.1",
                    "--port", str(port), "--user", "alice", "--password", "alice_pw",
                    "--device", "owned-native-scheduled-media", "--cache-file", str(ui / "owned-cache"),
                    "--smoke-save-dir", str(ui)]
                log_path = phase_folder / "runner.log"
                with log_path.open("w", encoding="utf-8") as log:
                    result = subprocess.run(command, cwd=ROOT, env=environment,
                        stdout=log, stderr=subprocess.STDOUT, timeout=90)
                for pattern in ("photo-album-*", "media-album-video-*"):
                    for path in ui.glob(pattern):
                        if path.is_file():
                            shutil.copy2(path, phase_folder / path.name)
                assert result.returncode == 0, (label, phase, result.returncode, str(log_path))
                assert "[qt-version] compile=6.11.3 runtime=6.11.3" in log_path.read_text(encoding="utf-8")
                report = json.loads((ui / f"photo-album-{phase}.json").read_text(encoding="utf-8"))
                traces = list(phase_folder.glob("media-album-video-*-playback.json"))
                assert len(traces) == report.get("video_exercises", 0)
                expected_phases = ["ready", "cold-initial-pause-seek", "cold-gated-pause-seek",
                    "playing", "paused", "fullscreen", "seek-requested", "seek-settled"]
                for trace in traces:
                    states = json.loads(trace.read_text(encoding="utf-8"))
                    assert [item["phase"] for item in states] == expected_phases
                    for cold in states[1:3]:
                        assert cold["decoded"] and not cold["played"] and not cold["error"]
                        assert abs(cold["position_ms"] - cold["target_ms"]) <= 150
                        assert abs(cold["decoded_frame_ms"] - cold["target_ms"]) <= 250
                    assert states[3]["running"] and states[3]["position_ms"] > 0
                    assert states[3]["decoded_frame_ms"] > 0 and not states[7]["running"]
                    assert states[7]["decoded_image_key"] != states[6]["decoded_image_key"]
                    assert abs(states[7]["position_ms"] - states[7]["duration_ms"] // 2) <= 150
                    assert abs(states[7]["decoded_frame_ms"] - states[7]["duration_ms"] // 2) <= 250
                return report

            gallery_seed = None
            with native_service(database, drop=case in ("retry", "pending-restart"),
                    old_schedule_capability=case == "schedule-refusal",
                    drop_excluded_request_id=GALLERY_SEED_KEY) as first:
                if case not in ("cancel", "schedule-refusal"):
                    ordinary = parts("mixed", 2)
                    for index, member in enumerate(ordinary):
                        member["filename"] = "gallery-ordinary-" + str(index) + Path(member["filename"]).suffix
                    with Peer(("127.0.0.1", first["port"])) as alice, Peer(("127.0.0.1", first["port"])) as bob:
                        alice.login("alice")
                        bob.login("bob")
                        gallery_seed = send(alice, GALLERY_SEED_KEY, ordinary)
                        assert not gallery_seed["replayed"]
                        assert all(not row["scheduled"] for row in gallery_seed["messages"])
                        received = {row["message_id"]: row for row in history(bob)}
                        for row, member in zip(gallery_seed["messages"], ordinary):
                            assert photo_bytes(bob, received[row["message_id"]]) == member["body"]
                sent = launch("first", first["port"])
                with Peer(("127.0.0.1", first["port"])) as alice, Peer(("127.0.0.1", first["port"])) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    assert not any(row.get("filename", "").startswith("album-source-") for row in history(bob))
                    owned = queue(alice)
                    if case in ("cancel", "schedule-refusal"):
                        assert not owned
                    else:
                        assert len(owned) == count and not queue(bob)
                        hashes = json.loads((ui / "photo-album-original.json").read_text())["body_sha256"]
                        for row in owned:
                            index = int(Path(row["filename"]).stem.rsplit("-", 1)[1])
                            assert hashlib.sha256(photo_bytes(alice, row)).hexdigest() == hashes[index]
                            rejection(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                {"attachment_id": row["attachment_id"]}), ErrorCode.ATTACHMENT_ACCESS_DENIED)
            assert not first["observed"]["scalar_init"]
            if case in ("cancel", "schedule-refusal"):
                assert sent["refused"] and not first["observed"]["init_keys"]
                assert not ServerApplication(db_file=str(database)).state.message_send_receipts
                records.append({"case": label, "passed": True, "no_send_rpc": True, "input_kept": True})
                continue
            original = json.loads((ui / "photo-album-original.json").read_text(encoding="utf-8"))
            key = original["request_id"]
            assert original["scheduled_at_ms"] == due and original["newer_composer_kept"]
            assert not list(ui.glob("album-source-*"))
            state = ServerApplication(db_file=str(database)).state
            receipt = state.message_send_receipts[("u_alice", key)]
            identifiers = list(receipt.message_ids)
            by_id = {row["message_id"]: row for row in state.conversations[TARGET].messages}
            members = [by_id[identifier] for identifier in identifiers]
            assert len(identifiers) == len(set(identifiers)) == count
            assert len({row["grouped_id"] for row in members}) == 1
            for index, row in enumerate(members):
                video = videos_only or index % 2 == 1
                assert row["scheduled"] and row["scheduled_at_ms"] == row["created_at_ms"] == due
                assert row.get("silent", False) is silent and row["reply_to_message_id"] == "msg_1"
                attachment = state.attachments[row["attachment_id"]]
                assert attachment.mime_type == ("video/mp4" if video else "image/png")
                assert row.get("document_media") == (DOCUMENT if video else None)
                expected_text = "Album caption retained" if index + 1 == count else (
                    "First album caption" if index == 0 else "Photo " + str(index))
                assert row["text"] == expected_text
                if index == 0 or index + 1 == count:
                    assert row["formatting"]["spans"] == [{"offset": 0, "length": 5, "tags": "**"}]
            expected_init = 2 if case == "retry" else 1
            assert gallery_seed is not None
            assert first["observed"]["init_keys"] == [GALLERY_SEED_KEY] + [key] * expected_init
            assert first["observed"]["replays"] == [False] + ([False, True] if case == "retry" else [False])
            if case in ("retry", "pending-restart"):
                assert first["observed"]["dropped"] == [key]
            else:
                assert not first["observed"]["dropped"]
            clients = [sent["client_pid"]]
            services = [first["pid"]]
            owner_phase = sent
            if pending_restart:
                assert sent["pending_restart"] and sent["protected_cache_verified"] and sent["original_sources_removed"]
                with native_service(database, port=first["port"]) as recovered:
                    owner_phase = launch("recover", recovered["port"])
                assert recovered["observed"]["init_keys"] == [key]
                assert recovered["observed"]["replays"] == [True] and not recovered["observed"]["scalar_init"]
                assert owner_phase["pending_process_recovered"]
                clients.append(owner_phase["client_pid"])
                services.append(recovered["pid"])
            assert owner_phase["message_ids"] == identifiers and owner_phase["request_id"] == key
            video_count = count if videos_only else count // 2
            assert owner_phase["video_exercises"] == video_count
            with native_service(database, port=first["port"], clock_offset=900) as delivered:
                due_phase = launch("due", delivered["port"])
                assert due_phase["message_ids"] == identifiers and due_phase["request_id"] == key
                assert due_phase["video_exercises"] == video_count
                with Peer(("127.0.0.1", delivered["port"])) as bob:
                    bob.login("bob")
                    messages = {row["message_id"]: row for row in history(bob)}
                    for index, identifier in enumerate(identifiers):
                        row = messages[identifier]
                        assert not row["scheduled"] and not row["scheduled_at_ms"]
                        body = photo_bytes(bob, row)
                        assert hashlib.sha256(body).hexdigest() == original["body_sha256"][index]
                        if videos_only or index % 2 == 1:
                            assert body == video_fixture()[0]
            assert not delivered["observed"]["init_keys"] and not delivered["observed"]["scalar_init"]
            clients.append(due_phase["client_pid"])
            services.append(delivered["pid"])
            assert len(set(clients)) == len(clients) and len(set(services)) == len(services)
            assert hashlib.sha256(binary.read_bytes()).hexdigest() == digest
            records.append({"case": label, "passed": True, "count": count, "scheduled_at_ms": due,
                "request_id": key, "message_ids": identifiers, "client_pids": clients, "service_pids": services,
                "private_before_due": True, "original_sources_removed": True,
                "pending_process_recovered": pending_restart, "video_exercises_per_owner_due": video_count,
                "receiver_original_sha256": original["body_sha256"], "binary_sha256": digest,
                "ordinary_gallery_seed": gallery_seed, "initial_observations": first["observed"],
                "queue_gallery_and_forward_context_verified": True})
            (evidence / "completed.json").write_bytes(json.dumps(records, indent=2).encode())
            print("[ok] scheduled native media", label, flush=True)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--sdk-only", action="store_true")
    parser.add_argument("--native-binary", type=Path)
    parser.add_argument("--native-only", action="store_true")
    parser.add_argument("--native-case", action="append")
    parser.add_argument("--qt-bin", type=Path, default=Path("C:/Qt/6.11.3/msvc2022_64/bin"))
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--platform", choices=("offscreen", "windows"), default="windows")
    parser.add_argument("--source-manifest", type=Path)
    args = parser.parse_args()
    assert not (args.sdk_only and args.native_only)
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    if args.source_manifest:
        expected = json.loads(args.source_manifest.read_text(encoding="utf-8"))["frozen_inputs"]
        names = list(expected)
    else:
        repository = subprocess.check_output(["git", "rev-parse", "--show-toplevel"], cwd=ROOT, text=True).strip()
        assert Path(repository).resolve() == ROOT, "Isolated candidate requires its explicit full source manifest"
        names = subprocess.check_output(["git", "ls-files"], cwd=ROOT, text=True).splitlines()
        names.append(Path(__file__).resolve().relative_to(ROOT).as_posix())
        expected = None
    frozen = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in names}
    assert expected is None or frozen == expected
    records = []
    proof = {"passed": False, "cases": records, "whole_stages_accepted": False,
        "validation_type": "real-product-path owned API/SDK/native with named fixtures",
        "fixtures": "Synthetic PNG/hash-bound H264-AAC,captured Stash,instance clock,owned drop/save/blob/raw type/capability faults",
        "boundary": "Atomic admission,existing per-member due;no server video-byte metadata decode,wholepage/platform/stage or old timing-root acceptance."}
    try:
        if not args.sdk_only and not args.native_only:
            api_checks(records)
            authority_checks(records)
        if args.sdk_binary:
            sdk_checks(args.sdk_binary, records, args.evidence_dir)
        else:
            assert not args.sdk_only, "SDK-only requires a binary"
        if args.native_binary:
            native_checks(args, records, args.evidence_dir)
        else:
            assert not args.native_only, "Native-only requires a binary"
        assert all(hashlib.sha256((ROOT / name).read_bytes()).hexdigest() == value
                   for name, value in frozen.items()), "Source changed during scheduled media validation"
        proof["passed"] = True
    except BaseException as error:
        proof["error"] = {"type": type(error).__name__, "message": str(error)}
        raise
    finally:
        proof["source_sha256"] = frozen
        proof["source_unchanged"] = all(hashlib.sha256((ROOT / name).read_bytes()).hexdigest() == value
                                        for name, value in frozen.items())
        (args.evidence_dir / "proof.json").write_bytes(json.dumps(proof, indent=2).encode())
    print("[ok] scheduled media validation", len(records), flush=True)


if __name__ == "__main__":
    main()
