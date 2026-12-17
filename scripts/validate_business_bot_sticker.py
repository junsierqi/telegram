"""Verify canonical sticker reads over TCP, durable stores and the Qt-free SDK."""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import struct
import subprocess
import sys
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_chats import CHAT, connect, get, update
from scripts.validate_attachment_send_once import complete, prepare
from scripts.validate_direct_conversations import open_chat
from scripts.validate_business_bot_execution import child_service, connections, fixture, incoming
from scripts.validate_business_bot_files import document_expectation
from scripts.validate_business_bot_media import media_state, photo_intent as attachment_intent
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_sticker_library import DOCUMENT
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.business_bot_runtime import prune_bot_runtime
from server.server.protocol import MessageType

STICKER_EVENTS = MessageType.BUSINESS_BOT_STICKER_EVENTS_REQUEST
STICKER_CHUNK = MessageType.BUSINESS_BOT_STICKER_CHUNK_REQUEST
OLD_MARKERS = ("photo", "file", "voice", "music", "video", "video_note", "animation")


def sticker_fixture(format: str = "webp", *, padded: bool = False) -> tuple[bytes, dict, str]:
    names = {"webp": "square.webp", "tgs": "moving_square.tgs", "webm": "transparent.webm"}
    content = (ROOT / "client/src/animation/tests/fixtures" / names[format]).read_bytes()
    if padded:
        assert format == "webp"
        content += struct.pack("<4sI", b"JUNK", 65536) + bytes(65536)
        content = content[:4] + struct.pack("<I", len(content) - 8) + content[8:]
    document = deepcopy(DOCUMENT)
    document["duration_ms"] = 0 if format == "webp" else 1000
    document["sticker"]["format"] = format
    mime = {"webp": "image/webp", "tgs": "application/x-tgsticker", "webm": "video/webm"}[format]
    return content, document, mime


def sticker_expectation(message: dict) -> dict:
    sticker = message["document_media"]["sticker"]
    return {**document_expectation(message), **{
        "sticker_" + key: int(value) if type(value) is bool else value
        for key, value in sticker.items()}}


def sticker_events(bot: Peer, connection: dict, after: int = 0, limit: int = 30) -> dict:
    return payload(bot.request(STICKER_EVENTS, {
        "owner_user_id": "u_alice", "connection_id": connection["connection_id"],
        "after_event_id": after, "limit": limit,
    }), "business_bot_sticker_events_response")


def sticker_bytes(bot: Peer, connection: dict, message: dict, limit: int = 65536) -> bytes:
    result = b""
    while True:
        body = payload(bot.request(STICKER_CHUNK, attachment_intent(connection, message, len(result), limit)),
                       "business_bot_sticker_chunk_response")
        assert len(body) == 11 and body["conversation_id"] == CHAT
        assert body["owner_user_id"] == "u_alice" and body["message_id"] == message["message_id"]
        chunk = body["sticker"]
        assert set(chunk) == {"attachment_id", "filename", "mime_type", "size_bytes", "document_media",
                              "offset_bytes", "complete", "content_b64"}
        assert chunk["document_media"] == message["document_media"]
        part = base64.b64decode(chunk["content_b64"], validate=True)
        assert chunk["offset_bytes"] == len(result) and len(part) <= limit
        result += part
        assert chunk["complete"] == (len(result) == chunk["size_bytes"])
        if chunk["complete"]:
            return result
        assert part


def sdk_sticker(binary: Path | None, endpoint: tuple, directory: Path, connection: dict,
                message: dict, reference: Path, name: str, **extra) -> None:
    sdk_run(binary, endpoint, directory, {
        "mode": "sticker-download", **attachment_intent(connection, message), "peer_user_id": "u_bob",
        "filename": message["filename"], "mime_type": message["mime_type"],
        "expected_attachment_file": str(reference), **sticker_expectation(message), **extra,
    }, name)


