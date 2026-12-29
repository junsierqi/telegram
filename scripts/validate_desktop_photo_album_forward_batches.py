"""Verify native original scalar/group references against owned durable services.

Source PNG/text fixtures, exact indexed committed reply loss, held original
comment and cache failure are explicit. Actual controls, protected Core state,
SDK, Python authorization and independent recipient bytes produce outcomes.
"""
from __future__ import annotations

import argparse
import base64
from contextlib import contextmanager
from copy import deepcopy
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_desktop_photo_album_forward import PHOTOS, Peer, open_chat, send_album
from scripts.validate_connection_resume import drop_first_reply
from scripts.validation_media import upload_document
from scripts.validate_business_bot_animation import animation_fixture
from scripts.validate_template_voice import voice_bytes
from scripts.validate_business_bot_video_note import video_note_fixture
from scripts.validate_business_bot_sticker import sticker_fixture
from scripts.validate_contact_vcard import VCARD
from scripts.validate_message_forward_once import (
    LEGACY_CONTACT_USER_ID, POLL_CONFIGURATIONS, expect, owned_clock,
    poll_configuration, seed_redacted_contact,
)
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType

PEER = "conv_alice_bob"
CASES = {
    "normal": ([2, 2], 0), "large": ([10, 10], 2), "three": ([2, 2, 2], 1),
    "max-selection": ([10] * 10, 0), "stash": ([2, 2], 1), "first-loss": ([2, 2], 0),
    "text-loss": ([2, 2], 0), "source-gone": ([2, 2], 0), "cancel-first": ([2, 2], 0),
    "scalar-direct-photo": ([2, 2], 0), "scalar-direct-photo-loss": ([2, 2], 0),
    "cancel-last": ([2, 2], 0), "closed": ([2, 2], 0), "modal-retry": ([2, 2], 2),
    "cache": ([2, 2], 0), "mixed": ([2, 2], 0), "singleton": ([2, 2], 0),
    "over-limit": ([10] * 10 + [2], 0), "unsupported": ([2, 2], 0),
    "mixed-first-loss": ([2, 2], 0), "mixed-last-loss": ([2, 2], 2),
    "mixed-group-loss": ([2, 2], 1), "mixed-text-loss": ([2, 2], 0),
    "mixed-stash": ([2, 2], 2), "mixed-closed": ([2, 2], 0),
    "mixed-cancel-first": ([2, 2], 0), "mixed-cancel-last": ([2, 2], 1),
    "mixed-modal-retry": ([2, 2], 2), "mixed-cache": ([2, 2], 0),
    "fragment-loss": ([2, 2], 1), "scalar-text": ([2, 2], 0),
    "scalar-photo": ([2, 2], 2), "scalar-photo-loss": ([2, 2], 0),
    "max-mixed": ([10] * 9 + [8], 0),
}


NO_COMMENT_CASES = frozenset({
    "normal", "large", "three", "first-loss", "source-gone", "cache", "closed",
    "mixed", "singleton", "mixed-group-loss", "fragment-loss", "scalar-text",
    "scalar-photo", "scalar-photo-loss", "scalar-direct-photo", "scalar-direct-photo-loss",
    "over-limit", "unsupported",
    "stash", "mixed-stash",
})
STASH_CASES = NO_COMMENT_CASES
RECIPIENT_BATCH_CASES = frozenset({"normal", "large", "mixed", "scalar-text", "scalar-direct-photo", "cache"})
TARGET_BASELINE_FIELDS = (
    "sender_user_id", "text", "created_at_ms", "attachment_id", "filename",
    "mime_type", "size_bytes", "grouped_id", "silent", "formatting",
)


def target_snapshot(messages: list[dict]) -> dict[str, dict]:
    result = {message["message_id"]: {field: message.get(field) for field in TARGET_BASELINE_FIELDS}
              for message in messages}
    assert len(result) == len(messages), "Initial target message IDs were not unique"
    return result


def no_comment_copies(messages: list[dict], baseline: dict[str, dict],
                      canonical: list[str]) -> list[dict]:
    current = target_snapshot(messages)
    assert all(identifier in current and current[identifier] == row
               for identifier, row in baseline.items()), "Forwarding changed initial target history"
    copies = [message for message in messages if message["message_id"] not in baseline]
    assert [message["message_id"] for message in copies] == canonical
    assert all(message["sender_user_id"] == "u_alice" for message in copies)
    return copies


def audit_batch_target(peer: Peer, target: str, baseline: dict[str, dict], expected: list[dict],
                       source_rows: list[dict], observed: dict, options: int, silent: bool,
                       without_comment: bool, *, completed_once: bool) -> dict:
    comments = [row for row in observed["text"] if row["request"].get("conversation_id") == target]
    assert len(comments) == (0 if without_comment else 1), "Batch duplicated its recipient comment"
    comment_id = ""
    if comments:
        request, response = comments[0]["request"], comments[0]["response"]
        assert response["type"] == "message_deliver", response
        assert request["clear_draft"] is False and request.get("silent", False) is silent
        assert request["formatting"] == {"spans": [{"offset": 0, "length": 8, "tags": "**"}], "blocks": []}
        comment_id = response["payload"]["message_id"]
    forwards = [row for row in observed["groups"] + observed["scalars"]
                if row["request"].get("target_conversation_id") == target]
    canonical = []
    keys = []
    for operation in expected:
        attempts = [row for row in forwards if row["request"].get(
            "source_message_ids", [row["request"].get("source_message_id")]) == operation["ids"]]
        assert attempts and (not completed_once or len(attempts) == 1), "Completed recipient was retried"
        identities = {row["request"]["request_id"] for row in attempts}
        assert len(identities) == 1, "Recipient retry recreated original request identity"
        keys.append(next(iter(identities)))
        answers = []
        for row in attempts:
            request, response = row["request"], row["response"]
            assert request.get("silent", False) is silent
            assert request.get("drop_author", False) == (options > 0)
            assert request.get("drop_media_captions", False) == (options == 2)
            assert response["type"] == ("photo_album_forward_response"
                                        if operation["kind"] == "group" else "message_deliver"), response
            payload = response["payload"]
            answers.append(payload["message_ids"] if operation["kind"] == "group" else [payload["message_id"]])
        assert all(answer == answers[0] for answer in answers), "Original replay changed canonical recipient IDs"
        assert len(answers[0]) == len(operation["ids"])
        canonical.extend(answers[0])
    assert len(keys) == len(set(keys)) == len(expected)
    ordered_keys = list(dict.fromkeys(key for kind, key in observed["requests"]
                                    if key in set(keys)))
    assert ordered_keys == keys, "Per-recipient original dispatch order changed"
    response = peer.request(MessageType.CONVERSATION_SYNC, {"conversation_ids": [target]})
    assert response["type"] == "conversation_sync", response
    conversation = next(row for row in response["payload"]["conversations"] if row["conversation_id"] == target)
    rows = no_comment_copies(conversation["messages"], baseline, ([comment_id] if comment_id else []) + canonical)
    if comments:
        comment, rows = rows[0], rows[1:]
        assert comment["text"] == "Original forward comment" and comment["silent"] is silent
        assert comment["formatting"] == comments[0]["request"]["formatting"]
    expected_rows = [next(row for row in source_rows if row["id"] == identifier)
                     for operation in expected for identifier in operation["ids"]]
    assert len(rows) == len(expected_rows)
    offset = 0
    groups = set()
    for operation in expected:
        members = rows[offset:offset + len(operation["ids"])]
        identities = {row.get("grouped_id", "") for row in members}
        if operation["kind"] == "group":
            assert len(identities) == 1 and "" not in identities and not identities & groups
            groups.update(identities)
        else:
            assert identities == {""}
        offset += len(members)
    for message, source in zip(rows, expected_rows):
        assert message["silent"] is silent and message["sender_user_id"] == "u_alice"
        hidden_caption = options == 2 and (source["photo"] or source.get("file", False))
        assert message["text"] == ("" if hidden_caption else source["text"])
        formatting = source["formatting"]
        if formatting and not (formatting["spans"] or formatting["blocks"]):
            formatting = None
        assert message.get("formatting") == (None if hidden_caption else formatting)
        if options:
            assert not any(message.get(name) for name in ("forwarded_from_conversation_id",
                "forwarded_from_message_id", "forwarded_from_sender_user_id", "forwarded_from_name"))
        else:
            assert message["forwarded_from_message_id"] == source["id"]
        if source["photo"]:
            fetched = peer.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": message["attachment_id"]})
            assert fetched["type"] == "attachment_fetch_response", fetched
            assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == PHOTOS[source["photo_index"]][1]
    return {"target": target, "message_ids": canonical, "original_request_ids": keys,
            "comment_id": comment_id, "completed_once": completed_once, "independent_receiver_verified": True}


FILES = (("owned.txt", "text/plain", b"Original file reference\r\n\x00"),
         ("owned.bin", "application/octet-stream", b"\x00\xffOwned binary reference\x10"))
FILE_CASES = {
    "file": ([2, 2], 0), "files": ([], 0), "file-names": ([2, 2], 1),
    "file-caption": ([2, 2], 2), "file-loss": ([2, 2], 0),
    "file-comment-loss": ([2, 2], 2), "file-mixed": ([2, 2], 0),
    "file-first-loss": ([2, 2], 0), "file-last-loss": ([2, 2], 2),
    "file-modal-retry": ([2, 2], 2), "file-cache": ([2, 2], 0),
    "file-cancel-first": ([2, 2], 0), "file-cancel-last": ([2, 2], 1),
    "file-closed": ([2, 2], 0), "file-source-gone": ([2, 2], 0),
    "file-max": ([10] * 9 + [8], 0), "file-max-only": ([], 0),
}
CASES.update(FILE_CASES)
AS_FILE_CASES = {"as-" + name: value for name, value in FILE_CASES.items()}
CASES.update(AS_FILE_CASES)
VIDEO_CASES = {"video-" + name: value for name, value in FILE_CASES.items()}
CASES.update(VIDEO_CASES)
GIF_CASES = {"gif-" + name: value for name, value in FILE_CASES.items()}
GIFV_CASES = {"gifv-" + name: value for name, value in FILE_CASES.items()}
CASES.update(GIF_CASES)
CASES.update(GIFV_CASES)
VOICE_CASES = {"voice-" + name: value for name, value in FILE_CASES.items()}
CASES.update(VOICE_CASES)
MUSIC_CASES = {"music-" + name: value for name, value in FILE_CASES.items()}
REGULAR_AUDIO_CASES = {"regular-audio-" + name: value for name, value in FILE_CASES.items()}
CASES.update(MUSIC_CASES)
CASES.update(REGULAR_AUDIO_CASES)
VIDEO_NOTE_CASES = {"round-" + name: value for name, value in FILE_CASES.items()}
CASES.update(VIDEO_NOTE_CASES)
STICKER_CASES = {"sticker-" + format: {"sticker-" + format + "-" + name: value
    for name, value in FILE_CASES.items()} for format in ("webp", "tgs", "webm")}
for cases in STICKER_CASES.values():
    CASES.update(cases)
CONTACT_CASES = {kind: {kind + "-" + name: value for name, value in FILE_CASES.items()}
                 for kind in ("contact", "contact-vcard", "raw-vcard")}
for cases in CONTACT_CASES.values():
    CASES.update(cases)
CONTACT_CASES["redacted-contact"] = {"redacted-contact-" + name: FILE_CASES[name]
    for name in ("file", "file-loss", "file-mixed")}
