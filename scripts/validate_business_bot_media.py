"""Canonical Bot photo events and scoped bytes through real TCP, stores and Core."""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import random
import struct
import subprocess
import sys
import time
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_attachment_send_once import complete, prepare
from scripts.validate_business_bot_chats import CHAT, connect, get, update
from scripts.validate_business_bot_execution import child_service, connections, events, fixture, incoming
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_business_bot_photo import photo_png
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.business_bot_runtime import prune_bot_runtime
from server.server.protocol import MessageType

PHOTO_EVENTS = MessageType.BUSINESS_BOT_PHOTO_EVENTS_REQUEST
PHOTO_CHUNK = MessageType.BUSINESS_BOT_PHOTO_CHUNK_REQUEST


def photo_events(bot: Peer, connection: dict, after: int = 0, limit: int = 30) -> dict:
    return payload(bot.request(PHOTO_EVENTS, {
        "owner_user_id": "u_alice", "connection_id": connection["connection_id"],
        "after_event_id": after, "limit": limit,
    }), "business_bot_photo_events_response")


def photo_intent(connection: dict, message: dict, offset: int = 0, limit: int = 65536) -> dict:
    return {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "pause_revision": connection["pause_revision"], "conversation_id": CHAT,
            "message_id": message["message_id"], "attachment_id": message["attachment_id"],
            "offset_bytes": offset, "limit_bytes": limit}


def photo_bytes(bot: Peer, connection: dict, message: dict, limit: int = 65536) -> bytes:
    result = b""
    while True:
        chunk = payload(bot.request(PHOTO_CHUNK, photo_intent(connection, message, len(result), limit)),
                        "business_bot_photo_chunk_response")
        assert len(chunk) == 11 and chunk["conversation_id"] == CHAT
        assert chunk["owner_user_id"] == "u_alice" and chunk["message_id"] == message["message_id"]
        photo = chunk["photo"]
        assert set(photo) == {"attachment_id", "filename", "mime_type", "size_bytes",
                              "offset_bytes", "complete", "content_b64"}
        part = base64.b64decode(photo["content_b64"], validate=True)
        assert photo["offset_bytes"] == len(result) and len(part) <= limit
        result += part
        assert photo["complete"] == (len(result) == photo["size_bytes"])
        if photo["complete"]:
            return result
        assert part


def media_state(app: ServerApplication) -> dict:
    return deepcopy({"features": app.state.account_features, "chats": app.state.conversations,
                     "attachments": app.state.attachments, "receipts": app.state.message_send_receipts,
                     "unread_marks": app.state.conversation_unread_marks})


def owner_photo_bytes(owner: Peer, attachment_id: str) -> bytes:
    contents = b""
    while True:
        chunk = payload(owner.request(MessageType.ATTACHMENT_FETCH_CHUNK_REQUEST, {
            "attachment_id": attachment_id,
            "offset_bytes": len(contents),
            "limit_bytes": 65536,
        }), "attachment_fetch_chunk_response")
        part = base64.b64decode(chunk["content_b64"], validate=True)
        assert chunk["offset_bytes"] == len(contents)
        contents += part
        assert chunk["complete"] == (len(contents) == chunk["size_bytes"])
        if chunk["complete"]:
            return contents
        assert part


def large_photo() -> bytes:
    """Named valid PNG noise fixture exceeds the legacy inline 1MiB limit."""
    width, height = 1024, 512
    pixels = random.Random(74).randbytes(width * height * 3)
    rows = b"".join(b"\0" + pixels[offset:offset + width * 3]
                    for offset in range(0, len(pixels), width * 3))

    def chunk(kind: bytes, contents: bytes) -> bytes:
        return struct.pack(">I", len(contents)) + kind + contents + struct.pack(">I", zlib.crc32(kind + contents))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def sdk_photo(binary: Path | None, endpoint: tuple, directory: Path, connection: dict,
              message: dict, reference: Path, name: str, **extra) -> None:
    sdk_run(binary, endpoint, directory, {
        "mode": "photo-download", **photo_intent(connection, message), "peer_user_id": "u_bob",
        "filename": message["filename"], "mime_type": message["mime_type"],
        "expected_photo_file": str(reference), **extra,
    }, name)


