"""Scoped Bot animation reads through real TCP, durable state and the Qt-free SDK."""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
import hashlib
import json
import multiprocessing
import os
import re
from pathlib import Path
import struct
import subprocess
import sys
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_attachment_send_once import complete, prepare
from scripts.validate_business_bot_chats import CHAT, connect, get, update
from scripts.validate_business_bot_execution import (
    child_service, connections, events, fixture, incoming, reply_intent,
)
from scripts.validate_business_bot_files import document_expectation, file_events as existing_file_events
from scripts.validate_business_bot_voice import voice_events as existing_voice_events
from scripts.validate_business_bot_media import (
    media_state, owner_photo_bytes as owner_attachment_bytes, photo_events,
    photo_intent as attachment_intent,
)
from scripts.validate_business_bot_music import music_events as existing_music_events, pcm_music_bytes
from scripts.validate_business_bot_video import video_events as existing_video_events, video_bytes
from scripts.validate_business_bot_video_note import video_note_bytes, video_note_events as existing_round_events
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_business_bot_photo import photo_png
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_sticker_library import WEBP, DOCUMENT as STICKER_DOCUMENT
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.business_bot_runtime import prune_bot_runtime
from server.server.protocol import MessageType

ANIMATION_EVENTS = MessageType.BUSINESS_BOT_ANIMATION_EVENTS_REQUEST
ANIMATION_CHUNK = MessageType.BUSINESS_BOT_ANIMATION_CHUNK_REQUEST


def animation_fixture() -> tuple[bytes, dict]:
    """Existing synthetic silent GIFV header fixture, independently decoded in evidence."""
    path = ROOT / "client/src/app_desktop/tests/fixtures/animation_mp4.h"
    content = base64.b64decode("".join(re.findall(r'"([A-Za-z0-9+/=]+)"', path.read_text())))
    assert hashlib.sha256(content).hexdigest() == "5c3f46935286000998f512e18521f6b2dcfccb0ab15cf6fe4f852f540f778988"
    return content, {"width": 64, "height": 48, "duration_ms": 1000, "frames": 4}


def animation_bytes(*, padded: bool = False) -> bytes:
    content, _ = animation_fixture()
    # Explicit ISO-BMFF free box exercises ranges without changing decoded content.
    return content + struct.pack(">I4s", 65536 + 8, b"free") + bytes(65536) if padded else content


def animation_events(bot: Peer, connection: dict, after: int = 0, limit: int = 30) -> dict:
    return payload(bot.request(ANIMATION_EVENTS, {
        "owner_user_id": "u_alice", "connection_id": connection["connection_id"],
        "after_event_id": after, "limit": limit,
    }), "business_bot_animation_events_response")


def animation_bytes_from_bot(bot: Peer, connection: dict, message: dict, limit: int = 65536) -> bytes:
    result = b""
    while True:
        chunk = payload(bot.request(ANIMATION_CHUNK, attachment_intent(connection, message, len(result), limit)),
                        "business_bot_animation_chunk_response")
        assert len(chunk) == 11 and chunk["conversation_id"] == CHAT
        assert chunk["owner_user_id"] == "u_alice" and chunk["message_id"] == message["message_id"]
        attachment = chunk["animation"]
        assert set(attachment) == {"attachment_id", "filename", "mime_type", "size_bytes",
                                   "document_media", "offset_bytes", "complete", "content_b64"}
        assert attachment["document_media"] == message.get("document_media")
        part = base64.b64decode(attachment["content_b64"], validate=True)
        assert attachment["offset_bytes"] == len(result) and len(part) <= limit
        result += part
        assert attachment["complete"] == (len(result) == attachment["size_bytes"])
        if attachment["complete"]:
            return result
        assert part


def sdk_animation(binary: Path | None, endpoint: tuple, directory: Path, connection: dict,
             message: dict, reference: Path, name: str, **extra) -> None:
    sdk_run(binary, endpoint, directory, {
        "mode": "animation-download", **attachment_intent(connection, message), "peer_user_id": "u_bob",
        "filename": message["filename"], "mime_type": message["mime_type"].split(";", 1)[0].strip().lower(),
        "expected_attachment_file": str(reference), **document_expectation(message), **extra,
    }, name)