def check_sdk_shapes(app: ServerApplication, endpoint: tuple, directory: Path, binary: Path | None,
                     connection: dict, message: dict, reference: Path) -> dict:
    if binary is None:
        return {"exercised": False}
    document = message["document_media"]
    bad_documents = [None, [], {"kind": "sticker"}]
    for key in document:
        value = deepcopy(document)
        del value[key]
        bad_documents.append(value)
    for key, values in {
        "format": (None, "gif", "webm"), "set_kind": (None, "unknown"),
        "alt": (None, "x" * 4097, "🙂" * 1025, "a\0b", "\ud800"),
        "set_id": (None, "x" * 513, "a\0b"), "premium": (None, 1), "text_color": (None, 1, True),
    }.items():
        for invalid in values:
            value = deepcopy(document)
            value["sticker"][key] = invalid
            bad_documents.append(value)
    for key in document["sticker"]:
        value = deepcopy(document)
        del value["sticker"][key]
        bad_documents.append(value)
    for key, invalid in (("width", 0), ("width", True), ("height", -1), ("width", 6553601),
                         ("duration_ms", True), ("duration_ms", -1), ("kind", "regular"), ("extra", 0)):
        value = deepcopy(document)
        value[key] = invalid
        bad_documents.append(value)
    extra = deepcopy(document)
    extra["sticker"]["extra"] = True
    bad_documents.append(extra)
    cases = [("sticker", "document_media", value) for value in bad_documents]
    cases += [("root", key, value) for key, value in (
        ("bot_user_id", "u_bob"), ("owner_user_id", "u_bob"), ("connection_id", "old"),
        ("pause_revision", 99), ("conversation_id", "foreign"), ("message_id", "foreign"),
        ("execution_permissions", 0), ("execution_permissions", True), ("extra", 0))]
    cases += [("sticker", key, value) for key, value in (
        ("attachment_id", "foreign"), ("filename", "bad\nname"), ("mime_type", "image/png"),
        ("size_bytes", True), ("offset_bytes", 1), ("content_b64", "!"), ("complete", 1))]
    event_cases = [("late-event", "sticker", None), ("event", "sticker", None),
                   ("event", "sender_user_id", "u_studio"), ("event", "text", "x" * 4097)]
    flags = [("root", key, value) for key, value in (
        ("sticker_access_available", None), ("sticker_access_available", 1),
        ("sticker_access_pending", True), ("sticker_access_pending", []))]
    flags += [("missing", key, None) for key in ("sticker_access_available", "sticker_access_pending")]
    original = app.dispatch
    encode_json = json.dumps
    for mode, route, mutations in (("sticker-chunk", STICKER_CHUNK, cases),
                                    ("sticker-events", STICKER_EVENTS, event_cases),
                                    ("sticker-settings", MessageType.BUSINESS_BOTS_GET_REQUEST, flags)):
        for index, (scope, key, value) in enumerate(mutations):
            witnessed = []

            def dispatch(request, **kwargs):
                response = original(request, **kwargs)
                if request.get("type") == route.value:
                    assert response["type"] != "error"
                    response = deepcopy(response)
                    body = response["payload"]
                    target = body
                    if scope == "sticker":
                        target = body["sticker"]
                    elif scope in ("event", "late-event"):
                        if scope == "late-event":
                            first = deepcopy(body["events"][0])
                            second = deepcopy(first)
                            first["event_id"], second["event_id"] = 1, 2
                            body["events"] = [first, second]
                            target = second["message"]
                        else:
                            target = body["events"][0]["message"]
                    if scope == "missing":
                        del target[key]
                    else:
                        target[key] = value
                    witnessed.append(True)
                return response

            before = media_state(app)
            # Escaped unpaired surrogates must reach the client JSON decoder instead
            # of failing the fixture server's UTF-8 encoder before transmission.
            with patch.object(app, "dispatch", dispatch), patch(
                "server.server.control_plane.json.dumps",
                side_effect=lambda *args, **kwargs: encode_json(*args, **{**kwargs, "ensure_ascii": True}),
            ):
                if mode == "sticker-chunk":
                    sdk_sticker(binary, endpoint, directory, connection, message, reference,
                                f"malformed-chunk-{index}", mode=mode, expected_error="bad_response")
                else:
                    sdk_run(binary, endpoint, directory, {"mode": mode, "username": "alice" if mode.endswith("settings") else "studio",
                        "owner_user_id": "u_alice", "connection_id": connection["connection_id"],
                        "expected_error": "bad_response"}, f"malformed-{mode}-{index}")
            assert witnessed and media_state(app) == before
    return {"exercised": True, "chunks": len(cases), "events": len(event_cases), "flags": len(flags)}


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
            rows = sticker_events(bot, connection)["events"]
            assert [row["message"]["message_id"] for row in rows] == [message["message_id"]]
            assert rows[0]["message"]["sticker"]["document_media"] == message["document_media"]
            assert sticker_bytes(bot, connection, message, 4096) == expected
        return {"child_pid": process.pid, "parent_pid": os.getpid(), "exact_metadata_bytes": True}
    finally:
        release.set()
        process.join(10)
        assert not process.is_alive() and process.exitcode == 0