def check_sdk_shapes(app: ServerApplication, endpoint: tuple, directory: Path, binary: Path | None,
                     connection: dict, message: dict, reference: Path) -> dict:
    if binary is None:
        return {"exercised": False, "chunk": 0, "events": 0, "flags": 0}
    original = app.dispatch
    chunk_cases = [("root", key, value) for key, value in (
        ("bot_user_id", "u_bob"), ("owner_user_id", "u_bob"), ("connection_id", "old"),
        ("configuration_revision", 0), ("configuration_revision", True), ("pause_revision", 99),
        ("execution_permissions", 0), ("execution_permissions", 512), ("execution_permissions", True),
        ("conversation_id", "conv_saved_alice"), ("peer_user_id", "u_alice"),
        ("message_id", "foreign"), ("photo", None), ("private_login", "not-permitted"))]
    chunk_cases += [("photo", key, value) for key, value in (
        ("attachment_id", "foreign"), ("filename", None), ("filename", "bad\nname"),
        ("mime_type", "video/mp4"), ("size_bytes", 0), ("size_bytes", True),
        ("size_bytes", 64 * 1024 * 1024 + 1), ("offset_bytes", 1), ("complete", 1),
        ("content_b64", "!"), ("uploader_user_id", "private"))]
    chunk_cases += [("envelope", key, value) for key, value in (
        ("actor_user_id", "u_bob"), ("session_id", "foreign"), ("type", "attachment_fetch_chunk_response"))]
    chunk_cases += [("missing-photo", key, None) for key in (
        "attachment_id", "filename", "mime_type", "size_bytes", "offset_bytes", "complete", "content_b64")]

    def corrupted(scope: str, key: str, value: object, route: MessageType):
        witnessed = []

        def dispatch(message, **kwargs):
            response = original(message, **kwargs)
            if message.get("type") == route.value:
                assert response["type"] != "error"
                response = deepcopy(response)
                body = response["payload"]
                target = response if scope == "envelope" else body
                if scope in ("photo", "missing-photo"):
                    target = body["photo"]
                if scope == "event-message":
                    target = body["events"][0]["message"]
                if scope.startswith("missing-"):
                    del target[key]
                else:
                    target[key] = value
                witnessed.append(True)
            return response

        return dispatch, witnessed

    for index, (scope, key, value) in enumerate(chunk_cases):
        dispatch, witnessed = corrupted(scope, key, value, PHOTO_CHUNK)
        before = media_state(app)
        with patch.object(app, "dispatch", dispatch):
            sdk_photo(binary, endpoint, directory, connection, message, reference,
                      f"chunk-malformed-{index}", mode="photo-chunk", expected_error="bad_response")
        assert witnessed == [True] and media_state(app) == before
    event_cases = [("root", "next_event_id", 0), ("root", "events", None),
                   ("root", "private_profile", {}), ("event-message", "photo", None),
                   ("event-message", "text", None), ("event-message", "text", "x" * 4097),
                   ("event-message", "sender_user_id", "u_studio"),
                   ("envelope", "type", "business_bot_events_response")]
    for index, (scope, key, value) in enumerate(event_cases):
        dispatch, witnessed = corrupted(scope, key, value, PHOTO_EVENTS)
        before = media_state(app)
        with patch.object(app, "dispatch", dispatch):
            sdk_run(binary, endpoint, directory, {"mode": "photo-events", "owner_user_id": "u_alice",
                "connection_id": connection["connection_id"], "expected_error": "bad_response"},
                f"events-malformed-{index}")
        assert witnessed == [True] and media_state(app) == before
    flag_cases = (("photo_access_available", None), ("photo_access_available", 1),
                  ("photo_access_pending", True), ("photo_access_pending", []))
    for index, (key, value) in enumerate(flag_cases):
        dispatch, witnessed = corrupted("root", key, value, MessageType.BUSINESS_BOTS_GET_REQUEST)
        with patch.object(app, "dispatch", dispatch):
            sdk_run(binary, endpoint, directory, {"mode": "settings", "username": "alice",
                "expected_error": "bad_response"}, f"flags-malformed-{index}")
        assert witnessed == [True]
    return {"exercised": True, "chunk": len(chunk_cases), "events": len(event_cases), "flags": len(flag_cases)}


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
            page = photo_events(bot, connection)
            assert [item["message"]["message_id"] for item in page["events"]] == [message["message_id"]]
            assert photo_bytes(bot, connection, message, 17) == expected
        return {"child_pid": process.pid, "parent_pid": os.getpid(), "events_and_exact_bytes": True}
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
    large = large_photo()
    reference = directory / "canonical-large.png"
    reference.write_bytes(large)
    assert len(large) > 1024 * 1024
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as peer:
        owner.login("alice")
        bot.login("studio")
        peer.login("bob")
        configured = connect(owner, identities["studio"], permissions=1)
        assert configured["photo_access_available"] and not configured["photo_access_pending"]
        connection = connections(bot)["connections"][0]
        text = incoming(peer, "Actual interleaved text")
        photo = upload_document(peer, conversation_id=CHAT, filename=" large photo.png", mime_type="image/png",
                                contents=large, caption="", request_id="media-large")
        assert owner_photo_bytes(owner, photo["attachment_id"]) == reference.read_bytes()
        before = media_state(app)
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saved:
            page = photo_events(bot, connection, limit=1)
            assert len(page["events"]) == 1 and page["events"][0]["message"]["message_id"] == photo["message_id"]
            assert len(page["events"][0]["message"]) == 7
            assert photo_bytes(bot, connection, photo) == large
            eof = payload(bot.request(PHOTO_CHUNK, photo_intent(connection, photo, len(large))),
                          "business_bot_photo_chunk_response")["photo"]
            assert eof["complete"] and eof["content_b64"] == ""
            assert saved.call_count == 0 and media_state(app) == before
        assert [item["message"]["message_id"] for item in events(bot, connection)["events"]] == [text["message_id"]]
        assert not photo_events(bot, connection, page["next_event_id"])["events"]
        sdk_photo(binary, endpoint, directory, connection, photo, reference, "whole-photo")
        sdk_photo(binary, endpoint, directory, connection, photo, reference, "eof", mode="photo-chunk", offset_bytes=len(large))
        sdk_run(binary, endpoint, directory, {"mode": "settings", "username": "alice", "expected_photo_available": 1}, "capability")
        if legacy_sdk:
            sdk_run(legacy_sdk, endpoint, directory, {"mode": "events", "owner_user_id": "u_alice",
                "connection_id": connection["connection_id"], "expected_count": 1,
                "message_id": text["message_id"], "expected_text": text["text"]}, "accepted319-text-sdk")
        shapes = check_sdk_shapes(app, endpoint, directory, binary, connection, photo, reference)
        request = photo_intent(connection, photo)
        for fields, code in (({"owner_user_id": "u_bob"}, "conversation_permission_denied"),
                             ({"connection_id": "old"}, "conversation_permission_denied"),
                             ({"attachment_id": "foreign"}, "conversation_permission_denied"),
                             ({"message_id": text["message_id"]}, "conversation_permission_denied"),
                             ({"pause_revision": True}, "invalid_input_payload"),
                             ({"offset_bytes": True}, "invalid_input_payload"),
                             ({"limit_bytes": 65537}, "invalid_attachment_payload"),
                             ({"offset_bytes": len(large) + 1}, "invalid_attachment_payload")):
            error(bot.request(PHOTO_CHUNK, {**request, **fields}), code)
        error(owner.request(PHOTO_CHUNK, request), "conversation_permission_denied")
        error(bot.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": photo["attachment_id"]}), "attachment_access_denied")
        for mime, document in (("text/plain", None), ("image/gif", None), ("video/mp4", None),
                               ("image/png", {"kind": "file", "width": 0, "height": 0, "duration_ms": 0})):
            upload_document(peer, conversation_id=CHAT, filename="excluded.bin", mime_type=mime,
                            contents=photo_png(), document=document)
        assert len(photo_events(bot, connection)["events"]) == 1
        queued = upload_document(peer, conversation_id=CHAT, filename="queued.png", mime_type="image/png",
                                 contents=photo_png(), options={"scheduled_at_ms": int(time.time() * 1000) + 3600_000})
        assert queued["scheduled"] and len(photo_events(bot, connection)["events"]) == 1
        before = media_state(app)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned scheduled photo save fault")):
            error(peer.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
                {"conversation_id": CHAT, "message_id": queued["message_id"]}), "unknown")
        assert media_state(app) == before
        published = payload(peer.request(MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
            {"conversation_id": CHAT, "message_id": queued["message_id"]}), "message_deliver")
        assert not published["scheduled"] and photo_bytes(bot, connection, published) == photo_png()
        assert len(photo_events(bot, connection)["events"]) == 2
        count = len(app.state.account_features["u_alice"]["business_bot_runtime"]["events"])
        assert app.chat_service.release_due_scheduled(now_ms=queued["scheduled_at_ms"] + 1) == []
        assert len(app.state.account_features["u_alice"]["business_bot_runtime"]["events"]) == count
        key = "media-atomic-photo"
        upload = prepare(peer, key, contents=photo_png(), filename="atomic.png", mime_type="image/png")
        before = media_state(app)
        blobs = set(Path(options["attachment_dir"]).glob("*.bin"))
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned photo commit fault")):
            error(complete(peer, upload, key), "unknown")
        assert media_state(app) == before and set(Path(options["attachment_dir"]).glob("*.bin")) == blobs
        committed = upload_document(peer, conversation_id=CHAT, filename="atomic.png", mime_type="image/png",
                                    contents=photo_png(), caption="Owned reliable media", request_id=key)
        replay = upload_document(peer, conversation_id=CHAT, filename="atomic.png", mime_type="image/png",
                                 contents=photo_png(), caption="Owned reliable media", request_id=key)
        assert replay["replayed"] and replay["message_id"] == committed["message_id"]
        assert sum(item["message"]["message_id"] == committed["message_id"]
                   for item in photo_events(bot, connection)["events"]) == 1
        # A real forwarded reference does not disclose its original private Saved chat.
        saved_conversation = open_chat(owner, owner.actor)["conversation_id"]
        saved_photo = upload_document(owner, conversation_id=saved_conversation, filename="private-source.png",
                                      mime_type="image/png", contents=photo_png())
        forwarded = payload(owner.request(MessageType.MESSAGE_FORWARD, {
            "source_conversation_id": saved_conversation, "source_message_id": saved_photo["message_id"],
            "target_conversation_id": CHAT,
        }), "message_deliver")
        assert photo_bytes(bot, connection, forwarded) == photo_png()
        payload(owner.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {"conversation_id": CHAT,
            "message_ids": [forwarded["message_id"]], "for_everyone": False, "request_id": "7" * 32}),
            "message_delete_batch_response")
        error(bot.request(PHOTO_CHUNK, photo_intent(connection, forwarded)), "conversation_permission_denied")
        assert payload(owner.request(MessageType.ATTACHMENT_FETCH_REQUEST,
            {"attachment_id": saved_photo["attachment_id"]}), "attachment_fetch_response")
        # Current per-chat authority is checked again for every range.
        connect(owner, identities["studio"], permissions=3)
        connection = connections(bot)["connections"][0]
        policy_photo = upload_document(peer, conversation_id=CHAT, filename="policy.png", mime_type="image/png", contents=large)
        policy_reference = directory / "policy.png"
        policy_reference.write_bytes(large)
        original = app.dispatch
        paused_between_chunks = []

        def pause_after_chunk(message, **kwargs):
            response = original(message, **kwargs)
            if message.get("type") == PHOTO_CHUNK.value and not paused_between_chunks:
                paused_between_chunks.append(payload(update(owner, get(owner), "pause"), "business_bot_chat_response"))
            return response

        if binary:
            with patch.object(app, "dispatch", pause_after_chunk):
                sdk_photo(binary, endpoint, directory, connection, policy_photo, policy_reference, "pause-between-chunks",
                          expected_error="business_bots_conflict", expected_error_after_chunks=1)
            assert len(paused_between_chunks) == 1
        else:
            paused_between_chunks.append(payload(update(owner, get(owner), "pause"), "business_bot_chat_response"))
        connection = connections(bot)["connections"][0]
        assert photo_events(bot, connection)["events"] == []
        error(bot.request(PHOTO_CHUNK, photo_intent(connection, policy_photo)), "conversation_permission_denied")
        payload(update(owner, get(owner), "resume"), "business_bot_chat_response")
        connection = connections(bot)["connections"][0]
        assert photo_bytes(bot, connection, policy_photo) == large
        payload(owner.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": "u_bob"}),
                "block_user_ack")
        assert not photo_events(bot, connection)["events"]
        error(bot.request(PHOTO_CHUNK, photo_intent(connection, policy_photo)),
              "conversation_permission_denied")
        payload(owner.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": "u_bob"}),
                "block_user_ack")
        assert photo_bytes(bot, connection, policy_photo) == large
        app.state.account_features["u_alice"]["premium"] = False
        error(bot.request(PHOTO_CHUNK, photo_intent(connection, policy_photo)), "conversation_permission_denied")
        app.state.account_features["u_alice"]["premium"] = True
        registration = app.business_bots._registrations.pop(identities["studio"])
        error(bot.request(PHOTO_CHUNK, photo_intent(connection, policy_photo)), "conversation_permission_denied")
        app.business_bots._registrations[identities["studio"]] = registration
        assert photo_bytes(bot, connection, policy_photo) == large
        excluded = payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
        assert not excluded["eligible"]
        error(bot.request(PHOTO_CHUNK, photo_intent(connection, policy_photo)),
              "conversation_permission_denied")
        connect(owner, "")
        error(bot.request(PHOTO_CHUNK, photo_intent(connection, policy_photo)), "conversation_permission_denied")
        connect(owner, identities["studio"], permissions=1)
        connection = connections(bot)["connections"][0]
        assert photo_events(bot, connection)["events"] == []
        durable = upload_document(peer, conversation_id=CHAT, filename="durable.png", mime_type="image/png", contents=photo_png())
        assert photo_bytes(bot, connection, durable) == photo_png()
    restarted = restart(options, registrations, durable, photo_png()) if label != "memory" else None
    return {"store": label, "large_png_bytes": len(large), "sdk_shapes": shapes,
            "old_text_wire": True, "minimal_view1": True, "reads_zero_saves": True,
            "scheduled_publish_and_rollback": True, "atomic_send_once_event": True,
            "forward_reference_and_hidden_denial": True,
            "per_chunk_pause": {"after_pause_denied": True, "sdk_mid_download": binary is not None},
            "current_block_and_recipient_removal_denied": True,
            "premium_and_source_revocation": True, "new_connection_no_history": True, "restart": restarted}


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
            runtime.pop("photo_access")
            before = media_state(app)
            with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saved:
                current = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
                assert current["photo_access_pending"] and not current["photo_access_available"]
                same = connect(owner, identities["studio"], permissions=511)
                assert same["revision"] == current["revision"] and same["execution_permissions"] == ceiling
                assert saved.call_count == 0 and media_state(app) == before
            connection = connections(bot)["connections"][0]
            error(bot.request(PHOTO_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
                                            "after_event_id": 0, "limit": 30}), "conversation_permission_denied")
            copied = deepcopy(app.state.account_features["u_alice"])
            prune_bot_runtime(copied, "unrelated", bot_id=identities["studio"], revision=current["revision"] + 1)
            assert copied["business_bot_runtime"]["photo_access"] is False
            if binary:
                sdk_run(binary, endpoint, directory, {"mode": "settings", "username": "alice",
                    "expected_photo_pending": 1}, "legacy-" + str(ceiling))
            changed = connect(owner, identities["studio"], permissions=1)
            assert changed["photo_access_available"] and not changed["photo_access_pending"]
        runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
        for invalid in (None, 0, 1, [], "true"):
            runtime["photo_access"] = invalid
            error(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}), "unknown")
        runtime["photo_access"] = True
    return {"ceilings": [3, 7, 15, 31, 63, 127, 255, 511], "no_get_noop_or_prune_upgrade": True,
            "genuine_config_activates": True, "invalid_stored_types_rejected": 5}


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
                assert "photo_access_available" not in current and "photo_access_pending" not in current
                connection = connections(bot)["connections"][0]
                sdk_run(binary, endpoint, directory, {"mode": "settings", "username": "alice"},
                        "old-provider-absent-flags")
                sdk_run(binary, endpoint, directory, {"mode": "photo-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_error": "unsupported_provider"},
                    "old-provider-photo-events")
                sdk_run(binary, endpoint, directory, {"mode": "photo-chunk",
                    **photo_intent(connection, {"message_id": "3", "attachment_id": "a_photo"}),
                    "expected_error": "unsupported_provider"}, "old-provider-photo-chunk")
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
    assert trace.count(PHOTO_EVENTS.value) == trace.count(PHOTO_CHUNK.value) == 1
    assert not any(kind.startswith("attachment_fetch") for kind in trace)
    return {"exercised": True, "source": str(source.resolve()), "child_pid": process.pid,
            "absent_flags_false": True, "unknown_photo_routes_unsupported": True,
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
             "legacy_provider": check_legacy_provider(directory / "legacy-provider", args.sdk_binary,
                                                     args.legacy_provider_root),
             "sdk_sha256": hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest() if args.sdk_binary else None,
             "legacy_sdk_sha256": hashlib.sha256(args.legacy_sdk_binary.read_bytes()).hexdigest() if args.legacy_sdk_binary else None,
             "boundary": "Real API/store/process paths with named registry/Premium/legacy/fault fixtures. SDK only exercised when explicitly supplied; native/full-stage acceptance remains separate."}
    (directory / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
    print("[ok] actual Bot photo API/stores/processes" + (" and Core SDK" if args.sdk_binary else "; Core SDK unverified"))


if __name__ == "__main__":
    main()