def check_sdk_shapes(app: ServerApplication, endpoint: tuple, directory: Path, binary: Path | None,
                     connection: dict, message: dict, reference: Path) -> dict:
    if binary is None:
        return {"exercised": False}
    original = app.dispatch
    chunks = [("root", key, value) for key, value in (
        ("bot_user_id", "u_bob"), ("owner_user_id", "u_bob"), ("connection_id", "old"),
        ("configuration_revision", 0), ("configuration_revision", True), ("pause_revision", 99),
        ("execution_permissions", 0), ("execution_permissions", 512), ("execution_permissions", True),
        ("conversation_id", "conv_saved_alice"), ("peer_user_id", "u_alice"),
        ("message_id", "foreign"), ("animation", None), ("private_login", "not-permitted"))]
    chunks += [("animation", key, value) for key, value in (
        ("attachment_id", "foreign"), ("filename", None), ("filename", "bad\nname"),
        ("filename", ""), ("mime_type", "image/png"),
        ("size_bytes", 0), ("size_bytes", True), ("size_bytes", 64 * 1024 * 1024 + 1),
        ("offset_bytes", 1), ("complete", 1), ("content_b64", "!"), ("uploader_user_id", "private"),
        ("document_media", []), ("document_media", {"kind": "animation"}))]
    chunks += [("animation", "document_media", document) for document in (
        {"kind": "voice", "width": 0, "height": 0, "duration_ms": 0},
        {"kind": "file", "width": 0, "height": 0, "duration_ms": 0},
        {"kind": "regular", "width": 64, "height": 64, "duration_ms": 1000},
        {"kind": "sticker", "width": 64, "height": 64, "duration_ms": 1000},
        {"kind": "music", "width": 0, "height": 0, "duration_ms": 1000},
        {"kind": "animation", "width": -1, "height": -1, "duration_ms": 0},
        {"kind": "animation", "width": 0, "height": 0, "duration_ms": True},
        {"kind": "animation", "width": 0, "height": 0, "duration_ms": -1},
        {"kind": "animation", "width": 0, "height": 0, "duration_ms": 9007199254740992},
        {"kind": "animation", "width": True, "height": 0, "duration_ms": 0},
        {"kind": "animation", "width": 1, "height": 0, "duration_ms": 0},
        {"kind": "animation", "width": 8193, "height": 8193, "duration_ms": 0},
    )]
    chunks += [("envelope", key, value) for key, value in (
        ("actor_user_id", "u_bob"), ("session_id", "foreign"), ("type", "attachment_fetch_chunk_response"))]
    chunks += [("missing-animation", key, None) for key in (
        "attachment_id", "filename", "mime_type", "size_bytes", "document_media",
        "offset_bytes", "complete", "content_b64")]
    event_cases = [("root", "next_event_id", 0), ("root", "events", None),
                   ("root", "private_profile", {}), ("event-message", "animation", None),
                   ("event-message", "text", None), ("event-message", "text", "x" * 4097),
                   ("event-message", "sender_user_id", "u_studio"),
                   ("late-event-message", "animation", None),
                   ("envelope", "type", "business_bot_events_response")]
    flags = [("root", "animation_access_available", None), ("root", "animation_access_available", 1),
             ("root", "animation_access_pending", True), ("root", "animation_access_pending", []),
             ("missing-root", "animation_access_available", None),
             ("missing-root", "animation_access_pending", None)]
    for mode, route, cases in (("animation-chunk", ANIMATION_CHUNK, chunks),
                               ("animation-events", ANIMATION_EVENTS, event_cases),
                               ("animation-settings", MessageType.BUSINESS_BOTS_GET_REQUEST, flags)):
        for index, (scope, key, value) in enumerate(cases):
            witnessed = []

            def dispatch(request, **kwargs):
                response = original(request, **kwargs)
                if request.get("type") == route.value:
                    assert response["type"] != "error"
                    response = deepcopy(response)
                    body = response["payload"]
                    target = response if scope == "envelope" else body
                    if scope in ("animation", "missing-animation"):
                        target = body["animation"]
                    if scope == "event-message":
                        target = body["events"][0]["message"]
                    if scope == "late-event-message":
                        first = deepcopy(body["events"][0])
                        second = deepcopy(first)
                        first["event_id"] = 1
                        second["event_id"] = 2
                        body["events"] = [first, second]
                        target = second["message"]
                    if scope.startswith("missing-"):
                        del target[key]
                    else:
                        target[key] = value
                    witnessed.append(True)
                return response

            before = media_state(app)
            with patch.object(app, "dispatch", dispatch):
                if mode == "animation-chunk":
                    sdk_animation(binary, endpoint, directory, connection, message, reference,
                             f"malformed-{mode}-{index}", mode=mode, expected_error="bad_response")
                else:
                    sdk_run(binary, endpoint, directory, {
                        "mode": mode, "username": "alice" if mode == "animation-settings" else "studio",
                        "owner_user_id": "u_alice",
                        "connection_id": connection["connection_id"], "expected_error": "bad_response",
                    }, f"malformed-{mode}-{index}")
            assert witnessed == [True] and media_state(app) == before
    return {"exercised": True, "chunks": len(chunks), "events": len(event_cases), "flags": len(flags)}


def restart(options: dict, registrations: tuple, message: dict, expected: bytes) -> dict:
    context = multiprocessing.get_context("spawn")
    ready, release = context.Queue(), context.Event()
    process = context.Process(target=child_service, args=(options, registrations, ready, release))
    process.start()
    try:
        started = ready.get(timeout=20)
        assert started["pid"] == process.pid != os.getpid()
        with Peer(started["endpoint"]) as bot:
            bot.login("studio")
            connection = connections(bot)["connections"][0]
            page = animation_events(bot, connection)
            assert [item["message"]["message_id"] for item in page["events"]] == [message["message_id"]]
            assert page["events"][0]["message"]["animation"]["document_media"] == message["document_media"]
            assert animation_bytes_from_bot(bot, connection, message, 4096) == expected
        return {"child_pid": process.pid, "parent_pid": os.getpid(), "events_attributes_bytes": True}
    finally:
        release.set()
        process.join(10)
        assert not process.is_alive() and process.exitcode == 0