def check_store(label: str, directory: Path, binary: Path | None, legacy_sdk: Path | None) -> dict:
    directory.mkdir()
    options = {"attachment_dir": str(directory / "blobs")}
    if label != "memory":
        options["state_file" if label == "json" else "db_file"] = str(directory / ("state.json" if label == "json" else "state.sqlite3"))
    app, registrations, identities = fixture(options)
    app.state.conversations[CHAT].messages.clear()
    source, document, mime = sticker_fixture(padded=True)
    reference = directory / "canonical-large.webp"
    reference.write_bytes(source)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as peer:
        owner.login("alice")
        bot.login("studio")
        peer.login("bob")
        configured = connect(owner, identities["studio"], permissions=1)
        assert configured["sticker_access_available"] and not configured["sticker_access_pending"]
        connection = connections(bot)["connections"][0]
        incoming(peer, "Interleaved text is not a sticker")
        message = upload_document(peer, conversation_id=CHAT, filename="canonical.webp", mime_type=mime,
                                  contents=source, document=document, caption="Canonical sticker metadata")
        fetched = payload(owner.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                        {"attachment_id": message["attachment_id"]}), "attachment_fetch_response")
        assert base64.b64decode(fetched["content_b64"]) == source
        before = media_state(app)
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saved:
            rows = sticker_events(bot, connection)["events"]
            assert len(rows) == 1 and rows[0]["message"]["message_id"] == message["message_id"]
            assert rows[0]["message"]["sticker"]["document_media"] == document
            assert sticker_bytes(bot, connection, message) == source
            assert saved.call_count == 0 and media_state(app) == before
        sdk_sticker(binary, endpoint, directory, connection, message, reference, "whole-file")
        sdk_sticker(binary, endpoint, directory, connection, message, reference, "eof",
                    mode="sticker-chunk", offset_bytes=len(source))
        shapes = check_sdk_shapes(app, endpoint, directory, binary, connection, message, reference)
        request = attachment_intent(connection, message)
        for fields, code in (({"owner_user_id": "u_bob"}, "conversation_permission_denied"),
                             ({"connection_id": "old"}, "conversation_permission_denied"),
                             ({"attachment_id": "foreign"}, "conversation_permission_denied"),
                             ({"pause_revision": True}, "invalid_input_payload"),
                             ({"offset_bytes": True}, "invalid_input_payload"),
                             ({"limit_bytes": 65537}, "invalid_attachment_payload"),
                             ({"offset_bytes": len(source) + 1}, "invalid_attachment_payload")):
            error(bot.request(STICKER_CHUNK, {**request, **fields}), code)
        error(owner.request(STICKER_CHUNK, request), "conversation_permission_denied")
        for kind in OLD_MARKERS:
            error(bot.request(getattr(MessageType, "BUSINESS_BOT_" + kind.upper() + "_CHUNK_REQUEST"), request),
                  "conversation_permission_denied")
        error(bot.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": message["attachment_id"]}),
              "attachment_access_denied")
        error(bot.request(MessageType.ATTACHMENT_FETCH_CHUNK_REQUEST, {
            "attachment_id": message["attachment_id"], "offset_bytes": 0, "limit_bytes": 65536}),
            "attachment_access_denied")
        for index, (format, set_kind, alt, set_id, premium, color) in enumerate((
                ("tgs", "regular", "🙂", "", False, False), ("webm", "regular", "animated", "pack", False, False),
                ("webp", "masks", "\x01\t", " ", True, False),
                ("webp", "custom_emoji", "🙂" * 1024, "x" * 512, True, True))):
            contents, attributes, mime_type = sticker_fixture(format)
            attributes["sticker"].update(set_kind=set_kind, alt=alt, set_id=set_id, premium=premium, text_color=color)
            row = upload_document(peer, conversation_id=CHAT, filename=f"variant-{index}.{format}", mime_type=mime_type,
                                  contents=contents, document=attributes)
            assert sticker_bytes(bot, connection, row, 4096) == contents
            expected = directory / f"variant-{index}.bin"
            expected.write_bytes(contents)
            sdk_sticker(binary, endpoint, directory, connection, row, expected, f"variant-{index}")
        # MIME alone and explicit File must not turn into canonical Sticker observations.
        for index, attributes in enumerate((None, {"kind": "file", "width": 0, "height": 0, "duration_ms": 0})):
            excluded = upload_document(peer, conversation_id=CHAT, filename=f"excluded-{index}.webp", mime_type=mime,
                                       contents=source, document=attributes)
            error(bot.request(STICKER_CHUNK, attachment_intent(connection, excluded)), "conversation_permission_denied")
        queued = upload_document(peer, conversation_id=CHAT, filename="scheduled.webp", mime_type=mime,
                                 contents=source, document=document,
                                 options={"scheduled_at_ms": int(time.time() * 1000) + 3600_000})
        assert queued["scheduled"]
        error(bot.request(STICKER_CHUNK, attachment_intent(connection, queued)), "conversation_permission_denied")
        before = media_state(app)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Sticker schedule fixture fault")):
            error(peer.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
                {"conversation_id": CHAT, "message_id": queued["message_id"]}), "unknown")
        assert media_state(app) == before
        published = payload(peer.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
            {"conversation_id": CHAT, "message_id": queued["message_id"]}), "message_deliver")
        assert sticker_bytes(bot, connection, published) == source
        count = len(app.state.account_features["u_alice"]["business_bot_runtime"]["events"])
        assert app.chat_service.release_due_scheduled(now_ms=queued["scheduled_at_ms"] + 1) == []
        assert len(app.state.account_features["u_alice"]["business_bot_runtime"]["events"]) == count
        due = upload_document(peer, conversation_id=CHAT, filename="due.webp", mime_type=mime,
                              contents=source, document=document,
                              options={"scheduled_at_ms": int(time.time() * 1000) + 7200_000})
        released = app.chat_service.release_due_scheduled(now_ms=due["scheduled_at_ms"] + 1)
        assert any(item.message_id == due["message_id"] for item in released)
        assert sticker_bytes(bot, connection, due) == source
        assert sum(row["message"]["message_id"] == due["message_id"]
                   for row in sticker_events(bot, connection)["events"]) == 1
        upload = prepare(peer, "atomic-sticker", contents=source, filename="atomic.webp", mime_type=mime,
                         options={"document_media": document})
        before = media_state(app)
        blobs = set(Path(options["attachment_dir"]).glob("*.bin"))
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Sticker atomic fixture fault")):
            error(complete(peer, upload, "atomic-sticker"), "unknown")
        assert media_state(app) == before and set(Path(options["attachment_dir"]).glob("*.bin")) == blobs
        committed = upload_document(peer, conversation_id=CHAT, filename="atomic.webp", mime_type=mime,
                                    contents=source, document=document, request_id="atomic-sticker")
        replay = upload_document(peer, conversation_id=CHAT, filename="atomic.webp", mime_type=mime,
                                 contents=source, document=document, request_id="atomic-sticker")
        assert replay["replayed"] and replay["message_id"] == committed["message_id"]
        assert sum(row["message"]["message_id"] == committed["message_id"]
                   for row in sticker_events(bot, connection)["events"]) == 1
        saved_chat = open_chat(owner, owner.actor)["conversation_id"]
        private = upload_document(owner, conversation_id=saved_chat, filename="private.webp", mime_type=mime,
                                  contents=source, document=document)
        forwarded = payload(owner.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": saved_chat, "source_message_id": private["message_id"],
            "target_conversation_id": CHAT}), "message_deliver")
        assert sticker_bytes(bot, connection, forwarded) == source
        payload(owner.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {"conversation_id": CHAT,
            "message_ids": [forwarded["message_id"]], "for_everyone": False, "request_id": "9" * 32}),
            "message_delete_batch_response")
        error(bot.request(STICKER_CHUNK, attachment_intent(connection, forwarded)), "conversation_permission_denied")
        current = get(owner)
        error(update(owner, current, "pause"), "conversation_permission_denied")
        connect(owner, identities["studio"], permissions=3)
        connection = connections(bot)["connections"][0]
        message = upload_document(peer, conversation_id=CHAT, filename="pause-policy.webp", mime_type=mime,
                                  contents=source, document=document)
        request = attachment_intent(connection, message)
        current = get(owner)
        paused = payload(update(owner, current, "pause"), "business_bot_chat_response")
        error(bot.request(STICKER_CHUNK, request), "business_bots_conflict")
        error(bot.request(STICKER_CHUNK, {**request, "pause_revision": paused["pause_revision"]}),
              "conversation_permission_denied")
        payload(update(owner, paused, "resume"), "business_bot_chat_response")
        connection = connections(bot)["connections"][0]
        for blocker, target in ((owner, "u_bob"), (peer, "u_alice")):
            payload(blocker.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": target}), "block_user_ack")
            assert not sticker_events(bot, connection)["events"]
            error(bot.request(STICKER_CHUNK, attachment_intent(connection, message)), "conversation_permission_denied")
            payload(blocker.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": target}), "block_user_ack")
            assert sticker_bytes(bot, connection, message) == source
        app.state.account_features["u_alice"]["premium"] = False
        error(bot.request(STICKER_CHUNK, attachment_intent(connection, message)), "conversation_permission_denied")
        app.state.account_features["u_alice"]["premium"] = True
        registration = app.business_bots._registrations.pop(identities["studio"])
        error(bot.request(STICKER_CHUNK, attachment_intent(connection, message)), "conversation_permission_denied")
        app.business_bots._registrations[identities["studio"]] = registration
        if binary:
            original = app.dispatch
            paused_between = []

            def pause_after_chunk(request, **kwargs):
                response = original(request, **kwargs)
                if request.get("type") == STICKER_CHUNK.value and not paused_between:
                    paused_between.append(payload(update(owner, get(owner), "pause"), "business_bot_chat_response"))
                return response

            with patch.object(app, "dispatch", pause_after_chunk):
                sdk_sticker(binary, endpoint, directory, connection, message, reference, "pause-between-chunks",
                            expected_error="business_bots_conflict", expected_error_after_chunks=1)
            assert len(paused_between) == 1
            payload(update(owner, get(owner), "resume"), "business_bot_chat_response")
            connection = connections(bot)["connections"][0]
            assert sticker_bytes(bot, connection, message) == source
        if legacy_sdk:
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "animation-settings", "username": "alice",
                "expected_animation_available": 1}, "accepted327-settings")
        # A fresh configuration discards previous observations and activates future sends only.
        connect(owner, identities["studio"], permissions=1)
        connection = connections(bot)["connections"][0]
        assert not sticker_events(bot, connection)["events"]
        error(bot.request(STICKER_CHUNK, attachment_intent(connection, message)), "conversation_permission_denied")
        final = upload_document(peer, conversation_id=CHAT, filename="restart.webp", mime_type=mime,
                                contents=source, document=document)
        assert sticker_bytes(bot, connection, final) == source
        removed = payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
        assert not removed["eligible"]
        error(bot.request(STICKER_CHUNK, attachment_intent(connection, final)), "conversation_permission_denied")
        connect(owner, "")
        error(bot.request(STICKER_CHUNK, attachment_intent(connection, final)), "conversation_permission_denied")
        connect(owner, identities["studio"], permissions=1)
        connection = connections(bot)["connections"][0]
        final = upload_document(peer, conversation_id=CHAT, filename="durable.webp", mime_type=mime,
                                contents=source, document=document)
        assert sticker_bytes(bot, connection, final) == source
    durable = restart(options, registrations, final, source) if label != "memory" else None
    return {"store": label, "canonical_bytes_sha256": hashlib.sha256(source).hexdigest(),
            "formats": ["webp", "tgs", "webm"], "legal_metadata_variants": 4,
            "read_only_no_save": True, "no_general_acl": True, "future_only": True,
            "schedule_atomic_replay_hidden_forward": True, "both_blocks_premium_source_recipient": True,
            "per_chunk_pause": binary is not None,
            "sdk_shapes": shapes, "restart": durable}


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
            runtime.pop("sticker_access")
            before = media_state(app)
            with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saved:
                current = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
                assert current["sticker_access_pending"] and not current["sticker_access_available"]
                assert all(current[name + "_access_available"] for name in OLD_MARKERS)
                same = connect(owner, identities["studio"], permissions=511)
                assert same["revision"] == current["revision"] and same["execution_permissions"] == ceiling
                assert saved.call_count == 0 and media_state(app) == before
            copied = deepcopy(app.state.account_features["u_alice"])
            prune_bot_runtime(copied, "unrelated", bot_id=identities["studio"], revision=current["revision"] + 1)
            assert copied["business_bot_runtime"]["sticker_access"] is False
            assert all(copied["business_bot_runtime"][name + "_access"] for name in OLD_MARKERS)
            connection = connections(bot)["connections"][0]
            error(bot.request(STICKER_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
                "after_event_id": 0, "limit": 30}), "conversation_permission_denied")
            sdk_run(binary, endpoint, directory, {"mode": "sticker-settings", "username": "alice",
                "expected_sticker_pending": 1, "expected_animation_available": 1}, f"legacy-{ceiling}")
            assert connect(owner, identities["studio"], permissions=1)["sticker_access_available"]
        for invalid in (None, 0, 1, [], "true"):
            app.state.account_features["u_alice"]["business_bot_runtime"]["sticker_access"] = invalid
            error(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}), "unknown")
    return {"ceilings": 8, "old_markers_preserved": 7, "invalid_types": 5, "no_silent_upgrade": True}