CASES.update(CONTACT_CASES["redacted-contact"])
POLL_CASES = {kind: {kind + "-" + name: value for name, value in FILE_CASES.items()}
              for kind in ("poll-single", "poll-multiple", "quiz-single", "quiz-multiple")}
for kind in ("quiz-single", "quiz-multiple"):
    POLL_CASES[kind][kind + "-file-creator"] = FILE_CASES["file"]
for cases in POLL_CASES.values():
    CASES.update(cases)
STICKER_DOCUMENTS = {kind: sticker_fixture(kind.removeprefix("sticker-"))[1] for kind in STICKER_CASES}
STICKER_FILES = {kind: tuple((name + "-" + kind + "." + kind.removeprefix("sticker-"),
    sticker_fixture(kind.removeprefix("sticker-"))[2], sticker_fixture(kind.removeprefix("sticker-"))[0])
    for name in ("original", "second")) for kind in STICKER_CASES}
VIDEO_NOTE_FILE = ROOT / "scripts/fixtures/round-video.mp4"
VIDEO_NOTE_DOCUMENT = {"kind": "video_note", "width": 64, "height": 64, "duration_ms": 1000}
VIDEO_NOTE_FILES = tuple((name, "video/mp4", video_note_fixture()[0])
                        for name in ("original-round.mp4", "second-round.mp4"))
MUSIC_DOCUMENTS = {name: {"kind": "music" if name == "music" else "regular",
    "width": 0, "height": 0, "duration_ms": 3000} for name in ("music", "regular-audio")}
MUSIC_FILES = {kind: tuple((name + "-" + kind + ".wav", "audio/wav", voice_bytes(3000))
    for name in ("original", "second")) for kind in MUSIC_DOCUMENTS}
VOICE_DOCUMENT = {"kind": "voice", "width": 0, "height": 0, "duration_ms": 3000}
VOICE_FILES = tuple((name, "audio/wav", voice_bytes(3000))
                    for name in ("original-voice.wav", "second-voice.wav"))