def check_store(label: str, directory: Path, binary: Path | None, legacy_sdk: Path | None) -> dict:
    directory.mkdir()
    options = {"attachment_dir": str(directory / "blobs")}
    if label != "memory":
        options["state_file" if label == "json" else "db_file"] = str(
            directory / ("state.json" if label == "json" else "state.sqlite3"))
    app, registrations, identities = fixture(options)
    app.state.conversations[CHAT].messages.clear()
    large = animation_bytes(padded=True)
    short_animation = animation_bytes()
    reference = directory / "canonical-large.bin"
    reference.write_bytes(large)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as peer:
        owner.login("alice")
        bot.login("studio")
        peer.login("bob")
        configured = connect(owner, identities["studio"], permissions=1)
        assert configured["animation_access_available"] and not configured["animation_access_pending"]
        connection = connections(bot)["connections"][0]
        text = incoming(peer, "Actual interleaved text")
        picture = upload_document(peer, conversation_id=CHAT, filename="control.png", mime_type="image/png",
                                  contents=photo_png(), caption="Preserved photo control")
        file_control = upload_document(peer, conversation_id=CHAT, filename="ordinary-control.txt",
                                       mime_type="text/plain", contents=b"Existing file control")
        control_audio = pcm_music_bytes(1000)
        voice_control = upload_document(peer, conversation_id=CHAT, filename="voice-message.wav",
                                        mime_type="audio/wav", contents=control_audio, document={
                                            "kind": "voice", "width": 0, "height": 0, "duration_ms": 1000})
        voice_reference = directory / "existing-voice.wav"
        voice_reference.write_bytes(owner_attachment_bytes(owner, voice_control["attachment_id"]))
        music_control = upload_document(peer, conversation_id=CHAT, filename="ordinary-music.wav",
                                        mime_type="audio/wav", contents=control_audio)
        music_reference = directory / "existing-music.wav"
        music_reference.write_bytes(owner_attachment_bytes(owner, music_control["attachment_id"]))
        animation = upload_document(peer, conversation_id=CHAT, filename="video-message.mp4",
                               mime_type="video/mp4", contents=large, request_id="animation-large", document={"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000})
        assert owner_attachment_bytes(owner, animation["attachment_id"]) == reference.read_bytes()
        before = media_state(app)
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saved:
            page = animation_events(bot, connection, limit=1)
            assert len(page) == 10 and len(page["events"]) == 1
            message = page["events"][0]["message"]
            assert message["message_id"] == animation["message_id"] and len(message) == 7
            assert len(message["animation"]) == 5 and message["animation"]["document_media"] == {"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000}
            assert animation_bytes_from_bot(bot, connection, animation) == large
            eof = payload(bot.request(ANIMATION_CHUNK, attachment_intent(connection, animation, len(large))),
                          "business_bot_animation_chunk_response")["animation"]
            assert eof["complete"] and eof["content_b64"] == ""
            assert saved.call_count == 0 and media_state(app) == before
        assert [item["message"]["message_id"] for item in events(bot, connection)["events"]] == [text["message_id"]]
        assert [item["message"]["message_id"] for item in photo_events(bot, connection)["events"]] == [picture["message_id"]]
        assert not animation_events(bot, connection, page["next_event_id"])["events"]
        sdk_animation(binary, endpoint, directory, connection, animation, reference, "whole-file")
        sdk_animation(binary, endpoint, directory, connection, animation, reference, "eof",
                 mode="animation-chunk", offset_bytes=len(large))
        sdk_run(binary, endpoint, directory, {"mode": "animation-settings", "username": "alice",
            "expected_animation_available": 1, "expected_video_available": 1, "expected_music_available": 1, "expected_voice_available": 1, "expected_file_available": 1,
            "expected_photo_available": 1}, "capability")
        if legacy_sdk:
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "settings", "username": "alice",
                "expected_photo_available": 1}, "accepted326-settings")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "photo-events", "owner_user_id": "u_alice",
                "connection_id": connection["connection_id"], "expected_count": 1,
                "expected_text": picture["text"], **{key: picture[key] for key in (
                    "message_id", "attachment_id", "filename", "mime_type", "size_bytes")}},
                "accepted326-photo-events")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "file-settings", "username": "alice",
                "expected_file_available": 1, "expected_photo_available": 1}, "accepted326-file-settings")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "file-events", "owner_user_id": "u_alice",
                "connection_id": connection["connection_id"], "expected_count": 1,
                "expected_text": file_control["text"], **{key: file_control[key] for key in (
                    "message_id", "attachment_id", "filename", "mime_type", "size_bytes")}},
                "accepted326-file-events")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "voice-settings", "username": "alice",
                "expected_voice_available": 1, "expected_file_available": 1,
                "expected_photo_available": 1}, "accepted326-voice-settings")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "voice-events", "owner_user_id": "u_alice",
                "connection_id": connection["connection_id"], "expected_count": 1,
                "expected_text": voice_control["text"], **{key: voice_control[key] for key in (
                    "message_id", "attachment_id", "filename", "mime_type", "size_bytes")},
                **document_expectation(voice_control)}, "accepted326-voice-events")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "voice-download", **attachment_intent(connection, voice_control),
                "filename": voice_control["filename"], "mime_type": voice_control["mime_type"],
                "expected_attachment_file": str(voice_reference), **document_expectation(voice_control)},
                "accepted326-voice-download")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "music-settings", "username": "alice",
                "expected_music_available": 1, "expected_voice_available": 1,
                "expected_file_available": 1, "expected_photo_available": 1}, "accepted326-music-settings")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "music-events", "owner_user_id": "u_alice",
                "connection_id": connection["connection_id"], "expected_count": 1,
                "expected_text": music_control["text"], **{key: music_control[key] for key in (
                    "message_id", "attachment_id", "filename", "mime_type", "size_bytes")},
                **document_expectation(music_control)}, "accepted326-music-events")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "music-download", **attachment_intent(connection, music_control),
                "filename": music_control["filename"], "mime_type": music_control["mime_type"],
                "expected_attachment_file": str(music_reference), **document_expectation(music_control)},
                "accepted326-music-download")
        ordinary = upload_document(peer, conversation_id=CHAT, filename="ordinary-video.mp4",
                                   mime_type="video/mp4", contents=video_bytes())
        ordinary_reference = directory / "existing-video.mp4"
        ordinary_reference.write_bytes(owner_attachment_bytes(owner, ordinary["attachment_id"]))
        assert existing_video_events(bot, connection)["events"][0]["message"]["message_id"] == ordinary["message_id"]
        error(bot.request(ANIMATION_CHUNK, attachment_intent(connection, ordinary)), "conversation_permission_denied")
        if legacy_sdk:
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "video-settings", "username": "alice",
                "expected_video_available": 1, "expected_music_available": 1, "expected_voice_available": 1,
                "expected_file_available": 1, "expected_photo_available": 1}, "accepted326-video-settings")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "video-events", "owner_user_id": "u_alice",
                "connection_id": connection["connection_id"], "expected_count": 1,
                "expected_text": ordinary["text"], **{key: ordinary[key] for key in (
                    "message_id", "attachment_id", "filename", "mime_type", "size_bytes")},
                **document_expectation(ordinary)}, "accepted326-video-events")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "video-download", **attachment_intent(connection, ordinary),
                "filename": ordinary["filename"], "mime_type": ordinary["mime_type"],
                "expected_attachment_file": str(ordinary_reference), **document_expectation(ordinary)},
                "accepted326-video-download")
        round_control = upload_document(peer, conversation_id=CHAT, filename="round-control.mp4",
                                        mime_type="video/mp4", contents=video_note_bytes(), document={
                                            "kind": "video_note", "width": 64, "height": 64, "duration_ms": 1000})
        round_reference = directory / "existing-round.mp4"
        round_reference.write_bytes(owner_attachment_bytes(owner, round_control["attachment_id"]))
        assert existing_round_events(bot, connection)["events"][0]["message"]["message_id"] == round_control["message_id"]
        error(bot.request(ANIMATION_CHUNK, attachment_intent(connection, round_control)), "conversation_permission_denied")
        if legacy_sdk:
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "video-note-settings", "username": "alice",
                "expected_video_note_available": 1}, "accepted326-round-settings")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "video-note-events", "owner_user_id": "u_alice",
                "connection_id": connection["connection_id"], "expected_count": 1,
                "expected_text": round_control["text"], **{key: round_control[key] for key in (
                    "message_id", "attachment_id", "filename", "mime_type", "size_bytes")},
                **document_expectation(round_control)}, "accepted326-round-events")
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "video-note-download",
                **attachment_intent(connection, round_control), "filename": round_control["filename"],
                "mime_type": round_control["mime_type"], "expected_attachment_file": str(round_reference),
                **document_expectation(round_control)}, "accepted326-round-download")
        shapes = check_sdk_shapes(app, endpoint, directory, binary, connection, animation, reference)
        request = attachment_intent(connection, animation)
        for fields, code in (({"owner_user_id": "u_bob"}, "conversation_permission_denied"),
                             ({"connection_id": "old"}, "conversation_permission_denied"),
                             ({"attachment_id": "foreign"}, "conversation_permission_denied"),
                             ({"message_id": picture["message_id"]}, "conversation_permission_denied"),
                             ({"pause_revision": True}, "invalid_input_payload"),
                             ({"offset_bytes": True}, "invalid_input_payload"),
                             ({"limit_bytes": 65537}, "invalid_attachment_payload"),
                             ({"offset_bytes": len(large) + 1}, "invalid_attachment_payload")):
            error(bot.request(ANIMATION_CHUNK, {**request, **fields}), code)
        error(owner.request(ANIMATION_CHUNK, request), "conversation_permission_denied")
        error(bot.request(MessageType.BUSINESS_BOT_PHOTO_CHUNK_REQUEST, request), "conversation_permission_denied")
        error(bot.request(MessageType.BUSINESS_BOT_FILE_CHUNK_REQUEST, request), "conversation_permission_denied")
        error(bot.request(MessageType.BUSINESS_BOT_VOICE_CHUNK_REQUEST, request), "conversation_permission_denied")
        error(bot.request(MessageType.BUSINESS_BOT_MUSIC_CHUNK_REQUEST, request), "conversation_permission_denied")
        error(bot.request(MessageType.BUSINESS_BOT_VIDEO_CHUNK_REQUEST, request), "conversation_permission_denied")
        error(bot.request(MessageType.BUSINESS_BOT_VIDEO_NOTE_CHUNK_REQUEST, request), "conversation_permission_denied")
        error(bot.request(MessageType.ATTACHMENT_FETCH_REQUEST,
            {"attachment_id": animation["attachment_id"]}), "attachment_access_denied")
        error(bot.request(MessageType.BUSINESS_BOT_REPLY_REQUEST, reply_intent(connection)),
              "conversation_permission_denied")
        error(bot.request(MessageType.BUSINESS_BOT_MARK_READ_REQUEST, {
            "owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "pause_revision": connection["pause_revision"], "conversation_id": CHAT,
            "message_id": animation["message_id"],
        }), "conversation_permission_denied")
        positive_animation = [animation]
        gif = (ROOT / "scripts/fixtures/business-bot-animation.gif").read_bytes()
        for index, (filename, mime, contents, document) in enumerate((
                ("unknown.mp4", "video/mp4", short_animation,
                 {"kind": "animation", "width": 0, "height": 0, "duration_ms": 0}),
                ("video-message.mp4", "video/mp4", short_animation,
                 {"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000}),
                ("native.gif", "image/gif", gif, None),
                ("upper.gif", "IMAGE/GIF", gif, None),
                ("regular.gif", "image/gif", gif,
                 {"kind": "regular", "width": 0, "height": 0, "duration_ms": 0}),
                ("typed.gif", "image/gif", gif,
                 {"kind": "animation", "width": 16, "height": 8, "duration_ms": 200}))):
            attached = upload_document(peer, conversation_id=CHAT, filename=filename,
                                       mime_type=mime, contents=contents, document=document)
            assert attached.get("document_media") == document
            assert animation_bytes_from_bot(bot, connection, attached, 4096) == contents
            reference_path = directory / f"canonical-attributes-{index}.bin"
            reference_path.write_bytes(owner_attachment_bytes(owner, attached["attachment_id"]))
            sdk_animation(binary, endpoint, directory, connection, attached, reference_path, f"attributes-{index}")
            positive_animation.append(attached)
        from scripts.validate_gif_library import GIF
        static = upload_document(peer, conversation_id=CHAT, filename="compatible.gif",
                                 mime_type="image/gif", contents=GIF)
        assert animation_bytes_from_bot(bot, connection, static) == GIF
        static_reference = directory / "static-gif.bin"
        static_reference.write_bytes(GIF)
        sdk_animation(binary, endpoint, directory, connection, static, static_reference, "static-gif")
        positive_animation.append(static)
        for filename, mime, document in (
                ("ordinary.mp4", "video/mp4", None),
                ("video-message.mp4", "video/mp4", {"kind": "regular", "width": 64, "height": 48, "duration_ms": 1000}),
                ("explicit.gif", "image/gif", {"kind": "file", "width": 0, "height": 0, "duration_ms": 0})):
            excluded = upload_document(peer, conversation_id=CHAT, filename=filename,
                                       mime_type=mime, contents=gif if mime == "image/gif" else short_animation,
                                       document=document)
            error(bot.request(ANIMATION_CHUNK, attachment_intent(connection, excluded)),
                  "conversation_permission_denied")
        # Valid existing canonical Sticker and opaque legacy sticker-MIME fixtures.
        # No sticker decoding or library behavior is claimed by this read boundary.
        for filename, mime, contents, document in (
                ("sticker.webp", "image/webp", WEBP, STICKER_DOCUMENT),
                ("legacy-sticker.tgs", "application/x-tgsticker", b"Opaque legacy fixture", None),
                ("legacy-telegram.sticker", "application/x-telegram-sticker", b"Opaque legacy fixture", None)):
            excluded = upload_document(peer, conversation_id=CHAT, filename=filename,
                                       mime_type=mime, contents=contents, document=document)
            error(bot.request(ANIMATION_CHUNK, attachment_intent(connection, excluded)),
                  "conversation_permission_denied")
        for excluded in (voice_control, music_control, round_control):
            error(bot.request(ANIMATION_CHUNK, attachment_intent(connection, excluded)),
                  "conversation_permission_denied")
        assert [item["message"]["message_id"] for item in animation_events(bot, connection)["events"]] == [item["message_id"] for item in positive_animation]
        assert [item["message"]["message_id"] for item in existing_voice_events(bot, connection)["events"]] == [voice_control["message_id"]]
        assert [item["message"]["message_id"] for item in existing_music_events(bot, connection)["events"]] == [music_control["message_id"]]
        assert len(existing_file_events(bot, connection)["events"]) == 2
        queued = upload_document(peer, conversation_id=CHAT, filename="video-message.mp4", mime_type="video/mp4",
                                 contents=short_animation, options={
                                     "scheduled_at_ms": int(time.time() * 1000) + 3600_000}, document={"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000})
        assert queued["scheduled"] and len(animation_events(bot, connection)["events"]) == len(positive_animation)
        before = media_state(app)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned scheduled file fault")):
            error(peer.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
                {"conversation_id": CHAT, "message_id": queued["message_id"]}), "unknown")
        assert media_state(app) == before
        published = payload(peer.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
            {"conversation_id": CHAT, "message_id": queued["message_id"]}), "message_deliver")
        assert not published["scheduled"] and animation_bytes_from_bot(bot, connection, published) == short_animation
        count = len(app.state.account_features["u_alice"]["business_bot_runtime"]["events"])
        assert app.chat_service.release_due_scheduled(now_ms=queued["scheduled_at_ms"] + 1) == []
        assert len(app.state.account_features["u_alice"]["business_bot_runtime"]["events"]) == count
        key = "atomic-animation"
        upload = prepare(peer, key, contents=short_animation, filename="video-message.mp4",
                         mime_type="video/mp4", options={"document_media": {"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000}})
        before = media_state(app)
        blobs = set(Path(options["attachment_dir"]).glob("*.bin"))
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned file commit fault")):
            error(complete(peer, upload, key), "unknown")
        assert media_state(app) == before and set(Path(options["attachment_dir"]).glob("*.bin")) == blobs
        committed = upload_document(peer, conversation_id=CHAT, filename="video-message.mp4", mime_type="video/mp4",
                                    contents=short_animation, caption="Owned reliable animation", request_id=key, document={"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000})
        replay = upload_document(peer, conversation_id=CHAT, filename="video-message.mp4", mime_type="video/mp4",
                                 contents=short_animation, caption="Owned reliable animation", request_id=key, document={"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000})
        assert replay["replayed"] and replay["message_id"] == committed["message_id"]
        assert sum(item["message"]["message_id"] == committed["message_id"]
                   for item in animation_events(bot, connection)["events"]) == 1
        saved_conversation = open_chat(owner, owner.actor)["conversation_id"]
        private = upload_document(owner, conversation_id=saved_conversation, filename="video-message.mp4",
                                  mime_type="video/mp4", contents=short_animation, document={"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000})
        forwarded = payload(owner.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": saved_conversation, "source_message_id": private["message_id"],
            "target_conversation_id": CHAT,
        }), "message_deliver")
        assert animation_bytes_from_bot(bot, connection, forwarded) == short_animation
        payload(owner.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {"conversation_id": CHAT,
            "message_ids": [forwarded["message_id"]], "for_everyone": False, "request_id": "8" * 32}),
            "message_delete_batch_response")
        error(bot.request(ANIMATION_CHUNK, attachment_intent(connection, forwarded)), "conversation_permission_denied")
        assert owner_attachment_bytes(owner, private["attachment_id"]) == short_animation
        connect(owner, identities["studio"], permissions=3)
        connection = connections(bot)["connections"][0]
        policy = upload_document(peer, conversation_id=CHAT, filename="video-message.mp4", mime_type="video/mp4", contents=large, document={"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000})
        replied = payload(bot.request(MessageType.BUSINESS_BOT_REPLY_REQUEST,
            reply_intent(connection, reply_to_message_id=policy["message_id"])), "business_bot_reply_response")
        assert replied["message"]["reply_to_message_id"] == policy["message_id"]
        original = app.dispatch
        paused = []

        def pause_after_chunk(message, **kwargs):
            response = original(message, **kwargs)
            if message.get("type") == ANIMATION_CHUNK.value and not paused:
                paused.append(payload(update(owner, get(owner), "pause"), "business_bot_chat_response"))
            return response

        if binary:
            with patch.object(app, "dispatch", pause_after_chunk):
                sdk_animation(binary, endpoint, directory, connection, policy, reference, "pause-between-chunks",
                         expected_error="business_bots_conflict", expected_error_after_chunks=1)
            assert len(paused) == 1
        else:
            paused.append(payload(update(owner, get(owner), "pause"), "business_bot_chat_response"))
        connection = connections(bot)["connections"][0]
        assert not animation_events(bot, connection)["events"]
        error(bot.request(ANIMATION_CHUNK, attachment_intent(connection, policy)), "conversation_permission_denied")
        payload(update(owner, get(owner), "resume"), "business_bot_chat_response")
        connection = connections(bot)["connections"][0]
        assert animation_bytes_from_bot(bot, connection, policy) == large
        for blocker, target in ((owner, "u_bob"), (peer, "u_alice")):
            payload(blocker.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": target}), "block_user_ack")
            assert not animation_events(bot, connection)["events"]
            error(bot.request(ANIMATION_CHUNK, attachment_intent(connection, policy)), "conversation_permission_denied")
            payload(blocker.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": target}), "block_user_ack")
            assert animation_bytes_from_bot(bot, connection, policy) == large
        app.state.account_features["u_alice"]["premium"] = False
        error(bot.request(ANIMATION_CHUNK, attachment_intent(connection, policy)), "conversation_permission_denied")
        app.state.account_features["u_alice"]["premium"] = True
        registration = app.business_bots._registrations.pop(identities["studio"])
        error(bot.request(ANIMATION_CHUNK, attachment_intent(connection, policy)), "conversation_permission_denied")
        app.business_bots._registrations[identities["studio"]] = registration
        assert animation_bytes_from_bot(bot, connection, policy) == large
        excluded = payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
        assert not excluded["eligible"]
        error(bot.request(ANIMATION_CHUNK, attachment_intent(connection, policy)), "conversation_permission_denied")
        connect(owner, "")
        error(bot.request(ANIMATION_CHUNK, attachment_intent(connection, policy)), "conversation_permission_denied")
        connect(owner, identities["studio"], permissions=1)
        connection = connections(bot)["connections"][0]
        assert not animation_events(bot, connection)["events"]
        durable = upload_document(peer, conversation_id=CHAT, filename="durable-animation.mp4", mime_type="video/mp4",
                                  contents=short_animation, document={
                                      "kind": "animation", "width": 64, "height": 48, "duration_ms": 1000})
        assert animation_bytes_from_bot(bot, connection, durable) == short_animation
    restarted = restart(options, registrations, durable, short_animation) if label != "memory" else None
    return {"store": label, "large_animation_bytes": len(large), "sdk_shapes": shapes,
            "text_photo_file_voice_music_cursors_preserved": True, "nullable_zero_regular_dimensions_and_filename_precedence": True,
            "minimal_view1_reply_mark_read_denied": True, "reply2_can_reply_to_observed_animation": True,
            "reads_zero_saves": True,
            "scheduled_publish_rollback_no_duplicate": True, "atomic_send_once_event": True,
            "forward_reference_hidden_denial": True, "per_chunk_pause": binary is not None,
            "both_block_directions": True, "premium_source_recipient_revocation": True,
            "new_connection_no_history": True, "restart": restarted}


def check_legacy(directory: Path, binary: Path | None) -> dict:
    directory.mkdir()
    app, _, identities = fixture({})
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        for ceiling in (3, 7, 15, 31, 63, 127, 255, 511):
            connect(owner, "")
            connect(owner, identities["studio"], permissions=511)
            runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
            runtime["activation_permissions"] = ceiling
            runtime.pop("animation_access")
            before = media_state(app)
            with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saved:
                current = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
                assert current["animation_access_pending"] and not current["animation_access_available"]
                assert current["photo_access_available"] and current["file_access_available"] and current["voice_access_available"] and current["music_access_available"] and current["video_access_available"] and current["video_note_access_available"]
                same = connect(owner, identities["studio"], permissions=511)
                assert same["revision"] == current["revision"] and same["execution_permissions"] == ceiling
                assert saved.call_count == 0 and media_state(app) == before
            connection = connections(bot)["connections"][0]
            error(bot.request(ANIMATION_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
                                          "after_event_id": 0, "limit": 30}), "conversation_permission_denied")
            copied = deepcopy(app.state.account_features["u_alice"])
            prune_bot_runtime(copied, "unrelated", bot_id=identities["studio"], revision=current["revision"] + 1)
            assert copied["business_bot_runtime"]["animation_access"] is False
            assert all(copied["business_bot_runtime"][key] for key in ("photo_access", "file_access", "voice_access", "music_access", "video_access", "video_note_access"))
            sdk_run(binary, endpoint, directory, {"mode": "animation-settings", "username": "alice",
                "expected_animation_pending": 1, "expected_video_note_available": 1, "expected_video_available": 1, "expected_music_available": 1, "expected_voice_available": 1, "expected_file_available": 1,
                "expected_photo_available": 1}, "legacy-" + str(ceiling))
            changed = connect(owner, identities["studio"], permissions=1)
            assert changed["animation_access_available"] and not changed["animation_access_pending"]
        runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
        for invalid in (None, 0, 1, [], "true"):
            runtime["animation_access"] = invalid
            error(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}), "unknown")
        runtime["animation_access"] = True
    return {"ceilings": [3, 7, 15, 31, 63, 127, 255, 511], "no_get_noop_prune_upgrade": True,
            "photo_file_voice_music_video_consent_preserved": True, "genuine_change_activates": True, "invalid_types": 5}


def check_failed_consent(label: str, directory: Path) -> dict:
    directory.mkdir()
    options = {"state_file" if label == "json" else "db_file": str(
        directory / ("state.json" if label == "json" else "state.sqlite3")),
        "attachment_dir": str(directory / "blobs")}
    app, registrations, identities = fixture(options)
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        connect(owner, identities["studio"], permissions=1)
        app.state.account_features["u_alice"]["business_bot_runtime"].pop("animation_access")
        app.state.save_runtime_state()
        before = media_state(app)
        current = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned file consent fault")):
            error(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST, {
                "revision": current["revision"], "configuration": {
                    **current["configuration"], "permissions": 3,
                },
            }), "unknown")
        assert media_state(app) == before
        assert payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {})) == current
    restored = ServerApplication(**options, business_bot_registrations=registrations,
                                 business_bot_execution_enabled=True)
    assert restored.business_bots.get("u_alice")["animation_access_pending"]
    assert restored.business_bots.get("u_alice")["photo_access_available"]
    assert restored.business_bots.get("u_alice")["file_access_available"]
    assert restored.business_bots.get("u_alice")["voice_access_available"]
    assert restored.business_bots.get("u_alice")["music_access_available"]
    assert restored.business_bots.get("u_alice")["video_access_available"]
    return {"store": label, "failed_activation_rollback": True, "reload_still_pending": True}


def check_legacy_provider(directory: Path, binary: Path | None, source: Path | None) -> dict:
    if binary is None or source is None:
        return {"exercised": False}
    directory.mkdir()
    ready = directory / "ready.json"
    release = directory / "release"
    trace_file = directory / "trace.json"
    child = directory / "legacy_provider.py"
    child.write_text('''from pathlib import Path
import json
import sys
import time
sys.path.insert(0, sys.argv[1])
from scripts.validate_business_bot_execution import fixture
from scripts.validate_connection_resume import local_server
app, _, _ = fixture({})
original = app.dispatch
trace = []
def dispatch(message, **kwargs):
    trace.append(message.get("type"))
    return original(message, **kwargs)
app.dispatch = dispatch
directory = Path(sys.argv[2])
with local_server(app) as endpoint:
    temporary = directory / "ready.tmp"
    temporary.write_text(json.dumps(endpoint), encoding="utf-8")
    temporary.replace(directory / "ready.json")
    deadline = time.monotonic() + 60
    while not (directory / "release").exists():
        if time.monotonic() > deadline:
            raise TimeoutError("Owned legacy provider was not released")
        time.sleep(.01)
(directory / "trace.json").write_text(json.dumps(trace), encoding="utf-8")
''', encoding="utf-8")
    with (directory / "provider.log").open("wb") as log:
        process = subprocess.Popen([sys.executable, str(child), str(source.resolve()),
                                    str(directory.resolve())], stdout=log, stderr=subprocess.STDOUT,
                                   cwd=source)
        try:
            deadline = time.monotonic() + 20
            while not ready.exists() and time.monotonic() < deadline and process.poll() is None:
                time.sleep(.01)
            assert ready.exists(), "Owned legacy provider did not start"
            endpoint = tuple(json.loads(ready.read_text(encoding="utf-8")))
            with Peer(endpoint) as owner, Peer(endpoint) as bot:
                owner.login("alice")
                bot.login("studio")
                looked_up = payload(owner.request(MessageType.BUSINESS_BOTS_LOOKUP_REQUEST,
                    {"query": "studio"}), "business_bots_lookup_response")
                connect(owner, looked_up["bots"][0]["id"], permissions=1)
                current = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
                assert "animation_access_available" not in current and "animation_access_pending" not in current
                connection = connections(bot)["connections"][0]
                sdk_run(binary, endpoint, directory, {"mode": "animation-settings", "username": "alice", "expected_photo_available": 1, "expected_file_available": 1, "expected_voice_available": 1, "expected_music_available": 1, "expected_video_available": 1},
                        "old-provider-absent-flags")
                sdk_run(binary, endpoint, directory, {"mode": "animation-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_error": "unsupported_provider"},
                    "old-provider-animation-events")
                sdk_run(binary, endpoint, directory, {"mode": "animation-chunk",
                    **attachment_intent(connection, {"message_id": "3", "attachment_id": "a_file"}),
                    "expected_error": "unsupported_provider"}, "old-provider-animation-chunk")
        finally:
            release.write_text("release", encoding="utf-8")
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.terminate()
                process.wait(timeout=10)
                raise
        assert process.returncode == 0
    trace = json.loads(trace_file.read_text(encoding="utf-8"))
    assert trace.count(ANIMATION_EVENTS.value) == trace.count(ANIMATION_CHUNK.value) == 1
    assert not any(kind.startswith("attachment_fetch") for kind in trace)
    return {"exercised": True, "source": str(source.resolve()), "child_pid": process.pid,
            "absent_flags_false": True, "unknown_animation_routes_unsupported": True,
            "no_general_attachment_fallback": True}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--legacy-sdk-binary", type=Path)
    parser.add_argument("--legacy-provider-root", type=Path)
    args = parser.parse_args()
    directory = args.evidence_dir.resolve()
    directory.mkdir(parents=True, exist_ok=False)
    stores = [check_store(label, directory / label, args.sdk_binary, args.legacy_sdk_binary)
              for label in ("memory", "json", "sqlite")]
    proof = {"stores": stores, "legacy": check_legacy(directory / "legacy", args.sdk_binary),
             "failed_consent": [check_failed_consent(label, directory / ("failed-consent-" + label))
                                for label in ("json", "sqlite")],
             "legacy_provider": check_legacy_provider(directory / "legacy-provider", args.sdk_binary,
                                                     args.legacy_provider_root),
             "sdk_sha256": hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest() if args.sdk_binary else None,
             "legacy_sdk_sha256": hashlib.sha256(args.legacy_sdk_binary.read_bytes()).hexdigest() if args.legacy_sdk_binary else None,
             "boundary": "Real API/store/process paths with named registry/Premium/legacy/fault fixtures. SDK only exercised when supplied. Native, isolated candidate and full stages remain separate."}
    (directory / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
    print("[ok] actual Bot animation API/stores/processes" + (" and Core SDK" if args.sdk_binary else "; Core unverified"))



if __name__ == "__main__":
    main()