def check_failed_consent(label: str, directory: Path) -> dict:
    directory.mkdir()
    options = {"state_file" if label == "json" else "db_file": str(
        directory / ("state.json" if label == "json" else "state.sqlite3")),
        "attachment_dir": str(directory / "blobs")}
    app, registrations, identities = fixture(options)
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        connect(owner, identities["studio"], permissions=1)
        app.state.account_features["u_alice"]["business_bot_runtime"].pop("sticker_access")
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
    assert restored.business_bots.get("u_alice")["sticker_access_pending"]
    assert restored.business_bots.get("u_alice")["photo_access_available"]
    assert restored.business_bots.get("u_alice")["file_access_available"]
    assert restored.business_bots.get("u_alice")["voice_access_available"]
    assert restored.business_bots.get("u_alice")["music_access_available"]
    assert restored.business_bots.get("u_alice")["video_access_available"]
    assert all(restored.business_bots.get("u_alice")[name + "_access_available"] for name in OLD_MARKERS)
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
                assert "sticker_access_available" not in current and "sticker_access_pending" not in current
                connection = connections(bot)["connections"][0]
                sdk_run(binary, endpoint, directory, {"mode": "sticker-settings", "username": "alice", "expected_photo_available": 1, "expected_file_available": 1, "expected_voice_available": 1, "expected_music_available": 1, "expected_video_available": 1},
                        "old-provider-absent-flags")
                sdk_run(binary, endpoint, directory, {"mode": "sticker-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_error": "unsupported_provider"},
                    "old-provider-sticker-events")
                sdk_run(binary, endpoint, directory, {"mode": "sticker-chunk",
                    **attachment_intent(connection, {"message_id": "3", "attachment_id": "a_file"}),
                    "expected_error": "unsupported_provider"}, "old-provider-sticker-chunk")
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
    assert trace.count(STICKER_EVENTS.value) == trace.count(STICKER_CHUNK.value) == 1
    assert not any(kind.startswith("attachment_fetch") for kind in trace)
    return {"exercised": True, "source": str(source.resolve()), "child_pid": process.pid,
            "absent_flags_false": True, "unknown_sticker_routes_unsupported": True,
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
    stores = [check_store(name, directory / name, args.sdk_binary, args.legacy_sdk_binary)
              for name in ("memory", "json", "sqlite")]
    failed = [check_failed_consent(name, directory / ("failed-" + name)) for name in ("json", "sqlite")]
    provider = check_legacy_provider(directory / "old-provider", args.sdk_binary, args.legacy_provider_root)
    proof = {"stores": stores, "failed_consent": failed, "legacy_provider": provider, "legacy": check_legacy(directory / "legacy", args.sdk_binary),
             "boundary": "Synthetic format fixtures; actual TCP and SDK when supplied. JSON/SQLite new PID durability. No native UI, playback or whole-stage acceptance."}
    (directory / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
    print("[ok] scoped canonical Sticker reads, stores, authority and SDK", flush=True)


if __name__ == "__main__":
    main()