ANIMATION_DOCUMENTS = {
    "gif": {"kind": "animation", "width": 16, "height": 8, "duration_ms": 0},
    "gifv": {"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000},
}
ANIMATION_FILES = {
    "gif": tuple((name, "image/gif", (ROOT / "scripts/fixtures/business-bot-animation.gif").read_bytes())
                 for name in ("original-animation.gif", "second-animation.gif")),
    "gifv": tuple((name, "video/mp4", animation_fixture()[0])
                  for name in ("original-animation.mp4", "second-animation.mp4")),
}
FILE_DOCUMENT = {"kind": "file", "width": 0, "height": 0, "duration_ms": 0}
AS_FILES = (("original-as-file.png", "image/png", PHOTOS[0][1]),
            ("original-as-file.mp4", "video/mp4", (ROOT / "scripts/fixtures/story-blue.mp4").read_bytes()))
VIDEO_DOCUMENT = {"kind": "regular", "width": 128, "height": 72, "duration_ms": 1000}
VIDEO_FILE = ROOT / "scripts/fixtures/business-bot-video.mp4"
VIDEO_FILES = (("original-video.mp4", "video/mp4", VIDEO_FILE.read_bytes()),
               ("second-video.mp4", "video/mp4", VIDEO_FILE.read_bytes()))


def serve(pipe, database: str, port: int, fault: str, source_keys: tuple[str, ...],
          drop_index: int, hold_comment_until: str, redacted_contact: bool = False,
          clock_file: str = "", checklist_fixture: bool = False,
          without_silent_album_capability: bool = False, gate_forward: bool = False,
          audit_stash_drafts: bool = False, without_schedule_capability: bool = False,
          scheduled_clock: bool = False) -> None:
    ready = False
    try:
        app = ServerApplication(db_file=database, clock=owned_clock(clock_file))
        if scheduled_clock:
            app.chat_service._now_ms = lambda: int(app.clock() * 1000)
        if checklist_fixture:
            app.state.account_features["u_alice"] = {"premium": True}
            app.state.save_runtime_state()
        if redacted_contact:
            seed_redacted_contact(app)
        original = app.dispatch
        observed = {"requests": [], "groups": [], "scalars": [], "text": [],
                    "text_options": [], "new_uploads": 0, "inline_file_fetches": [],
                    "all_text_requests": [], "preserved_stash_drafts": []}
        file_attachments = set()
        thumbnail_fetch_counts: dict[str, int] = {}
        thumbnail_fetch_responses: dict[str, int] = {}
        thumbnail_fetch_lock = threading.Lock()

        def dispatch(message: dict, **options) -> dict:
            kind = message.get("type")
            payload = message.get("payload", {})
            correlation = message.get("correlation_id")
            native_thumbnail_fetch = (
                kind == "attachment_fetch_request"
                and isinstance(correlation, str)
                and correlation.startswith("rpc_")
            )
            attachment_id = payload.get("attachment_id") if native_thumbnail_fetch else None
            if native_thumbnail_fetch and isinstance(attachment_id, str):
                with thumbnail_fetch_lock:
                    thumbnail_fetch_counts[attachment_id] = (
                        thumbnail_fetch_counts.get(attachment_id, 0) + 1)
            text_request = kind in {"message_send", "message_send_formatted"}
            keyed_text = text_request and payload.get("request_id")
            if text_request:
                observed["all_text_requests"].append({
                    "kind": kind, "request_id": payload.get("request_id"),
                    "session_hash": hashlib.sha256(message.get("session_id", "").encode("utf-8")).hexdigest(),
                })
            scalar = kind in {"message_forward", "message_forward_with_options"}
            group = kind in {"photo_album_forward_request", "media_album_forward_request"}
            if kind == "attachment_fetch_request" and payload.get("attachment_id") in file_attachments:
                observed["inline_file_fetches"].append(payload["attachment_id"])
            if keyed_text or scalar or group:
                observed["requests"].append([kind, payload.get("request_id")])
            if keyed_text:
                observed["text_options"].append({name: payload.get(name)
                    for name in ("request_id", "clear_draft", "formatting")})
            if kind in {"photo_album_upload_init_request", "media_album_upload_init_request",
                        "attachment_upload_init_once_request"}:
                if payload.get("request_id") not in source_keys:
                    observed["new_uploads"] += 1
            audit_draft = audit_stash_drafts and (keyed_text or scalar or group)
            target = payload.get("target_conversation_id", payload.get("conversation_id"))
            draft_query = {**message, "type": MessageType.DRAFT_LIST_REQUEST, "payload": {}}

            def current_draft():
                result = original(draft_query, **options)
                assert result["type"] == MessageType.DRAFT_LIST_RESPONSE, result
                return next((row for row in result["payload"]["drafts"]
                             if row["conversation_id"] == target), None)

            before_draft = current_draft() if audit_draft else None
            response = original(message, **options)
            if native_thumbnail_fetch:
                with thumbnail_fetch_lock:
                    response_kind = response.get("type", "")
                    thumbnail_fetch_responses[response_kind] = (
                        thumbnail_fetch_responses.get(response_kind, 0) + 1)
            if audit_draft:
                assert current_draft() == before_draft, "Stash dispatch changed its recipient cloud draft"
                observed["preserved_stash_drafts"].append({"kind": kind, "request_id": payload.get("request_id"),
                    "draft_present": before_draft is not None})
            delivered = response.get("payload", {})
            if without_silent_album_capability and response.get("type") == "account_features_response":
                delivered.pop("photo_album_forward_silent_supported", None)
            if without_schedule_capability and response.get("type") == "account_features_response":
                delivered.pop("message_forward_schedule_supported", None)
                delivered.pop("photo_album_forward_schedule_supported", None)
                delivered.pop("media_album_forward_schedule_supported", None)
            if response.get("type") == "message_deliver" and (delivered.get("document_media") or {}).get("kind") == "file":
                file_attachments.add(delivered["attachment_id"])
            if keyed_text or scalar or group:
                record = {"request": deepcopy(payload), "response": deepcopy(response)}
                observed["text" if keyed_text else "scalars" if scalar else "groups"].append(record)
            return response

        app.dispatch = dispatch
        with ThreadedControlPlaneServer(("127.0.0.1", port), app) as server:
            responses = 0

            def reply_fault(frame: dict) -> bool:
                nonlocal responses
                payload = frame.get("payload", {})
                if not payload.get("request_id") or frame.get("correlation_id", "").startswith("push_"):
                    return False
                comment = (frame.get("type") == "message_deliver" and not payload.get("source_conversation_id")
                           and not payload.get("contact_card"))
                forward = frame.get("type") in {"photo_album_forward_response", "media_album_forward_response"} or (
                    frame.get("type") == "message_deliver" and bool(payload.get("source_conversation_id")))
                if hold_comment_until and (forward if gate_forward else comment):
                    deadline = time.monotonic() + 15
                    while not Path(hold_comment_until).exists() and time.monotonic() < deadline:
                        time.sleep(0.02)
                    assert Path(hold_comment_until).exists(), "Owned original dispatch gate was not released"
                matches = (fault == "text" and comment) or (
                    fault == "group" and frame.get("type") in {"photo_album_forward_response", "media_album_forward_response"}) or (
                    fault == "scalar" and frame.get("type") == "message_deliver" and bool(payload.get("source_conversation_id")))
                if not matches:
                    return False
                index = responses
                responses += 1
                return index == (0 if fault == "text" else drop_index)

            dropped = drop_first_reply(server, reply_fault, "request_id") if fault or hold_comment_until else []
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            pipe.send(("ready", server.server_address[1], os.getpid()))
            ready = True
            try:
                assert pipe.recv() == "stop"
            finally:
                server.shutdown()
                worker.join(5)
                assert not worker.is_alive()
        with thumbnail_fetch_lock:
            counts = list(thumbnail_fetch_counts.values())
            observed["thumbnail_fetches"] = {
                "requests": sum(counts), "distinct_attachments": len(counts),
                "maximum_requests_per_attachment": max(counts, default=0),
                "attachments_requested_more_than_once": sum(count > 1 for count in counts),
                "response_types": dict(thumbnail_fetch_responses),
            }
        pipe.send(("stopped", {**observed, "dropped": dropped}))
    except BaseException as error:
        if not ready:
            try:
                pipe.send(("startup-error", type(error).__name__, getattr(error, "errno", None)))
            except (OSError, EOFError):
                pass  # The parent may already have stopped waiting for this owned child.
        raise
    finally:
        pipe.close()


@contextmanager
def service(database: Path, port: int = 0, fault: str = "", source_keys: tuple[str, ...] = (),
            drop_index: int = 0, hold_comment_until: str = "", redacted_contact: bool = False,
            clock_file: str = "", checklist_fixture: bool = False,
            without_silent_album_capability: bool = False, gate_forward: bool = False,
            audit_stash_drafts: bool = False, without_schedule_capability: bool = False,
            scheduled_clock: bool = False):
    context = multiprocessing.get_context("spawn")
    parent, child = context.Pipe()
    process = context.Process(target=serve, args=(child, str(database), port, fault, source_keys,
                                                drop_index, hold_comment_until, redacted_contact, clock_file,
                                                checklist_fixture, without_silent_album_capability, gate_forward,
                                                audit_stash_drafts, without_schedule_capability, scheduled_clock))
    try:
        process.start()
    except BaseException:
        parent.close()
        raise
    finally:
        child.close()
    state = {}
    ready = False
    try:
        assert parent.poll(15), "Owned native reference service did not start"
        response = parent.recv()
        if response[0] == "startup-error":
            raise RuntimeError(
                "Owned native reference service startup failed: "
                f"{response[1]} (errno {response[2]})"
            )
        kind, actual_port, pid = response
        assert kind == "ready" and pid == process.pid
        state.update(port=actual_port, pid=pid)
        ready = True
        yield state
    finally:
        try:
            if ready:
                if process.is_alive():
                    parent.send("stop")
                # Drain the potentially large receipts before joining the owned child.
                received = parent.poll(10)
                reply = parent.recv() if received else None
                process.join(10)
                if process.is_alive():
                    process.terminate()  # Only the exact service child created above.
                    process.join(5)
                    raise AssertionError("Owned native reference service did not stop")
                assert process.exitcode == 0 and reply is not None
                kind, result = reply
                assert kind == "stopped"
                state["result"] = result
                if "evidence" in state:
                    Path(state["evidence"]).write_text(json.dumps(result, indent=2), encoding="utf-8")
            else:
                process.join(10)
                if process.is_alive():
                    process.terminate()  # Only this fixture's child that never reported ready.
                    process.join(5)
                    assert not process.is_alive(), "Owned failed-start service did not stop"
        finally:
            parent.close()


def verify_scheduled_native(args: argparse.Namespace) -> dict:
    binary, qt_bin, evidence = args.binary.resolve(), args.qt_bin.resolve(), args.evidence_dir.resolve()
    assert binary.is_file() and qt_bin.is_dir()
    evidence.mkdir(parents=True, exist_ok=False)
    sha = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
    names = (
        "client/src/backend/message_forward_options.h", "client/src/backend/backend_models.h",
        "client/src/chat/chat_store.cpp", "client/src/transport/control_plane_client.cpp",
        "client/src/app_desktop/main.cpp", "client/src/app_desktop/tests/photo_album_forward_batch_smoke.cpp",
        "client/src/app_desktop/tests/photo_album_forward_smoke.h", "client/src/storage/chat_cache.cpp",
        "client/src/app_desktop/desktop_local_passcode.cpp", "server/server/protocol.py",
        "server/server/app.py", "server/server/services/chat.py", "server/server/message_sends.py",
        "server/server/control_plane.py", "scripts/validate_scheduled_forward.py",
        "scripts/validate_desktop_photo_album_forward_batches.py",
        "scripts/validate_desktop_photo_album_forward.py", "scripts/validate_connection_resume.py",
        "scripts/validate_message_forward_once.py", "scripts/validation_media.py",
        "scripts/validate_chat_photo_albums.py", "scripts/validate_template_photo_batch.py",
    )
    inputs = {name: sha(ROOT / name) for name in names}
    digest = sha(binary)
    environment = os.environ.copy()
    environment.update(QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    media_shape = getattr(args, "media_shape", None)
    if media_shape:
        from scripts.validate_media_album_forwards import owned_directory, parts, send_source
    control = args.schedule_control
    refused = control not in ("normal", "lost-ack")
    records = []
    for case in args.case:
        grouped = case in {"normal", "large", "mixed", "three"}
        folder = evidence / case
        folder.mkdir()
        context = (owned_directory(folder, "runtime") if media_shape
                   else tempfile.TemporaryDirectory(prefix="owned-native-scheduled-original-"))
        with context as temporary:
            root = Path(temporary).resolve()
            ui = root / "ui"
            preferences = ui / "Telegram-like"
            preferences.mkdir(parents=True)
            (preferences / "app_desktop_workflow_test.ini").write_bytes(
                ("[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n").encode("utf-8"))
            database = root / "service.sqlite"
            clock_file = root / "clock-offset.txt"
            clock_file.write_bytes(b"0")
            seed_keys = ("scheduled.native.source",)
            if case == "three":
                seed_keys += tuple(f"scheduled.native.source.extra.{index}" for index in range(2))
            config = {"scheduled": True, "schedule_control": control, "entry": "ordinary",
                "record_case": case, "case": case, "source_groups": [], "independent_source": False,
                "options": 2 if case == "scalar-photo" else 0, "silent": args.silent,
                "without_comment": control != "comment",
                "comment": "Original forward comment" if control == "comment" else "",
                "photo": case != "scalar-text"}

            if media_shape:
                config.update(media_album=True, videos_only=media_shape == "videos")

            def launch(phase: str, port: int) -> dict:
                config["phase"] = phase
                (ui / "album-forward-input.json").write_bytes(json.dumps(config).encode("utf-8"))
                command = [str(binary), "--ui-photo-album-forward-smoke", "--host", "127.0.0.1", "--port", str(port),
                    "--user", "alice", "--password", "alice_pw", "--device", "owned-native-scheduled-original",
                    "--cache-file", str(ui / "owned-scheduled-forward-cache"), "--smoke-save-dir", str(ui)]
                with (folder / (phase + ".log")).open("w", encoding="utf-8") as stream:
                    result = subprocess.run(command, cwd=ROOT, env=environment, stdout=stream,
                        stderr=subprocess.STDOUT, timeout=90)
                for path in (*ui.glob("scheduled-forward-*"), *ui.glob("album-batch-*.json"),
                             *ui.glob("album-forward-*"), *ui.glob("media-album-video-*")):
                    if path.is_file():
                        shutil.copy2(path, folder / path.name)
                (folder / (phase + "-status.json")).write_bytes(json.dumps({"exit": result.returncode,
                    "binary_unchanged": sha(binary) == digest}, indent=2).encode("utf-8"))
                assert result.returncode == 0, f"Scheduled native {case}/{control}/{phase} failed; see {folder}"
                log = (folder / (phase + ".log")).read_text(encoding="utf-8", errors="replace")
                assert "compile=6.11.3 runtime=6.11.3" in log and "[ok] actual native durable photo-album forwarding" in log
                return json.loads((ui / ("album-batch-" + phase + ".json")).read_text(encoding="utf-8"))

            with service(database, fault=("group" if grouped else "scalar") if control == "lost-ack" else "", source_keys=seed_keys,
                    clock_file=str(clock_file), without_schedule_capability=(control == "old-capability"
                        or (control == "group" and case == "normal")),
                    scheduled_clock=True) as first:
                with Peer(("127.0.0.1", first["port"])) as alice, Peer(("127.0.0.1", first["port"])) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    source = open_chat(alice, alice.actor)["conversation_id"]
                    if grouped:
                        count = 10 if case == "large" else 2
                        source_members = parts(media_shape, count) if media_shape else None
                        album = (send_source(alice, seed_keys[0], source_members, source) if media_shape
                                 else send_album(alice, seed_keys[0],
                                     [PHOTOS[index % 2] for index in range(count)], conversation_id=source))
                        rows = album["messages"]
                        identifiers = album["message_ids"]
                        config["source_groups"] = [identifiers]
                        if case == "mixed":
                            note = expect(alice, MessageType.MESSAGE_SEND,
                                {"conversation_id": source, "text": "Mixed scheduled refusal"}, "message_deliver")
                            rows = [*rows, note]
                            identifiers = [*identifiers, note["message_id"]]
                        elif case == "three":
                            for index in range(2):
                                extra = send_album(alice, seed_keys[0] + f".extra.{index}", conversation_id=source)
                                rows = [*rows, *extra["messages"]]
                                identifiers = [*identifiers, *extra["message_ids"]]
                                config["source_groups"].append(extra["message_ids"])
                    elif config["photo"]:
                        photo = upload_document(alice, conversation_id=source, filename="native-scheduled.png",
                            mime_type="image/png", contents=PHOTOS[0][1], caption="Original scheduled photo",
                            request_id=seed_keys[0])
                        rows, identifiers = [photo], [photo["message_id"]]
                    else:
                        text = expect(alice, MessageType.MESSAGE_SEND, {"conversation_id": source,
                            "text": "Original scheduled native text"}, "message_deliver")
                        rows, identifiers = [text], [text["message_id"]]
                    expect(alice, MessageType.DRAFT_SAVE_REQUEST, {"conversation_id": source,
                        "text": "Owned source cloud draft"}, "draft_save_response")
                    drafts = expect(alice, MessageType.DRAFT_LIST_REQUEST, {}, "draft_list_response")
                    source_draft = next(row for row in drafts["drafts"] if row["conversation_id"] == source)
                    target = expect(bob, MessageType.CONVERSATION_SYNC,
                        {"conversation_ids": [PEER]}, "conversation_sync")
                    baseline = target_snapshot(next(room["messages"] for room in target["conversations"]
                        if room["conversation_id"] == PEER))
                    seed_session_hash = hashlib.sha256(alice.credential.encode("utf-8")).hexdigest()
                    config.update(source=source, destination=PEER, ids=list(reversed(identifiers)),
                        ordered_ids=identifiers, count=len(identifiers), baseline_target_ids=list(baseline),
                        scheduled_at_ms=(int(time.time() * 1000) // 60000 + 3) * 60000,
                        expected_operations=[{"kind": "group" if grouped else "scalar",
                            "ids": identifiers, "photo": config["photo"]}])
                first_native = launch("first", first["port"])
            observed = first["result"]
            (folder / "first-observed.json").write_bytes(json.dumps(observed, indent=2).encode("utf-8"))
            assert not observed["scalars" if grouped else "groups"] and not observed["new_uploads"] and not observed["text"]
            assert all(row["session_hash"] == seed_session_hash for row in observed["all_text_requests"]), \
                "Scheduled no-comment/refusal attempted native text send"
            requests = [item["request"] for item in observed["groups" if grouped else "scalars"]]
            if refused:
                assert not requests and first_native["scheduled_refusal"] and first_native["input_preserved"]
            else:
                expected_attempts = 2 if control == "lost-ack" else 1
                assert len(requests) == expected_attempts
                assert all(item == requests[0] for item in requests)
                assert requests[0]["request_id"] == first_native["request_id"]
                assert requests[0]["scheduled_at_ms"] == config["scheduled_at_ms"]
                assert requests[0].get("silent", False) == args.silent
                if grouped:
                    assert requests[0]["source_message_ids"] == identifiers
                else:
                    assert requests[0]["source_message_id"] == identifiers[0]
                assert requests[0]["drop_author"] == requests[0]["drop_media_captions"] == (case == "scalar-photo")
                assert observed["dropped"] == ([requests[0]["request_id"]] if control == "lost-ack" else [])
                assert first_native["original_cache_captured"] and first_native["newer_input_preserved"]
            with service(database, source_keys=seed_keys, clock_file=str(clock_file), scheduled_clock=True) as audit:
                with Peer(("127.0.0.1", audit["port"])) as alice, Peer(("127.0.0.1", audit["port"])) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    target = expect(bob, MessageType.CONVERSATION_SYNC,
                        {"conversation_ids": [PEER]}, "conversation_sync")
                    current = next(room["messages"] for room in target["conversations"] if room["conversation_id"] == PEER)
                    assert target_snapshot(current) == baseline, "Scheduled original reached recipient before due"
                    queued = expect(alice, MessageType.SCHEDULED_MESSAGES_LIST_REQUEST,
                        {"conversation_id": PEER}, "scheduled_messages_response")["messages"]
                    assert len(queued) == (0 if refused else len(identifiers))
                    drafts = expect(alice, MessageType.DRAFT_LIST_REQUEST, {}, "draft_list_response")
                    assert next(row for row in drafts["drafts"] if row["conversation_id"] == source) == source_draft
                    if not refused:
                        assert [row["message_id"] for row in queued] == first_native["canonical_ids"]
                        for index, row in enumerate(queued):
                            assert row["scheduled"] and row["scheduled_at_ms"] == config["scheduled_at_ms"]
                            assert row["silent"] == args.silent and bool(row.get("grouped_id")) == grouped
                            assert row["text"] == ("" if case == "scalar-photo" else rows[index]["text"])
                            assert row["attachment_id"] == rows[index].get("attachment_id", "")
                            if media_shape:
                                assert row["mime_type"] == source_members[index]["mime_type"]
                                assert row.get("document_media") == source_members[index].get("document_media")
                                expected_formatting = source_members[index].get("formatting")
                                if expected_formatting and not (
                                        expected_formatting["spans"] or expected_formatting["blocks"]):
                                    expected_formatting = None
                                assert rows[index].get("formatting") == expected_formatting
                                assert row.get("formatting") == rows[index].get("formatting")
            if refused:
                records.append({"case": case, "control": control, "passed": True,
                    "no_forward_or_text_effect": True, "source_cloud_draft_preserved": True})
                continue
            config["canonical_id"] = first_native["canonical_id"]
            config["canonical_ids"] = first_native["canonical_ids"]
            clock_file.write_bytes(b"300")
            with service(database, first["port"], source_keys=seed_keys,
                    clock_file=str(clock_file), scheduled_clock=True) as released:
                with Peer(("127.0.0.1", released["port"])) as bob:
                    bob.login("bob")
                    deadline = time.monotonic() + 5
                    copies = []
                    while time.monotonic() < deadline:
                        target = expect(bob, MessageType.CONVERSATION_SYNC,
                            {"conversation_ids": [PEER]}, "conversation_sync")
                        current = next(room["messages"] for room in target["conversations"] if room["conversation_id"] == PEER)
                        copies = [row for row in current if row["message_id"] not in baseline]
                        if len(copies) == len(identifiers):
                            break
                        time.sleep(0.05)
                    assert [row["message_id"] for row in copies] == config["canonical_ids"]
                    no_comment_copies(current, baseline, config["canonical_ids"])
                    for index, row in enumerate(copies):
                        assert not row["scheduled"] and not row["scheduled_at_ms"]
                        if config["photo"]:
                            body = expect(bob, MessageType.ATTACHMENT_FETCH_REQUEST,
                                {"attachment_id": row["attachment_id"]}, "attachment_fetch_response")
                            assert base64.b64decode(body["content_b64"], validate=True) == (
                                source_members[index]["body"] if media_shape else PHOTOS[index % 2][1])
                            if media_shape:
                                assert row["mime_type"] == source_members[index]["mime_type"]
                                assert row.get("document_media") == source_members[index].get("document_media")
                due_native = launch("due", released["port"])
                assert due_native["canonical_id"] == config["canonical_id"] and due_native["newer_input_preserved"]
            records.append({"case": case, "control": control, "passed": True,
                "request_id": first_native["request_id"], "canonical_id": config["canonical_id"],
                "recipient_hidden_until_due": True, "exact_once_after_restart": True,
                "source_cloud_draft_preserved": True, "clock_fixture_seconds": 300,
                "media_shape": media_shape, "client_pids": [first_native.get("client_pid"), due_native.get("client_pid")],
                "service_pids": [first["pid"], audit["pid"], released["pid"]]})
    assert sha(binary) == digest and all(sha(ROOT / name) == value for name, value in inputs.items())
    return {"passed": True, "cases": records, "binary_sha256": digest,
        "inputs_unchanged": True, "boundary": "Actual scheduled native controls and durable Python. Owned generated media/ACK loss/older feature/cache/time fixtures; no full-page/platform/stage acceptance."}


def windows_audio_lifetime_phases(output: str) -> list[dict[str, str]]:
    """Require the application owner to retain an explicit apartment at shutdown."""
    phases = ("application-about-to-quit", "application-object-destroyed")
    prefix = "[windows-native] application-phase="
    lines = [line for line in output.splitlines()
             if any(line.startswith(prefix + phase) for phase in phases)]
    assert len(lines) == 2, "Windows audio lifetime end phases are missing or duplicated"
    pattern = (
        r"\[windows-native\] application-phase=(?P<phase>application-about-to-quit|application-object-destroyed)"
        r" thread=(?P<thread>0x[0-9A-Fa-f]+) owner-thread=(?P<owner_thread>0x[0-9A-Fa-f]+)"
        r" com-result=(?P<com_result>0x[0-9A-Fa-f]+) apartment=(?P<apartment>0x[0-9A-Fa-f]+)"
        r" qualifier=(?P<qualifier>0x[0-9A-Fa-f]+) audio-control=(?P<audio_control>\S+)"
    )
    records = []
    for phase, line in zip(phases, lines):
        match = re.fullmatch(pattern, line)
        assert match, "Windows audio lifetime end phase is malformed"
        row = match.groupdict()
        assert row["phase"] == phase, "Windows audio lifetime end phases are out of order"
        assert int(row["thread"], 16) > 0 and int(row["thread"], 16) == int(row["owner_thread"], 16), \
            "Windows audio lifetime end phase is not on the application owner thread"
        assert int(row["com_result"], 16) == 0, "Windows audio application apartment is unavailable"
        assert int(row["apartment"], 16) in {0, 1, 3} and int(row["qualifier"], 16) == 0, \
            "Windows audio application lifetime has no explicit apartment"
        assert row["audio_control"] in {"baseline", "main-apartment", "main-provider"}, \
            "Windows audio lifetime control is unknown"
        records.append(row)
    assert int(records[0]["thread"], 16) == int(records[1]["thread"], 16), \
        "Windows audio application owner changed during shutdown"
    assert records[0]["audio_control"] == records[1]["audio_control"], \
        "Windows audio lifetime control changed during shutdown"
    return records


def verify(args: argparse.Namespace) -> dict:
    without_comment = getattr(args, "without_comment", False)
    recipient_batch = getattr(args, "recipient_batch", False)
    binary = args.binary.resolve()
    evidence = args.evidence_dir.resolve()
    qt_bin = args.qt_bin.resolve()
    assert binary.is_file() and qt_bin.is_dir()
    evidence.mkdir(parents=True, exist_ok=False)
    sources = (
        "client/src/backend/poll_forward.h", "client/src/transport/poll_codec.h",
        "server/server/services/polls.py", "server/server/poll_records.py",
        "client/src/backend/contact_card.h", "client/src/transport/contact_card_codec.h",
        "scripts/validate_contact_vcard.py",
        "scripts/validate_message_forward_once.py",
        "client/src/app_desktop/main.cpp", "client/src/app_desktop/bubble_list_view.cpp",
        "client/src/app_desktop/desktop_widgets.cpp",
        "client/src/chat/chat_store.h", "client/src/chat/chat_store.cpp",
        "client/src/accounts/account_session.cpp", "client/src/transport/control_plane_client.cpp",
        "client/src/app_desktop/tests/photo_album_forward_batch_smoke.cpp",
        "scripts/validate_desktop_photo_album_forward_batches.py", "server/server/app.py",
        "server/server/services/chat.py", "scripts/validation_media.py", "scripts/fixtures/story-blue.mp4",
        "client/src/app_desktop/tests/photo_album_forward_smoke.h", "scripts/fixtures/business-bot-video.mp4",
        "scripts/fixtures/business-bot-video.json",
        "scripts/fixtures/business-bot-animation.gif", "scripts/fixtures/business-bot-animation.json",
        "client/src/app_desktop/tests/fixtures/animation_mp4.h", "scripts/validate_business_bot_animation.py",
        "scripts/validate_template_voice.py",
        "scripts/fixtures/round-video.mp4", "scripts/fixtures/round-video.json",
        "scripts/validate_business_bot_video_note.py", "scripts/validate_business_bot_sticker.py",
        "scripts/validate_sticker_library.py", "client/src/media/sticker_document.h",
        "client/src/media/sticker_limits.h", "client/src/animation/tests/fixtures/square.webp",
        "client/src/animation/tests/fixtures/moving_square.tgs",
        "client/src/animation/tests/fixtures/transparent.webm",
        "client/src/animation/tests/fixtures/transparent_reference.bgra",
        "client/src/app_desktop/tests/business_bots_smoke.h",
        "client/src/app_desktop/tests/business_bots_smoke.cpp",
    )
    sha = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
    inputs = {n: sha(ROOT / n) for n in sources}
    digest = sha(binary)
    environment = os.environ.copy()
    environment.update(QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    records = []
    for case, (counts, options) in CASES.items():
        if args.case and case not in args.case:
            continue
        folder = evidence / case
        folder.mkdir()
        record_case = case
        poll = next((kind for kind, cases in POLL_CASES.items() if case in cases), "")
        quiz = poll.startswith("quiz-")
        configuration = getattr(args, "poll_configuration", None)
        assert not configuration or poll, "Configured poll selection needs a poll case"
        option_photos = getattr(args, "poll_option_photos", False)
        question_photo = getattr(args, "poll_question_photo", False)
        feedback_photo = getattr(args, "poll_feedback_photo", False)
        assert not option_photos or poll, "Option-photo originals need a poll case"
        quiz = quiz or configuration == "quiz-revote" or (not option_photos and configuration == "combined")
        assert not question_photo or poll, "Question photos need a poll case"
        assert not feedback_photo or quiz, "Feedback photos need a quiz case"
        expire_on_loss = getattr(args, "expire_poll_on_loss", False)
        assert not expire_on_loss or configuration in {"timed", "hidden", "combined", "open-combined"}
        open_answers = bool(configuration and configuration.startswith("open-"))
        quiz_creator = quiz and case.endswith("-creator")
        contact = next((kind for kind, cases in CONTACT_CASES.items() if case in cases), "")
        explicit_file = case in AS_FILE_CASES
        video_case = case in VIDEO_CASES
        voice = case in VOICE_CASES
        video_note = case in VIDEO_NOTE_CASES
        sticker = next((kind for kind, cases in STICKER_CASES.items() if case in cases), "")
        music = "music" if case in MUSIC_CASES else "regular-audio" if case in REGULAR_AUDIO_CASES else ""
        animation = "gif" if case in GIF_CASES else "gifv" if case in GIFV_CASES else ""
        if poll:
            case = case.removeprefix(poll + "-")
            if quiz_creator:
                case = case.removesuffix("-creator")
            files = FILES
            document = None
        elif contact:
            case = case.removeprefix(contact + "-")
            files = FILES
            document = None
        elif sticker:
            case = case.removeprefix(sticker + "-")
            files = STICKER_FILES[sticker]
            document = STICKER_DOCUMENTS[sticker]
        elif video_note:
            case = case.removeprefix("round-")
            files = VIDEO_NOTE_FILES
            document = VIDEO_NOTE_DOCUMENT
        elif music:
            case = case.removeprefix(music + "-")
            files = MUSIC_FILES[music]
            document = MUSIC_DOCUMENTS[music]
        elif voice:
            case = case.removeprefix("voice-")
            files = VOICE_FILES
            document = VOICE_DOCUMENT
        elif animation:
            case = case.removeprefix(animation + "-")
            files = ANIMATION_FILES[animation]
            document = ANIMATION_DOCUMENTS[animation]
        elif video_case:
            case = case.removeprefix("video-")
            files = VIDEO_FILES
            document = VIDEO_DOCUMENT
        elif explicit_file:
            case = case.removeprefix("as-")
            files = AS_FILES
            document = FILE_DOCUMENT
        else:
            files = FILES
            document = None
        file_case = case in FILE_CASES
        decoder = "sticker" if sticker else "audio" if voice or music else "animation" if animation else "video" if video_case or video_note else ""
        scenario = case.removeprefix("mixed-") if case.startswith("mixed-") else case
        if file_case:
            scenario = "text-loss" if case == "file-comment-loss" else case.removeprefix("file-")
        if recipient_batch:
            scenario = "cache" if case == "cache" else "modal-retry"
        stale_stash_menu = getattr(args, "stale_stash_menu", False)
        rejected = case in {"unsupported", "over-limit"} or stale_stash_menu
        first_only = rejected or case in {"mixed", "singleton", "scalar-text", "scalar-photo", "scalar-direct-photo", "max-mixed",
            "file", "files", "file-names", "file-caption", "file-mixed", "file-max", "file-max-only"} or scenario in {
            "cache", "cancel-first", "cancel-last", "closed", "modal-retry"}
        scalar_loss = case in {"mixed-first-loss", "mixed-last-loss", "mixed-modal-retry", "fragment-loss", "scalar-photo-loss", "scalar-direct-photo-loss",
            "file-loss", "file-first-loss", "file-last-loss", "file-modal-retry", "file-source-gone"}
        fault = "scalar" if scalar_loss else "text" if scenario == "text-loss" else "" if first_only and scenario != "modal-retry" else "group"
        if recipient_batch and scenario == "modal-retry":
            fault = "scalar" if case in {"scalar-text", "scalar-direct-photo"} else "group"
        seed_keys = tuple("native-forward-source-" + str(index) for index in range(len(counts)))
        with tempfile.TemporaryDirectory(prefix="owned-native-original-references-") as temporary:
            root = Path(temporary).resolve()
            ui = root / "ui"
            preferences = ui / "Telegram-like"
            preferences.mkdir(parents=True)
            (preferences / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n", encoding="utf-8")
            database = root / "service.sqlite"
            clock_file = root / "clock-offset.txt"
            clock_file.write_text("0", encoding="utf-8")
            config = {"record_case": record_case, "scenario": scenario,
                "case": "batch-retry" if scenario == "modal-retry" else case,
                "options": options, "comment": "Original forward comment",
                "silent": getattr(args, "silent", False),
                "entry": "batch" if scenario == "modal-retry" else "stash" if scenario == "stash" else "ordinary",
                "independent_source": False, "expect_rejected": rejected, "first_only": first_only,
                "capture_pending": case in {"mixed", "singleton", "scalar-text", "scalar-photo", "scalar-direct-photo", "mixed-last-loss",
                    "file", "files", "file-caption", "file-names", "file-mixed", "file-last-loss"}}
            if recipient_batch:
                config.update(entry="batch", capture_pending=False,
                              batch_stale_quiet_menu=getattr(args, "batch_stale_quiet_menu", False))
            if config["entry"] == "batch":
                config["audit_batch_originals"] = scenario == "modal-retry"
            if getattr(args, "stash", False):
                config["entry"] = "stash"
            if stale_stash_menu:
                config["stash_menu_stale"] = True
            if without_comment:
                config.update(without_comment=True, comment="",
                              capture_pending=not rejected and scenario != "cache")
            if config["entry"] == "batch":
                config["capture_pending"] = False
            if poll:
                config["poll_form"] = poll
                config["poll_configuration"] = configuration or ""
                config["poll_expired"] = False
                config["poll_option_photos"] = option_photos
                config["poll_question_photo"] = question_photo
                config["poll_feedback_photo"] = feedback_photo
                if option_photos:
                    config["poll_option_photo_colors"] = [[220, 40, 60],
                        [20, 100, 210] if poll.endswith("multiple") else []]
            if sticker:
                alt = document["sticker"]["alt"]
                config.update(sticker_document=document, sticker_summary=alt + " Sticker" if alt else "Sticker",
                    webm_reference=str(ROOT / "client/src/animation/tests/fixtures/transparent_reference.bgra"))
            if voice or music:
                config.update(audio_bytes=base64.b64encode(files[0][2]).decode("ascii"),
                    audio_document=document)
            if video_case or video_note:
                config.update(video_file=str(VIDEO_NOTE_FILE if video_note else VIDEO_FILE),
                    video_document=document, video_color=[0, 135, 254], video_note=video_note)
            if animation:
                config.update(animation_bytes=base64.b64encode(files[0][2]).decode("ascii"),
                    animation_document=document)
            versions = []
            audio_lifetime = []
            originals = []

            def launch(phase: str, port: int) -> dict:
                (ui / "album-forward-input.json").write_text(json.dumps({**config, "phase": phase}), encoding="utf-8")
                command = [str(binary), "--ui-photo-album-forward-smoke", "--host", "127.0.0.1", "--port", str(port),
                    "--user", "alice", "--password", "alice_pw", "--device", "owned-native-original-references",
                    "--cache-file", str(ui / "owned-forward-group-cache"), "--smoke-save-dir", str(ui)]
                started = time.monotonic()
                status = {"exit": None, "windows_exit_hex": None, "timed_out": False,
                          "timeout_seconds": 120, "launch_error": None}
                try:
                    with (folder / (phase + ".log")).open("w", encoding="utf-8") as log:
                        result = subprocess.run(command, cwd=ROOT, env=environment, stdout=log,
                                                stderr=subprocess.STDOUT, timeout=120)
                    status["exit"] = result.returncode
                    if sys.platform == "win32":
                        status["windows_exit_hex"] = f"0x{result.returncode & 0xFFFFFFFF:08X}"
                except subprocess.TimeoutExpired:
                    status["timed_out"] = True
                    raise
                except OSError as error:
                    status["launch_error"] = {"type": type(error).__name__, "errno": error.errno,
                                              "winerror": getattr(error, "winerror", None)}
                    raise
                finally:
                    status["elapsed_seconds"] = time.monotonic() - started
                    (folder / (phase + "-status.json")).write_text(
                        json.dumps(status, indent=2) + "\n", encoding="utf-8")
                    artifacts = list(ui.glob("album-*"))
                    artifacts.extend(ui.glob("scalar-*"))
                    artifacts.extend(ui.glob("recipient-batch-*"))
                    for artifact in artifacts:
                        if artifact.is_file():
                            shutil.copy2(artifact, folder / artifact.name)
                        elif (video_note or sticker) and artifact.is_dir() and artifact.name.startswith(("album-round-", "album-sticker-")):
                            shutil.copytree(artifact, folder / artifact.name, dirs_exist_ok=True)
                assert result.returncode == 0, f"Native original references {case}/{phase} failed with exit={result.returncode}; see {folder}"
                if phase == "first" and config.get("silent") and not config.get("expect_rejected"):
                    assert (folder / "scalar-forward-silent-menu.png").is_file(), "Actual silent menu original missing"
                    if config.get("silent_group_refusal"):
                        refusal_capture = "recipient-batch-refused.png" if config["entry"] == "batch" else "scalar-silent-group-refused.png"
                        assert (folder / refusal_capture).is_file(), "Actual grouped refusal original missing"
                if phase == "first" and config.get("batch_stale_quiet_menu"):
                    assert (folder / "scalar-forward-silent-menu.png").is_file()
                if phase == "first" and config.get("stash_menu_stale"):
                    assert (folder / "scalar-forward-silent-menu.png").is_file()
                    assert (folder / "scalar-stash-menu-refused.png").is_file()
                native_output = (folder / (phase + ".log")).read_text(encoding="utf-8")
                if sys.platform == "win32" and video_case and phase == "first":
                    audio_lifetime.append({"process_phase": phase,
                                           "phases": windows_audio_lifetime_phases(native_output)})
                version = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", native_output)
                assert version and version[1] == version[2] == "6.11.3"
                versions.append({"compile": version[1], "runtime": version[2]})
                proof = json.loads((ui / ("album-batch-" + phase + ".json")).read_text())
                if decoder:
                    if phase == "first":
                        assert (folder / ("album-" + decoder + "-source.png")).is_file(), "Actual source decoder frame missing"
                        if animation:
                            assert (folder / "album-animation-source-inline.png").is_file(), "Actual inline source decoder frame missing"
                        if sticker:
                            body = json.loads((folder / "album-sticker-source-body/proof.json").read_text())
                            assert body["raw_text"] and all(body[name] for name in (
                                "raw_text_preserved", "same_size", "same_pixels", "widths_match"))
                            assert (folder / "album-sticker-source-decoded.png").is_file()
                        if video_note:
                            assert (folder / "album-round-source-inline.png").is_file(), "Actual circular source frame missing"
                            body = json.loads((folder / "album-round-source-body/proof.json").read_text())
                            assert body["raw_text"] and all(body[name] for name in (
                                "raw_text_preserved", "same_size", "same_pixels", "widths_match"))
                    operations = config.get("expected_operations", [])
                    if scenario == "cancel-first":
                        operations = operations[1:]
                    elif scenario == "cancel-last":
                        operations = operations[:-1]
                    if proof.get("message_ids") and not proof.get("closed_owner") and any(
                            operation.get(decoder) for operation in operations):
                        assert (folder / ("album-" + decoder + "-target.png")).is_file(), "Actual confirmed-copy decoder frame missing"
                        if animation:
                            assert (folder / "album-animation-target-inline.png").is_file(), "Actual inline confirmed-copy decoder frame missing"
                        if sticker:
                            body = json.loads((folder / "album-sticker-target-body/proof.json").read_text())
                            assert all(body[name] for name in ("raw_text_preserved", "same_size", "same_pixels", "widths_match"))
                            assert (folder / "album-sticker-target-decoded.png").is_file()
                        if video_note:
                            assert (folder / "album-round-target-inline.png").is_file(), "Actual circular target frame missing"
                            body = json.loads((folder / "album-round-target-body/proof.json").read_text())
                            assert all(body[name] for name in ("raw_text_preserved", "same_size", "same_pixels", "widths_match"))
                return proof

            drop_index = 0 if recipient_batch or scalar_loss or case == "first-loss" else len(counts) - 1
            gate = str(ui / "album-batch-comment-release") if scenario.startswith("cancel-") or config["capture_pending"] else ""
            with service(database, fault=fault, source_keys=seed_keys, drop_index=drop_index,
                         hold_comment_until=gate, redacted_contact=contact == "redacted-contact",
                         clock_file=str(clock_file), checklist_fixture=(case == "unsupported"),
                         without_silent_album_capability=args.without_silent_album_capability,
                         gate_forward=without_comment, audit_stash_drafts=config["entry"] in {"stash", "batch"}) as first:
                first["evidence"] = folder / "first-service.json"
                with Peer(("127.0.0.1", first["port"])) as actor:
                    actor.login("alice")
                    saved = open_chat(actor, actor.actor)["conversation_id"]
                    destination = PEER
                    batch_destinations = []
                    batch_baselines = {}
                    batch_drafts = {}
                    if recipient_batch:
                        created = expect(actor, MessageType.CONVERSATION_CREATE, {
                            "peer_kind": "group", "title": "Quiet recipient batch destination",
                            "participant_user_ids": ["u_alice", "u_bob"]}, "conversation_updated")
                        batch_destinations = [destination, created["conversation_id"]]
                    if (quiz and not quiz_creator) or open_answers:
                        saved = PEER
                        created = expect(actor, MessageType.CONVERSATION_CREATE, {
                            "peer_kind": "group", "title": "Quiz forward destination",
                            "participant_user_ids": ["u_alice", "u_bob"]}, "conversation_updated")
                        destination = created["conversation_id"]
                    if contact:
                        created = actor.request(MessageType.CONVERSATION_CREATE, {
                            "peer_kind": "group", "title": "Contact forward destination",
                            "participant_user_ids": ["u_alice", "u_bob"]})
                        assert created["type"] == "conversation_updated"
                        destination = created["payload"]["conversation_id"]
                        if contact not in {"raw-vcard", "redacted-contact"}:
                            added = actor.request(MessageType.CONTACT_ADD, {
                                "target_user_id": "u_bob", "display_name": "Private source alias"})
                            assert added["type"] == "contact_list_response"
                        config["contact_form"] = contact
                        config["contact_direct_peer"] = PEER
                    source_rows = []

                    def source_note() -> str:
                        time.sleep(0.21)
                        result = actor.request(MessageType.MESSAGE_SEND, {"conversation_id": saved, "text": "Owned mixed source note"})
                        assert result["type"] == "message_deliver", result
                        identifier = result["payload"]["message_id"]
                        source_rows.append({"id": identifier, "group": "", "photo": False,
                            "text": "Owned mixed source note", "formatting": None})
                        return identifier

                    def source_file(index: int = 0) -> str:
                        if poll:
                            time.sleep(0.21)
                            question = "Original poll " + str(index + 1)
                            multiple = poll.endswith("multiple")
                            payload = {
                                "conversation_id": saved, "question": question, "options": ["A", "B"],
                                "multiple_choice": multiple}
                            if quiz:
                                payload["settings"] = {"revoting": False,
                                    "correct_options": [0, 1] if multiple else [1],
                                    "explanation": "Original answer feedback"}
                            if question_photo:
                                payload["photo_b64"] = base64.b64encode(PHOTOS[0][1]).decode("ascii")
                                payload.setdefault("settings", {})
                            if configuration or option_photos or feedback_photo:
                                payload["settings"] = poll_configuration(configuration, multiple,
                                    int(time.time() * 1000) + (0 if expire_on_loss else 3_600_000), option_photos, quiz,
                                    feedback_photo)
                            if (quiz and not quiz_creator) or open_answers:
                                with Peer(("127.0.0.1", first["port"])) as creator:
                                    creator.login("bob")
                                    created = expect(creator, MessageType.POLL_CREATE_CONFIGURED_REQUEST,
                                        payload, "poll_updated")
                                feedback_id = created["poll"]["explanation_photo_id"]
                                question_media = {name: created[name] for name in
                                    ("attachment_id", "filename", "mime_type", "size_bytes")}
                                response = actor.request(MessageType.POLL_GET_REQUEST, {
                                    "conversation_id": saved, "message_id": created["message_id"]})
                            else:
                                response = actor.request(MessageType.POLL_CREATE_CONFIGURED_REQUEST if quiz or configuration or option_photos or question_photo
                                    else MessageType.POLL_CREATE_REQUEST, payload)
                                feedback_id = response.get("payload", {}).get("poll", {}).get("explanation_photo_id", "")
                                question_media = {name: response.get("payload", {}).get(name, 0 if name == "size_bytes" else "")
                                    for name in ("attachment_id", "filename", "mime_type", "size_bytes")}
                            assert response["type"] == "poll_updated", response.get("payload", {}).get("code")
                            payload = response["payload"]
                            assert [option["text"] for option in payload["poll"]["options"]] == ["A", "B"]
                            if (quiz and not quiz_creator) or open_answers:
                                assert payload["poll"]["correct_options"] == [] and not payload["poll"]["explanation"]
                                assert payload["poll"]["can_close"] is False
                                if open_answers:
                                    assert payload["poll"]["can_add_option"] is True
                            source_rows.append({"id": payload["message_id"], "group": "", "photo": False,
                                "poll": True, "poll_data": payload["poll"], "text": question, "formatting": None,
                                "feedback_photo_id": feedback_id,
                                **question_media})
                            return payload["message_id"]
                        if contact:
                            time.sleep(0.21)
                            subject = LEGACY_CONTACT_USER_ID if contact == "redacted-contact" else "u_bob"
                            body = {"conversation_id": saved, "target_user_id": "" if contact == "raw-vcard" else subject}
                            operation = MessageType.MESSAGE_SEND_CONTACT
                            if contact not in {"contact", "redacted-contact"}:
                                operation = MessageType.MESSAGE_SEND_CONTACT_ONCE
                                body.update(display_name="Shared Contact", vcard=VCARD,
                                            request_id="owned-native-contact-source-" + str(len(source_rows)))
                            response = actor.request(operation, body)
                            assert response["type"] == "message_deliver", response.get("payload", {}).get("code")
                            payload = response["payload"]
                            source_rows.append({"id": payload["message_id"], "group": "", "photo": False,
                                "contact": True, "contact_card": payload["contact_card"],
                                "text": payload["text"], "formatting": None})
                            assert "Private source alias" not in json.dumps(payload["contact_card"])
                            return payload["message_id"]
                        # Ordinary attachment creation has an established two-per-second limit.
                        time.sleep(0.51)
                        filename, mime, content = files[index]
                        if explicit_file or video_case or video_note or animation or voice or music or sticker:
                            payload = upload_document(actor, conversation_id=saved, filename=filename,
                                mime_type=mime, contents=content, document=document, caption="Original file caption")
                            assert payload["document_media"] == document
                        else:
                            response = actor.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
                                "conversation_id": saved, "caption": "Original file caption", "filename": filename,
                                "mime_type": mime, "content_b64": base64.b64encode(content).decode("ascii"),
                                "size_bytes": len(content)})
                            assert response["type"] == "message_deliver", response
                            payload = response["payload"]
                        identifier = payload["message_id"]
                        source_rows.append({"id": identifier, "group": "", "photo": False, "file": True,
                            "file_index": index, "attachment": True, "filename": filename, "mime_type": mime,
                            "size_bytes": len(content), "text": "Original file caption", "formatting": None,
                            "document_media": document, "video": bool(video_case or video_note), "video_note": video_note, "sticker": bool(sticker), "animation": bool(animation), "voice": voice, "audio": bool(voice or music)})
                        return identifier

                    first_file = source_file() if case in {"file-first-loss", "file-cancel-first"} else ""
                    first_note = source_note() if case in {"mixed-first-loss", "mixed-cancel-first"} else ""
                    source_groups = []
                    for key, count in zip(seed_keys, counts):
                        time.sleep(0.21)
                        result = send_album(actor, key, [PHOTOS[index % 2] for index in range(count)], conversation_id=saved)
                        source_groups.append(result["message_ids"])
                        for index, identifier in enumerate(result["message_ids"]):
                            source_rows.append({"id": identifier, "group": result["messages"][index]["grouped_id"],
                                "photo": True, "photo_index": index % 2, "text": PHOTOS[index % 2][2],
                                "formatting": PHOTOS[index % 2][3]})
                    selected = [identifier for group in source_groups for identifier in group]
                    if file_case:
                        if case == "file-max-only":
                            selected = [source_file(index % len(files)) for index in range(100)]
                        elif case == "files":
                            selected = [source_file(), source_file(1)]
                        elif case == "file-max":
                            selected.extend((source_file(), source_file(1)))
                        elif case in {"file", "file-names", "file-caption", "file-loss", "file-comment-loss"}:
                            selected = [source_file()]
                            if (contact or poll) and options == 2:
                                # Caption controls belong to selected media; structured bodies remain intact.
                                selected = [*source_groups[0], *selected]
                        else:
                            selected = [first_file, *selected] if first_file else [*selected, source_file()]
                    elif case == "mixed":
                        selected = [*source_groups[0], source_note()]
                    elif case in {"singleton", "fragment-loss", "scalar-photo", "scalar-photo-loss"}:
                        selected = [source_groups[-1][0]] if case.startswith("scalar-") else [*source_groups[0], source_groups[1][0]]
                    elif case == "scalar-text":
                        selected = [source_note()]
                    elif case in {"scalar-direct-photo", "scalar-direct-photo-loss"}:
                        time.sleep(1.05)
                        result = actor.request(MessageType.MESSAGE_SEND_ATTACHMENT, {
                            "conversation_id": saved, "caption": "Independent photo caption",
                            "filename": "owned-direct.png", "mime_type": "image/png",
                            "content_b64": base64.b64encode(PHOTOS[0][1]).decode("ascii"),
                            "size_bytes": len(PHOTOS[0][1]),
                        })
                        assert result["type"] == "message_deliver", result.get("payload", {}).get("code")
                        payload = result["payload"]
                        assert not payload.get("grouped_id")
                        source_rows.append({"id": payload["message_id"], "group": "", "photo": True,
                            "photo_index": 0, "text": payload["text"], "formatting": payload.get("formatting")})
                        selected = [payload["message_id"]]
                    elif case.startswith("mixed-"):
                        selected = [first_note, *selected] if first_note else [*selected, source_note()]
                    elif case == "max-mixed":
                        selected.extend((source_note(), source_note()))
                    elif case == "unsupported":
                        time.sleep(0.21)
                        result = actor.request(MessageType.CHECKLIST_CREATE_REQUEST, {
                            "conversation_id": saved, "title": "Unsupported protected checklist",
                            "tasks": ["Build", "Test"], "allow_add": False, "allow_mark": True})
                        assert result["type"] == "checklist_updated", result.get("payload", {}).get("code")
                        identifier = result["payload"]["message_id"]
                        source_rows.append({"id": identifier, "group": "", "photo": False, "unsupported": True,
                            "text": result["payload"]["text"], "formatting": None})
                        selected = [*source_groups[0], identifier]
                    wanted = set(selected)
                    selected_rows = [row for row in source_rows if row["id"] in wanted]
                    partitions = []
                    for row in selected_rows:
                        if not partitions or not row["group"] or partitions[-1][-1]["group"] != row["group"]:
                            partitions.append([])
                        partitions[-1].append(row)
                    expected = [{"kind": "group" if len(rows) > 1 else "scalar",
                        "ids": [row["id"] for row in rows], "photo": rows[0]["photo"],
                        **({name: rows[0][name] for name in ("file", "filename", "mime_type", "size_bytes", "document_media", "video", "video_note", "sticker", "animation", "voice", "audio")}
                           if rows[0].get("file") else {}),
                        **({"contact": True, "contact_card": rows[0]["contact_card"]}
                           if rows[0].get("contact") else {}),
                        **({"poll": True, "poll_data": rows[0]["poll_data"], "poll_question": rows[0]["text"],
                            **{name: rows[0][name] for name in ("attachment_id", "filename", "mime_type", "size_bytes", "feedback_photo_id")}}
                           if rows[0].get("poll") else {})} for rows in partitions]
                    pixels = next((group for group in reversed(source_groups) if any(identifier in wanted for identifier in group)), [])
                    if config["entry"] == "batch":
                        batch_destinations = batch_destinations or [destination]
                        config["batch_destinations"] = batch_destinations
                        for target in batch_destinations:
                            seeded = actor.request(MessageType.DRAFT_SAVE_REQUEST, {
                                "conversation_id": target, "text": "Owned batch cloud draft " + target})
                            assert seeded["type"] == MessageType.DRAFT_SAVE_RESPONSE, seeded
                            current = actor.request(MessageType.CONVERSATION_SYNC, {"conversation_ids": [target]})
                            assert current["type"] == "conversation_sync", current
                            room = next(row for row in current["payload"]["conversations"] if row["conversation_id"] == target)
                            batch_baselines[target] = target_snapshot(room["messages"])
                        drafts = actor.request(MessageType.DRAFT_LIST_REQUEST, {})
                        assert drafts["type"] == MessageType.DRAFT_LIST_RESPONSE, drafts
                        batch_drafts = {row["conversation_id"]: row for row in drafts["payload"]["drafts"]
                                        if row["conversation_id"] in batch_destinations}
                        assert len(batch_drafts) == len(batch_destinations)
                    if without_comment or config["entry"] in {"stash", "batch"}:
                        if config["entry"] == "stash":
                            seeded_draft = actor.request(MessageType.DRAFT_SAVE_REQUEST, {
                                "conversation_id": destination, "text": "Owned recipient cloud draft"})
                            assert seeded_draft["type"] == MessageType.DRAFT_SAVE_RESPONSE, seeded_draft
                        snapshot = actor.request(MessageType.CONVERSATION_SYNC,
                                                 {"conversation_ids": [destination]})
                        assert snapshot["type"] == "conversation_sync", snapshot
                        target = next(peer for peer in snapshot["payload"]["conversations"]
                                      if peer["conversation_id"] == destination)
                        baseline = target_snapshot(target["messages"])
                        config["baseline_target_ids"] = list(baseline)
                        seed_session_hash = hashlib.sha256(actor.credential.encode("utf-8")).hexdigest()
                    config.update(source=saved, destination=destination, source_groups=source_groups,
                        ordered_ids=[row["id"] for row in selected_rows], ids=list(reversed(selected)),
                        count=len(selected), expected_operations=expected, pixel_ids=pixels)
                    if (getattr(args, "silent", False) and args.without_silent_album_capability
                            and any(len(rows) >= 2 for rows in partitions)):
                        rejected = True
                        first_only = True
                        config.update(silent_group_refusal=True, first_only=True)
                sent = launch("first", first["port"])
            observed = first["result"]
            all_observed = observed
            batch_audits = []
            if without_comment:
                assert not observed["text"] and not observed["text_options"]
                assert all(row["session_hash"] == seed_session_hash
                           for row in observed["all_text_requests"]), "Native no-comment flow attempted a text RPC"
            assert observed["new_uploads"] == 0
            assert not observed["inline_file_fetches"], "Explicit File was automatically fetched as inline media"
            if record_case == "gif-file-max-only":
                fetches = observed["thumbnail_fetches"]
                assert fetches["requests"] > 0 and fetches["distinct_attachments"] > 0, fetches
                # The original source/target and inline captures allow a conservative
                # four complete selection-sized fetch passes.
                assert fetches["requests"] <= 4 * config["count"], (
                    "Maximum GIF thumbnails exceeded four selection-sized fetch passes", fetches)
            if config["entry"] == "batch":
                with service(database, source_keys=seed_keys, clock_file=str(clock_file)) as audit:
                    with Peer(("127.0.0.1", audit["port"])) as recipient:
                        recipient.login("bob")
                        for target in batch_destinations:
                            if rejected or scenario == "cache":
                                response = recipient.request(MessageType.CONVERSATION_SYNC,
                                    {"conversation_ids": [target]})
                                assert response["type"] == "conversation_sync", response
                                room = next(row for row in response["payload"]["conversations"]
                                            if row["conversation_id"] == target)
                                assert not no_comment_copies(room["messages"], batch_baselines[target], [])
                                batch_audits.append({"target": target, "refused_unchanged": True})
                            else:
                                batch_audits.append(audit_batch_target(recipient, target, batch_baselines[target],
                                    expected, selected_rows, all_observed, options, getattr(args, "silent", False),
                                    without_comment, completed_once=target != destination))
                    with Peer(("127.0.0.1", audit["port"])) as sender:
                        sender.login("alice")
                        drafts = sender.request(MessageType.DRAFT_LIST_REQUEST, {})
                        assert drafts["type"] == MessageType.DRAFT_LIST_RESPONSE, drafts
                        current_drafts = {row["conversation_id"]: row for row in drafts["payload"]["drafts"]
                                          if row["conversation_id"] in batch_destinations}
                        assert current_drafts == batch_drafts, "Batch replaced an original target cloud draft"
                if not rejected and scenario != "cache":
                    assert sent["batch_origin_draft_preserved"], "Native batch did not observe its original input before navigation"
                    identities = [key for target in batch_audits for key in target["original_request_ids"]]
                    assert len(set(identities)) == len(identities), "Different recipients reused original keys"
                    batch_originals = sent["batch_original_groups"]
                    assert batch_originals and len({row["request_id"] for row in batch_originals}) == len(batch_originals)
                    captured_keys = {row["request_id"] for row in batch_originals}
                    primary = next(row for row in batch_audits if row["target"] == destination)
                    assert captured_keys <= set(primary["original_request_ids"])
                    assert len(all_observed["dropped"]) == 1 and all_observed["dropped"][0] in captured_keys
                    for original in batch_originals:
                        attempts = [row for row in all_observed["groups"] + all_observed["scalars"]
                                    if row["request"].get("request_id") == original["request_id"]]
                        assert attempts and all(row["request"]["target_conversation_id"] == destination
                            and row["request"].get("source_message_ids", [row["request"].get("source_message_id")])
                            == original["source_ids"] for row in attempts)
                    assert primary["message_ids"] == sent["message_ids"]
                primary_records = {kind: [row for row in all_observed[kind]
                    if row["request"].get("target_conversation_id" if kind != "text" else "conversation_id")
                    == destination] for kind in ("groups", "scalars", "text")}
                primary_keys = {row["request"].get("request_id")
                                for rows in primary_records.values() for row in rows}
                observed = {**all_observed, **primary_records,
                    "requests": [row for row in all_observed["requests"] if row[1] in primary_keys],
                    "text_options": [row for row in all_observed["text_options"] if row["request_id"] in primary_keys]}
            traced_keys = {}
            for record in observed["groups"] + observed["scalars"]:
                payload = record["request"]
                source_ids = payload.get("source_message_ids", [payload.get("source_message_id")])
                assert source_ids in [operation["ids"] for operation in expected]
                assert payload["source_conversation_id"] == saved and payload["target_conversation_id"] == destination
                assert payload.get("drop_author", False) == (options > 0)
                assert payload.get("drop_media_captions", False) == (options == 2)
                assert payload.get("silent", False) is getattr(args, "silent", False)
                identity = (payload["target_conversation_id"], tuple(source_ids))
                assert identity not in traced_keys or traced_keys[identity] == payload["request_id"]
                traced_keys[identity] = payload["request_id"]
            for text_options in observed["text_options"]:
                assert text_options["formatting"] == {"spans": [{"offset": 0, "length": 8, "tags": "**"}], "blocks": []}
                assert text_options["clear_draft"] == (False if config["entry"] in {"stash", "batch"} else None)
            if rejected or scenario == "cache":
                assert not observed["requests"] and not observed["groups"] and not observed["scalars"] and not observed["text"]
                assert sent["rejected_before_transport"] if rejected else sent["cache_refused"]
                if without_comment or config["entry"] in {"stash", "batch"}:
                    assert all(row["session_hash"] == seed_session_hash
                               for row in observed["all_text_requests"]), "Refused stash attempted a text RPC"
                    with service(database, source_keys=seed_keys, clock_file=str(clock_file)) as audit:
                        with Peer(("127.0.0.1", audit["port"])) as recipient:
                            recipient.login("bob")
                            response = recipient.request(MessageType.CONVERSATION_SYNC,
                                                         {"conversation_ids": [destination]})
                            assert response["type"] == "conversation_sync", response
                            target = next(peer for peer in response["payload"]["conversations"]
                                          if peer["conversation_id"] == destination)
                            assert not no_comment_copies(target["messages"], baseline, [])
                records.append({"case": record_case, "passed": True, "no_forward_rpc": True})
            else:
                expected_final = expected[1:] if scenario == "cancel-first" else expected[:-1] if scenario == "cancel-last" else expected
                if first_only:
                    assert sent["resolved"] and len(observed["text"]) == (0 if without_comment else 1)
                    assert not without_comment or sent["without_comment"]
                    assert len(observed["groups"]) == sum(row["kind"] == "group" for row in expected_final) + (
                        1 if scenario == "modal-retry" and fault == "group" else 0)
                    assert len(observed["scalars"]) == sum(row["kind"] == "scalar" for row in expected_final) + (
                        1 if scenario == "modal-retry" and fault == "scalar" else 0)
                    if scenario.startswith("cancel-"):
                        assert all(key != sent["removed_request"] for _, key in observed["requests"])
                    canonical = sent["message_ids"]
                    records.append({"case": record_case, "passed": True, **sent})
                else:
                    originals = sent["original_groups"]
                    assert len(originals) == len(expected) and sent["protected_complete_admission"]
                    assert [row["source_ids"] for row in originals] == [row["ids"] for row in expected]
                    keys = [row["request_id"] for row in originals]
                    assert len(set(keys)) == len(keys) and sent["comment_key"] not in keys
                    assert not without_comment or (sent["without_comment"] and not sent["comment_key"])
                    config["pending_requests"] = sent["pending_requests"]
                    assert config["pending_requests"] and set(config["pending_requests"]) <= set(keys)
                    actual = observed["scalars"] if fault == "scalar" else observed["groups"]
                    expected_drop = sent["comment_key"] if fault == "text" else actual[drop_index]["request"]["request_id"]
                    assert observed["dropped"] == [expected_drop]
                    if expire_on_loss:
                        assert scalar_loss, "Expiry needs a committed scalar reply-loss case"
                        clock_file.write_text("91", encoding="utf-8")
                        config["poll_expired"] = True
                    with service(database, first["port"], source_keys=seed_keys,
                                 clock_file=str(clock_file), audit_stash_drafts=config["entry"] == "stash") as restored:
                        restored["evidence"] = folder / "restore-service.json"
                        if getattr(args, "append_poll_on_loss", False):
                            assert open_answers and scalar_loss and not expire_on_loss
                            with Peer(("127.0.0.1", restored["port"])) as actor:
                                actor.login("alice")
                                expect(actor, MessageType.POLL_ADD_OPTION_REQUEST, {
                                    "conversation_id": saved,
                                    "message_id": next(row["id"] for row in selected_rows if row.get("poll")),
                                    "text": "C",
                                }, "poll_updated")
                        if expire_on_loss:
                            with Peer(("127.0.0.1", restored["port"])) as actor:
                                actor.login("alice")
                                until = time.monotonic() + 10
                                while True:
                                    current = expect(actor, MessageType.POLL_GET_REQUEST, {
                                        "conversation_id": saved, "message_id": next(
                                            row["id"] for row in selected_rows if row.get("poll"))}, "poll_updated")["poll"]
                                    if current["closed"]:
                                        break
                                    assert time.monotonic() < until, "Normal service maintenance did not expire poll"
                                    time.sleep(0.05)
                                assert not current["results_hidden"]
                        if scenario == "source-gone":
                            with Peer(("127.0.0.1", restored["port"])) as actor:
                                actor.login("alice")
                                for row in selected_rows:
                                    time.sleep(0.21)
                                    if ((quiz and not quiz_creator) or open_answers) and row.get("poll"):
                                        with Peer(("127.0.0.1", restored["port"])) as creator:
                                            creator.login("bob")
                                            result = creator.request(MessageType.MESSAGE_DELETE,
                                                {"conversation_id": saved, "message_id": row["id"]})
                                    else:
                                        result = actor.request(MessageType.MESSAGE_DELETE,
                                            {"conversation_id": saved, "message_id": row["id"]})
                                    assert result["type"] == "message_deleted", result
                        recovered = launch("restore", restored["port"])
                    assert recovered["retried_requests"] == config["pending_requests"]
                    assert restored["result"]["new_uploads"] == 0
                    assert [key for kind, key in restored["result"]["requests"]
                        if kind in {"message_forward", "message_forward_with_options", "photo_album_forward_request"}] == config["pending_requests"]
                    assert len(restored["result"]["text"]) == (1 if fault == "text" else 0)
                    if without_comment:
                        assert recovered["without_comment"] and not restored["result"]["all_text_requests"]
                    if config["entry"] == "stash":
                        assert len(restored["result"]["preserved_stash_drafts"]) == len(restored["result"]["requests"])
                    assert first["pid"] != restored["pid"] and sent["client_pid"] != recovered["client_pid"]
                    canonical = recovered["message_ids"]
                    records.append({"case": record_case, "passed": True, "original_keys": keys,
                        "retry_keys": config["pending_requests"], "client_pids": [sent["client_pid"], recovered["client_pid"]],
                        "service_pids": [first["pid"], restored["pid"]], "message_ids": canonical})
                # Independent recipient order/content/bytes and durable receipt
                # identity, not a sender-side display transformation.
                with service(database, source_keys=seed_keys, clock_file=str(clock_file)) as final:
                    with Peer(("127.0.0.1", final["port"])) as recipient:
                        recipient.login("bob")
                        response = recipient.request(MessageType.CONVERSATION_SYNC, {"conversation_ids": [destination]})
                        assert response["type"] == "conversation_sync", response
                        messages = response["payload"]["conversations"][0]["messages"]
                        comments = [message for message in messages if message["text"] == "Original forward comment"]
                        if without_comment:
                            assert not comments
                            copies = no_comment_copies(messages, baseline, canonical)
                        else:
                            assert len(comments) == 1 and comments[0]["formatting"] == {
                                "spans": [{"offset": 0, "length": 8, "tags": "**"}], "blocks": []}
                            assert comments[0]["silent"] is getattr(args, "silent", False)
                            comment_position = messages.index(comments[0])
                            copies = [message for message in messages[comment_position + 1:]
                                      if message["sender_user_id"] == "u_alice"]
                        assert [message["message_id"] for message in copies] == canonical
                        expected_rows = [row for operation in expected_final for row in selected_rows if row["id"] in operation["ids"]]
                        assert len(copies) == len(expected_rows)
                        seen_groups = set()
                        offset = 0
                        for operation in expected_final:
                            count = len(operation["ids"])
                            members = copies[offset:offset + count]
                            group_ids = {member.get("grouped_id", "") for member in members}
                            if operation["kind"] == "group":
                                assert len(group_ids) == 1 and "" not in group_ids and not group_ids & seen_groups
                                seen_groups.update(group_ids)
                            else:
                                assert group_ids == {""}
                            offset += count
                        for message, source_row in zip(copies, expected_rows):
                            assert message["silent"] is getattr(args, "silent", False)
                            if source_row.get("poll"):
                                assert message["poll"]["multiple_choice"] == source_row["poll_data"]["multiple_choice"]
                                assert message["poll"]["quiz"] == source_row["poll_data"]["quiz"]
                                assert message["poll"]["revoting"] == source_row["poll_data"]["revoting"]
                                for field in ("description", "public_votes", "shuffle_options", "close_at_ms"):
                                    assert message["poll"][field] == source_row["poll_data"][field], field
                                first_poll = next(row for row in expected_rows if row.get("poll"))
                                appended = (open_answers and source_row["id"] == first_poll["id"]
                                            and ((folder / "album-poll-original-appended.png").is_file()
                                                 or getattr(args, "append_poll_on_loss", False))
                                            and not expire_on_loss)
                                expected_options = ["A", "B", "C"] if appended else ["A", "B"]
                                assert [option["text"] for option in message["poll"]["options"]] == expected_options
                                assert message["poll"]["can_close"] is False
                                assert message["poll"]["can_add_option"] is False
                                for field in ("attachment_id", "filename", "mime_type", "size_bytes"):
                                    assert message[field] == source_row[field], field
                                for photo_id, photo_bytes in (
                                    (source_row["attachment_id"], PHOTOS[0][1]),
                                    (source_row["feedback_photo_id"], PHOTOS[1][1]),
                                ):
                                    if not photo_id:
                                        continue
                                    fetched = recipient.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                        {"attachment_id": photo_id})
                                    hidden_feedback = (photo_id == source_row["feedback_photo_id"]
                                        and not message["poll"]["explanation_photo_id"])
                                    if hidden_feedback:
                                        assert fetched["type"] == "error"
                                        assert fetched["payload"]["code"] == "attachment_access_denied"
                                    else:
                                        assert fetched["type"] == "attachment_fetch_response"
                                        assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == photo_bytes
                            if source_row.get("contact"):
                                assert message["contact_card"] == source_row["contact_card"]
                                assert not message.get("attachment_id")
                            hide_caption = options == 2 and source_row.get("attachment", source_row["photo"])
                            assert message["text"] == ("" if hide_caption else source_row["text"])
                            formatting = source_row["formatting"]
                            if formatting and not (formatting["spans"] or formatting["blocks"]):
                                formatting = None
                            assert message.get("formatting") == (None if hide_caption else formatting)
                            if options:
                                assert not any(message.get(name) for name in ("forwarded_from_conversation_id",
                                    "forwarded_from_message_id", "forwarded_from_sender_user_id", "forwarded_from_name"))
                            else:
                                assert message["forwarded_from_message_id"] == source_row["id"]
                            if source_row["photo"] or source_row.get("file"):
                                fetched = recipient.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": message["attachment_id"]})
                                assert fetched["type"] == "attachment_fetch_response", fetched
                                expected_bytes = (files[source_row["file_index"]][2] if source_row.get("file")
                                                  else PHOTOS[source_row["photo_index"]][1])
                                assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == expected_bytes
                                if source_row.get("file"):
                                    assert message.get("document_media") == source_row["document_media"]
                                    for name in ("filename", "mime_type", "size_bytes"):
                                        assert message[name] == source_row[name]
                                        assert fetched["payload"][name] == source_row[name]
                if originals:
                    state = ServerApplication(db_file=str(database))
                    for original, operation in zip(originals, expected):
                        receipt = state.state.message_send_receipts[("u_alice", original["request_id"])]
                        assert len(receipt.message_ids) == len(operation["ids"]) if operation["kind"] == "group" else bool(receipt.message_id) and not receipt.message_ids
                records[-1].update(recipient_original_bytes_and_order=True, newer_input_preserved=True)
            records[-1]["qt_versions"] = versions
            if audio_lifetime:
                records[-1]["windows_audio_lifetime"] = audio_lifetime
            if config["entry"] in {"stash", "batch"}:
                assert len(all_observed["preserved_stash_drafts"]) == len(all_observed["requests"])
            if config["entry"] == "stash":
                records[-1].update(stash=True, stale_stash_menu=stale_stash_menu,
                                   recipient_cloud_draft_preserved_per_dispatch=True)
            if config["entry"] == "batch":
                records[-1].update(recipient_batch=True, batch_targets=batch_audits,
                    stale_quiet_menu=getattr(args, "batch_stale_quiet_menu", False),
                    original_target_cloud_drafts_preserved=True,
                    recipient_cloud_draft_preserved_per_dispatch=True)
            if without_comment:
                records[-1].update(without_comment=True, native_text_requests=0,
                                   baseline_target_ids=list(baseline), no_extra_target_rows=True)
            if decoder:
                records[-1]["actual_source_decoder_checked"] = True
                records[-1]["actual_target_decoder_checked"] = (folder / ("album-" + decoder + "-target.png")).is_file()
            (evidence / "completed.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
            print("[ok] native original scalar/group references", case, config["count"], flush=True)
    assert inputs == {n: sha(ROOT / n) for n in sources} and sha(binary) == digest
    return {"passed": True, "cases": records, "source_sha256": inputs, "binary_sha256": digest,
        "without_comment": without_comment,
        "validation_type": "real-product-path native/Core/SDK/authenticated durable Python/recipient order/bytes",
        "fixtures": "Owned PNG/text, initial target IDs, indexed committed reply loss, held original dispatch and owned cache failure",
        "whole_stage_accepted": False, "other_platforms_accepted": False}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--platform", choices=("offscreen", "windows"), default="offscreen")
    parser.add_argument("--case", action="append", choices=tuple(CASES))
    parser.add_argument("--poll-configuration", choices=POLL_CONFIGURATIONS)
    parser.add_argument("--poll-option-photos", action="store_true")
    parser.add_argument("--poll-question-photo", action="store_true")
    parser.add_argument("--poll-feedback-photo", action="store_true")
    parser.add_argument("--expire-poll-on-loss", action="store_true")
    parser.add_argument("--append-poll-on-loss", action="store_true")
    parser.add_argument("--silent", action="store_true")
    parser.add_argument("--scheduled", action="store_true")
    parser.add_argument("--media-shape", choices=("mixed", "videos"))
    parser.add_argument("--schedule-control", choices=("normal", "lost-ack", "old-capability", "cache",
        "stale", "cancel", "comment", "group"), default="normal")
    parser.add_argument("--without-comment", action="store_true")
    parser.add_argument("--recipient-batch", action="store_true")
    parser.add_argument("--batch-stale-quiet-menu", action="store_true")
    parser.add_argument("--stash", action="store_true")
    parser.add_argument("--stale-stash-menu", action="store_true")
    parser.add_argument("--without-silent-album-capability", action="store_true")
    args = parser.parse_args()
    if args.media_shape and (not args.scheduled or not args.case
            or any(case not in {"normal", "large"} for case in args.case)):
        parser.error("--media-shape requires explicit single-group scheduled normal/large cases")
    if args.schedule_control != "normal" and not args.scheduled:
        parser.error("--schedule-control requires --scheduled")
    if args.scheduled:
        allowed = {"normal", "mixed", "three"} if args.schedule_control == "group" else {
            "normal", "large", "scalar-text", "scalar-direct-photo", "scalar-photo"}
        if not args.case or any(case not in allowed for case in args.case):
            parser.error("--scheduled requires explicit bounded scalar or single-group cases")
        if args.stash or args.recipient_batch or args.stale_stash_menu or args.batch_stale_quiet_menu \
                or args.without_silent_album_capability or args.poll_configuration \
                or args.poll_option_photos or args.poll_question_photo or args.poll_feedback_photo \
                or args.expire_poll_on_loss or args.append_poll_on_loss:
            parser.error("--scheduled covers only the ordinary scalar composer and declared schedule controls")
        if args.without_comment == (args.schedule_control == "comment"):
            parser.error("--scheduled requires --without-comment except for the explicit comment refusal")
        report = verify_scheduled_native(args)
        (args.evidence_dir / "verification.json").write_bytes(json.dumps(report, indent=2).encode("utf-8"))
        return
    if args.recipient_batch and (args.stash or args.stale_stash_menu or not args.case
            or any(case not in RECIPIENT_BATCH_CASES for case in args.case)):
        parser.error("--recipient-batch requires explicit bounded normal/large/mixed/scalar/cache cases without stash")
    if args.batch_stale_quiet_menu and (not args.recipient_batch or args.silent or not args.case
            or any(case not in {"normal", "mixed", "scalar-text", "scalar-direct-photo"} for case in args.case)):
        parser.error("--batch-stale-quiet-menu requires an explicit ordinary recipient batch with captured audible mode")
    if args.stash:
        unsupported = [case for case in (args.case or CASES) if case not in STASH_CASES]
        if unsupported:
            parser.error("--stash covers only explicit ordinary reference cases: " + ", ".join(unsupported))
    if args.stale_stash_menu and (not args.stash or not args.silent or not args.case
            or any(case not in {"normal", "mixed", "scalar-text", "scalar-direct-photo"} for case in args.case)):
        parser.error("--stale-stash-menu requires --stash --silent and an explicit simple reference case")
    if args.without_comment:
        unsupported = [case for case in (args.case or CASES) if case not in NO_COMMENT_CASES]
        if unsupported:
            parser.error("--without-comment covers only explicit ordinary base cases; "
                         "comment-loss, cancellation and other shapes are unverified: "
                         + ", ".join(unsupported))
    report = verify(args)
    (args.evidence_dir / "verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
