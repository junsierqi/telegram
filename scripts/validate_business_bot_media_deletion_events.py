"""Scoped ID-only removal notices for the eight existing supported media domains."""
from __future__ import annotations

import argparse
from copy import deepcopy
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import subprocess
import sys
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_animation import animation_bytes, animation_events
from scripts.validate_business_bot_chats import CHAT, connect, get, update
from scripts.validate_business_bot_deletion_events import delete_batch, delete_single, deletion_events
from scripts.validate_business_bot_edits import edit_events, runtime, settings
from scripts.validate_business_bot_execution import child_service, connections, events, fixture, incoming
from scripts.validate_business_bot_files import file_events
from scripts.validate_business_bot_media import photo_events
from scripts.validate_business_bot_music import music_events, pcm_music_bytes
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_business_bot_photo import photo_png
from scripts.validate_business_bot_sticker import sticker_events, sticker_fixture
from scripts.validate_business_bot_video import video_bytes, video_events
from scripts.validate_business_bot_video_note import video_note_bytes, video_note_events
from scripts.validate_business_bot_voice import voice_events
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, local_server
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.business_bot_runtime import BUSINESS_BOT_RUNTIME_FEATURE, MAX_RUNTIME_REVISION, prune_bot_runtime
from server.server.protocol import MessageType


MEDIA_KINDS = ("photo", "file", "voice", "music", "video", "video_note", "animation", "sticker")
MEDIA_FIELDS = ("media_deletion_event_access", "next_media_deletion_event_id", "media_deletion_events")
MEDIA_DELETION_EVENTS = MessageType.BUSINESS_BOT_MEDIA_DELETION_EVENTS_REQUEST


def media_fixture(kind: str) -> dict:
    if kind == "photo":
        return {"filename": "photo.png", "mime_type": "image/png", "contents": photo_png()}
    if kind == "file":
        return {"filename": "ordinary.bin", "mime_type": "application/octet-stream",
                "contents": b"Owned ordinary media deletion fixture"}
    if kind in ("voice", "music"):
        value = {"filename": kind + "-message.wav", "mime_type": "audio/wav",
                 "contents": pcm_music_bytes(1000)}
        if kind == "voice":
            value["document"] = {"kind": "voice", "width": 0, "height": 0, "duration_ms": 1000}
        return value
    if kind in ("video", "video_note", "animation"):
        value = {"filename": "video-message.mp4" if kind == "video_note" else "ordinary-video.mp4",
                 "mime_type": "video/mp4", "contents": {
                     "video": video_bytes, "video_note": video_note_bytes, "animation": animation_bytes}[kind]()}
        if kind == "animation":
            value["document"] = {"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000}
        return value
    if kind == "sticker":
        content, document, mime = sticker_fixture()
        return {"filename": "sticker.webp", "mime_type": mime, "contents": content, "document": document}
    raise ValueError("Unsupported media fixture kind: " + kind)


def post_media(sender: Peer, kind: str, *, caption: str = "", request_id: str | None = None) -> dict:
    intent = {"conversation_id": CHAT, "caption": caption, **media_fixture(kind)}
    if request_id is not None:
        intent["request_id"] = request_id
    return upload_document(sender, **intent)


def observe_media(bot: Peer, connection: dict, kind: str, after: int = 0) -> dict:
    return {"photo": photo_events, "file": file_events, "voice": voice_events, "music": music_events,
            "video": video_events, "video_note": video_note_events, "animation": animation_events,
            "sticker": sticker_events}[kind](bot, connection, after)


def media_deletion_events(bot: Peer, connection: dict, after: int = 0, limit: int = 30) -> dict:
    return payload(bot.request(MEDIA_DELETION_EVENTS, {"owner_user_id": connection["owner_user_id"],
        "connection_id": connection["connection_id"], "after_event_id": after, "limit": limit}),
        "business_bot_media_deletion_events_response")


def check_sdk_shapes(app: ServerApplication, endpoint: tuple, directory: Path,
                     binary: Path | None, connection: dict) -> dict:
    if binary is None:
        return {"exercised": False}
    event_cases = [
        ("root", "extra", True), ("root", "next_event_id", True), ("root", "next_event_id", -1),
        ("root", "has_more", 1), ("root", "bot_user_id", "u_bob"),
        ("root", "owner_user_id", "u_bob"), ("root", "connection_id", "stale"),
        ("event", "extra", True), ("event", "event_id", 0), ("event", "conversation_id", "bad\n"),
        ("event", "peer_user_id", "u_alice"), ("event", "message_id", "bad\n"),
        ("event", "message_id", "x" * 257), ("event", "message_id", None),
        ("late-event", "message_id", 42), ("envelope", "actor_user_id", "u_bob"),
        ("envelope", "session_id", "foreign"), ("envelope", "type", "profile_response"),
    ]
    flags = [("root", "media_deletion_events_available", None), ("root", "media_deletion_events_available", 1),
             ("root", "media_deletion_events_pending", True), ("root", "media_deletion_events_pending", []),
             ("missing", "media_deletion_events_available", None), ("missing", "media_deletion_events_pending", None)]
    original = app.dispatch
    for mode, route, cases in (("media-deletion-events", MEDIA_DELETION_EVENTS, event_cases),
                              ("media-deletion-events-settings", MessageType.BUSINESS_BOTS_GET_REQUEST, flags)):
        for index, (scope, key, value) in enumerate(cases):
            witnessed = []

            def corrupted(request, **kwargs):
                response = original(request, **kwargs)
                if request.get("type") == route.value:
                    assert response["type"] != "error"
                    response = deepcopy(response)
                    body = response["payload"]
                    target = body
                    if scope in ("event", "late-event"):
                        if scope == "late-event":
                            second = deepcopy(body["events"][0])
                            second["event_id"] = body["events"][0]["event_id"] + 1
                            body["events"] = [body["events"][0], second]
                            body["next_event_id"] = max(body["next_event_id"], second["event_id"])
                        target = body["events"][-1 if scope == "late-event" else 0]
                    elif scope == "envelope":
                        target = response
                    if scope == "missing":
                        target.pop(key)
                    else:
                        target[key] = value
                    witnessed.append(True)
                return response

            with patch.object(app, "dispatch", corrupted):
                sdk_run(binary, endpoint, directory, {"mode": mode,
                    "username": "alice" if mode.endswith("settings") else "studio",
                    "owner_user_id": "u_alice", "connection_id": connection["connection_id"],
                    "expected_error": "bad_response"}, mode + "-bad-" + str(index))
            assert witnessed == [True]
    return {"exercised": True, "events": len(event_cases), "flags": len(flags), "late_bad_second": True}


def restart(options: dict, registrations: tuple, expected: dict, binary: Path | None, directory: Path) -> dict:
    context = multiprocessing.get_context("spawn")
    ready, release = context.Queue(), context.Event()
    process = context.Process(target=child_service, args=(options, registrations, ready, release))
    process.start()
    try:
        started = ready.get(timeout=20)
        assert started["pid"] == process.pid != os.getpid()
        endpoint = tuple(started["endpoint"])
        with Peer(endpoint) as bot:
            bot.login("studio")
            connection = connections(bot)["connections"][0]
            assert media_deletion_events(bot, connection) == expected
            sdk_run(binary, endpoint, directory, {"mode": "media-deletion-events", "owner_user_id": "u_alice",
                "connection_id": connection["connection_id"], "expected_count": len(expected["events"]),
                "message_id": expected["events"][0]["message_id"], "expected_next_event_id": expected["next_event_id"],
                "expected_has_more": 0}, "new-process-media-deletion-events")
        return {"parent_pid": os.getpid(), "child_pid": process.pid, "exact_ID_only_notices": True}
    finally:
        release.set()
        process.join(10)
        assert not process.is_alive() and process.exitcode == 0


def check_store(label: str, directory: Path, binary: Path | None, legacy_sdk: Path | None) -> dict:
    directory.mkdir()
    options = {"attachment_dir": str(directory / "blobs")}
    if label != "memory":
        options["state_file" if label == "json" else "db_file"] = str(directory / "state")
    app, registrations, identities = fixture(options)
    expected_ids, domains = [], []
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        old = post_media(owner, "photo")
        connect(owner, identities["studio"], permissions=1)
        connection = connections(bot)["connections"][0]
        assert settings(owner)["media_deletion_events_available"]
        delete_single(owner, old)
        assert not media_deletion_events(bot, connection)["events"]
        # Each domain uses normal fresh authenticated sessions; real rate limits stay enabled.
        for index, kind in enumerate(MEDIA_KINDS):
            with Peer(endpoint) as sender, Peer(endpoint) as peer, Peer(endpoint) as reader:
                sender.login("alice")
                peer.login("bob")
                reader.login("studio")
                first = post_media(peer, kind)
                second = post_media(sender, kind)
                third = post_media(peer, kind)
                fourth = post_media(peer, kind)
                original = observe_media(reader, connection, kind)
                assert len(original["events"]) == 4
                delete_single(peer, first)
                request_id = f"{index + 1:032x}"
                delete_batch(sender, [second], True, request_id)
                delete_batch(sender, [second], True, request_id)
                delete_batch(sender, [third], False, f"{index + 20:032x}")
                delete_batch(peer, [fourth], False, f"{index + 40:032x}")
                expected_ids.extend(value["message_id"] for value in (first, second, third))
                assert [row["message_id"] for row in media_deletion_events(reader, connection)["events"]] == expected_ids
                error(sender.request(MessageType.MESSAGE_DELETE, {
                    "conversation_id": CHAT, "message_id": third["message_id"]}), "unknown_message")
                delete_single(peer, third)
                assert [row["message_id"] for row in media_deletion_events(reader, connection)["events"]] == expected_ids
                current = observe_media(reader, connection, kind)
                assert [row["message"]["message_id"] for row in current["events"]] == [fourth["message_id"]]
                assert current["next_event_id"] == original["next_event_id"]
                domains.append({"kind": kind, "single_batch_local_peer_hide": True, "old_media_cursor_preserved": True})
        page = media_deletion_events(bot, connection)
        assert len(page["events"]) == 24 and page["next_event_id"] == 24
        assert all(set(row) == {"event_id", "conversation_id", "peer_user_id", "message_id"} for row in page["events"])
        first_page = media_deletion_events(bot, connection, limit=1)
        assert first_page["next_event_id"] == 1 and first_page["has_more"]
        assert [row["message_id"] for row in media_deletion_events(bot, connection, after=23)["events"]] == expected_ids[23:]
        assert not deletion_events(bot, connection)["events"] and not edit_events(bot, connection)["events"]
        for fields in ({"after_event_id": True}, {"after_event_id": 25}, {"limit": 0}, {"extra": True}):
            error(bot.request(MEDIA_DELETION_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
                "after_event_id": 0, "limit": 30, **fields}), "invalid_input_payload")
        error(owner.request(MEDIA_DELETION_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "after_event_id": 0, "limit": 30}), "conversation_permission_denied")
        plain = incoming(owner, "Independent accepted plaintext cursor")
        delete_single(owner, plain)
        assert [row["message_id"] for row in deletion_events(bot, connection)["events"]] == [plain["message_id"]]
        assert media_deletion_events(bot, connection) == page
        sdk_run(legacy_sdk, endpoint, directory, {"mode": "deletion-events", "owner_user_id": "u_alice",
            "connection_id": connection["connection_id"], "expected_count": 1, "message_id": plain["message_id"],
            "expected_next_event_id": 1, "expected_has_more": 0}, "accepted330-independent-text-deletion")
        snapshot = deepcopy(app.state.account_features)
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
            assert media_deletion_events(bot, connection) == page
            assert save.call_count == 0 and app.state.account_features == snapshot
        target = post_media(owner, "photo")
        before_features, before_rows = deepcopy(app.state.account_features), deepcopy(app.state.conversations[CHAT].messages)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned media removal fault")):
            error(owner.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {"conversation_id": CHAT,
                "message_ids": [target["message_id"]], "for_everyone": True, "request_id": "a" * 32}), "unknown")
        assert app.state.account_features == before_features and app.state.conversations[CHAT].messages == before_rows
        delete_batch(owner, [target], True, "a" * 32)
        delete_batch(owner, [target], True, "a" * 32)
        expected_ids.append(target["message_id"])
        current = media_deletion_events(bot, connection)
        assert [row["message_id"] for row in current["events"]] == expected_ids
        assert current["next_event_id"] == 25 and not current["has_more"]
        action = {"owner_user_id": "u_alice", "connection_id": connection["connection_id"], "conversation_id": CHAT,
                  "pause_revision": get(owner)["pause_revision"], "message_ids": [target["message_id"]], "request_id": "b" * 32}
        for operation in (MessageType.BUSINESS_BOT_DELETE_MESSAGES_REQUEST, MessageType.BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_REQUEST):
            error(bot.request(operation, action), "conversation_permission_denied")
        shapes = check_sdk_shapes(app, endpoint, directory, binary, connection)
        sdk_run(binary, endpoint, directory, {"mode": "media-deletion-events", "owner_user_id": "u_alice",
            "connection_id": connection["connection_id"], "expected_count": 25, "message_id": expected_ids[0],
            "expected_next_event_id": 25, "expected_has_more": 0}, "all-eight-supported-media-notices")
        sdk_run(binary, endpoint, directory, {"mode": "invalid-media-deletion-events", "owner_user_id": "u_alice",
            "connection_id": connection["connection_id"], "expected_error": "invalid_input_payload"}, "invalid-media-query")
    restarted = restart(options, registrations, current, binary, directory) if label != "memory" else None
    return {"store": label, "domains": domains, "sdk_shapes": shapes, "restart": restarted,
            "ID_only_no_body": True, "old_cursors_unchanged": True, "minimal1_no_action_grant": True,
            "canonical_rollback_replay": True, "preconnection_excluded": True}


def check_bot_receipts(label: str, directory: Path, binary: Path | None) -> dict:
    directory.mkdir()
    options = {"attachment_dir": str(directory / "blobs")}
    if label != "memory":
        options["state_file" if label == "json" else "db_file"] = str(directory / "state")
    app, registrations, identities = fixture(options)
    expected_ids = []
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        connect(owner, identities["studio"], permissions=31)
        connection = connections(bot)["connections"][0]
        for index, kind in enumerate(MEDIA_KINDS):
            with Peer(endpoint) as peer:
                peer.login("bob")
                target = post_media(peer, kind)
            request_id = f"{index + 100:032x}"
            action = {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
                "conversation_id": CHAT, "pause_revision": get(owner)["pause_revision"],
                "message_ids": [target["message_id"]], "request_id": request_id}
            features, rows = deepcopy(app.state.account_features), deepcopy(app.state.conversations[CHAT].messages)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned Bot media removal fault")):
                error(bot.request(MessageType.BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_REQUEST, action), "unknown")
            assert app.state.account_features == features and app.state.conversations[CHAT].messages == rows
            responses, failures = [], []

            def remove_from_bot():
                try:
                    with Peer(endpoint) as concurrent:
                        concurrent.login("studio")
                        responses.append(payload(concurrent.request(
                            MessageType.BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_REQUEST, action),
                            "business_bot_delete_received_messages_response"))
                except BaseException as exception:
                    failures.append(repr(exception))

            workers = [threading.Thread(target=remove_from_bot) for _ in range(2)]
            for worker in workers:
                worker.start()
            for worker in workers:
                worker.join(15)
            assert not failures and all(not worker.is_alive() for worker in workers)
            assert sorted(response["replayed"] for response in responses) == [False, True]
            assert runtime(app)["deletions"][request_id]["permissions"] == 16
            expected_ids.append(target["message_id"])
            actual = media_deletion_events(bot, connection)
            assert [row["message_id"] for row in actual["events"]] == expected_ids
            assert actual["next_event_id"] == index + 1
        assert not deletion_events(bot, connection)["events"]
        sdk_run(binary, endpoint, directory, {"mode": "media-deletion-events", "owner_user_id": "u_alice",
            "connection_id": connection["connection_id"], "expected_count": 8, "message_id": expected_ids[0],
            "expected_next_event_id": 8, "expected_has_more": 0}, "authorized-received-media")
    restarted = restart(options, registrations, actual, binary, directory) if label != "memory" else None
    return {"store": label, "domains": list(MEDIA_KINDS), "rollback_and_concurrent_replay_once": True,
            "received_media_permission16": True, "restart": restarted}


def check_authority(directory: Path) -> dict:
    directory.mkdir()
    for kind in MEDIA_KINDS:
        app, _, identities = fixture({"attachment_dir": str(directory / kind)})
        with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as peer, Peer(endpoint) as bot:
            owner.login("alice")
            peer.login("bob")
            bot.login("studio")
            connect(owner, identities["studio"], permissions=3)
            connection = connections(bot)["connections"][0]
            target = post_media(peer, kind)
            assert observe_media(bot, connection, kind)["events"]
            runtime(app)[kind + "_access"] = False
            delete_single(peer, target)
            assert not media_deletion_events(bot, connection)["events"]
            runtime(app)[kind + "_access"] = True
            visible = post_media(peer, kind)
            delete_single(peer, visible)
            expected = media_deletion_events(bot, connection)
            assert len(expected["events"]) == expected["next_event_id"] == 1
            for blocker, blocked in ((owner, "u_bob"), (peer, "u_alice")):
                target = post_media(peer, kind)
                payload(blocker.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": blocked}), "block_user_ack")
                assert not media_deletion_events(bot, connection)["events"]
                delete_single(peer, target)
                payload(blocker.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": blocked}), "block_user_ack")
                assert media_deletion_events(bot, connection) == expected
            target = post_media(peer, kind)
            paused = payload(update(owner, get(owner), "pause"), "business_bot_chat_response")
            delete_single(peer, target)
            assert not media_deletion_events(bot, connection)["events"]
            resumed = payload(update(owner, paused, "resume"), "business_bot_chat_response")
            expected = {**expected, "pause_revision": resumed["pause_revision"]}
            assert media_deletion_events(bot, connection) == expected
            target = post_media(peer, kind)
            with patch.object(app.business_bots, "execution_enabled", False):
                delete_single(peer, target)
                error(bot.request(MEDIA_DELETION_EVENTS, {"owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "after_event_id": 0, "limit": 30}),
                    "conversation_permission_denied")
            target = post_media(peer, kind)
            app.state.account_features["u_alice"]["premium"] = False
            delete_single(peer, target)
            app.state.account_features["u_alice"]["premium"] = True
            assert media_deletion_events(bot, connection) == expected
            queued = upload_document(peer, conversation_id=CHAT, **media_fixture(kind),
                options={"scheduled_at_ms": int(time.time() * 1000) + 3600_000})
            assert queued["scheduled"]
            delete_single(peer, queued)
            assert media_deletion_events(bot, connection) == expected
            old_connection = connection
            excluded = {"all_except": True, "include_types": [], "include_users": [],
                        "exclude_types": [], "exclude_users": ["u_bob"]}
            connect(owner, identities["studio"], permissions=3, recipients=excluded)
            connection = connections(bot)["connections"][0]
            error(bot.request(MEDIA_DELETION_EVENTS, {"owner_user_id": "u_alice",
                "connection_id": old_connection["connection_id"], "after_event_id": 0, "limit": 30}),
                "conversation_permission_denied")
            delete_single(peer, post_media(peer, kind))
            assert not media_deletion_events(bot, connection)["events"]
    return {"domains": list(MEDIA_KINDS), "per_kind_consent": True, "both_blocks_capture_and_read": True,
            "pause_deployment_premium_recipients_stale": True, "scheduled_media_excluded": True}


def check_two_owners(directory: Path) -> dict:
    directory.mkdir()
    app, _, identities = fixture({"attachment_dir": str(directory / "blobs")})
    app.state.account_features["u_bob"] = {"premium": True}
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as peer, Peer(endpoint) as bot, Peer(endpoint) as other:
        owner.login("alice")
        peer.login("bob")
        bot.login("studio")
        other.login("studio_global")
        connect(owner, identities["studio"], permissions=1)
        connect(peer, identities["studio_global"], permissions=1)
        left, right = connections(bot)["connections"][0], connections(other)["connections"][0]
        shared = post_media(owner, "photo")
        delete_single(owner, shared)
        assert media_deletion_events(bot, left)["events"][0]["message_id"] == shared["message_id"]
        assert media_deletion_events(other, right)["events"][0]["message_id"] == shared["message_id"]
        local = post_media(peer, "file")
        delete_batch(owner, [local], False, "b" * 32)
        assert len(media_deletion_events(bot, left)["events"]) == 2
        assert len(media_deletion_events(other, right)["events"]) == 1
        delete_batch(peer, [local], False, "c" * 32)
        assert len(media_deletion_events(bot, left)["events"]) == len(media_deletion_events(other, right)["events"]) == 2
    return {"global_notifies_both_consenting_owners": True, "local_notifies_only_hiding_owner": True}


def check_legacy(label: str, directory: Path, binary: Path | None, *, fail_save: bool = False) -> dict:
    directory.mkdir()
    options = {"attachment_dir": str(directory / "blobs"),
               "state_file" if label == "json" else "db_file": str(directory / "state")}
    app, registrations, identities = fixture(options)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        connect(owner, identities["studio"], permissions=1)
        for field in MEDIA_FIELDS:
            runtime(app).pop(field)
        app.state.save_runtime_state()
        old_runtime = deepcopy(runtime(app))
        connection = connections(bot)["connections"][0]
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
            assert settings(owner)["media_deletion_events_pending"]
            connect(owner, identities["studio"], permissions=1)
            assert not prune_bot_runtime(app.state.account_features["u_alice"], "unrelated",
                bot_id=identities["studio"], revision=connection["configuration_revision"], conversation_ids={CHAT})
            assert save.call_count == 0 and runtime(app) == old_runtime
        sdk_run(binary, endpoint, directory, {"mode": "media-deletion-events-settings", "username": "alice",
            "expected_media_deletion_events_pending": 1}, "legacy-pending")
        error(bot.request(MEDIA_DELETION_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "after_event_id": 0, "limit": 30}), "conversation_permission_denied")
        target = post_media(owner, "photo")
        delete_single(owner, target)
        assert [runtime(app)[field] for field in MEDIA_FIELDS] == [False, 0, []]
        assert settings(owner)["media_deletion_events_pending"]
        error(bot.request(MEDIA_DELETION_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "after_event_id": 0, "limit": 30}), "conversation_permission_denied")
        if fail_save:
            features = deepcopy(app.state.account_features)
            current = settings(owner)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned media consent fault")):
                error(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST, {
                    "revision": current["revision"],
                    "configuration": {**current["configuration"], "permissions": 3}}), "unknown")
            assert app.state.account_features == features and settings(owner)["media_deletion_events_pending"]
        else:
            connect(owner, identities["studio"], permissions=3)
            connection = connections(bot)["connections"][0]
            assert settings(owner)["media_deletion_events_available"]
            assert not media_deletion_events(bot, connection)["events"]
            target = post_media(owner, "photo")
            delete_single(owner, target)
            assert media_deletion_events(bot, connection)["events"][0]["message_id"] == target["message_id"]
    restored = ServerApplication(**options, business_bot_registrations=registrations, business_bot_execution_enabled=True)
    value = restored.business_bots.get("u_alice")
    assert value["media_deletion_events_pending"] == fail_save
    assert value["media_deletion_events_available"] == (not fail_save)
    if fail_save:
        assert [runtime(restored)[field] for field in MEDIA_FIELDS] == [False, 0, []]
        assert restored.state.account_features == features
    return {"store": label, "GET_noop_prune_no_upgrade": True, "old_fields_preserved": sorted(old_runtime),
            "failed_save_no_upgrade": fail_save, "future_only_after_genuine_change": not fail_save, "object_reload": True}


def check_private_boundaries(directory: Path, binary: Path | None) -> dict:
    directory.mkdir()
    app, _, identities = fixture({"attachment_dir": str(directory / "blobs")})
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        connect(owner, identities["studio"], permissions=1)
        connection = connections(bot)["connections"][0]
        target = post_media(owner, "photo")
        delete_single(owner, target)
        original = deepcopy(app.state.account_features["u_alice"])
        valid = {field: deepcopy(runtime(app)[field]) for field in MEDIA_FIELDS}
        bad_groups = [
            {MEDIA_FIELDS[0]: True}, {MEDIA_FIELDS[1]: 0}, {MEDIA_FIELDS[2]: []},
            {**valid, MEDIA_FIELDS[0]: 1}, {**valid, MEDIA_FIELDS[1]: True},
            {**valid, MEDIA_FIELDS[1]: -1}, {**valid, MEDIA_FIELDS[1]: MAX_RUNTIME_REVISION + 1},
            {**valid, MEDIA_FIELDS[2]: {}}, {**valid, MEDIA_FIELDS[0]: False},
            {**valid, MEDIA_FIELDS[2]: [{**valid[MEDIA_FIELDS[2]][0], "body": "Must not be stored"}]},
            {**valid, MEDIA_FIELDS[2]: [{**valid[MEDIA_FIELDS[2]][0], "message_id": "unobserved"}]},
            {**valid, MEDIA_FIELDS[2]: valid[MEDIA_FIELDS[2]] * 2},
        ]
        for group in bad_groups:
            app.state.account_features["u_alice"] = deepcopy(original)
            for field in MEDIA_FIELDS:
                runtime(app).pop(field)
            runtime(app).update(group)
            error(bot.request(MEDIA_DELETION_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
                "after_event_id": 0, "limit": 30}), "unknown")
        app.state.account_features["u_alice"] = deepcopy(original)
        prune_bot_runtime(app.state.account_features["u_alice"], "unrelated", bot_id=identities["studio"],
                          revision=connection["configuration_revision"], conversation_ids=set())
        gap = media_deletion_events(bot, connection)
        assert gap["next_event_id"] == 1 and not gap["events"] and not gap["has_more"]
        sdk_run(binary, endpoint, directory, {"mode": "media-deletion-events", "owner_user_id": "u_alice",
            "connection_id": connection["connection_id"], "expected_count": 0, "expected_next_event_id": 1,
            "expected_has_more": 0}, "pruned-media-gap")
        app.state.account_features["u_alice"] = deepcopy(original)
        target = post_media(owner, "file")
        runtime(app)["next_media_deletion_event_id"] = MAX_RUNTIME_REVISION
        delete_single(owner, target)
        assert BUSINESS_BOT_RUNTIME_FEATURE not in app.state.account_features["u_alice"]
        assert next(row for row in app.state.conversations[CHAT].messages
                    if row["message_id"] == target["message_id"])["deleted"]
    return {"malformed_private_shapes": len(bad_groups), "pruned_gap_advances": True,
            "trusted_counter_overflow_retires_without_blocking_ordinary_delete": True}


def check_legacy_provider(directory: Path, binary: Path | None, source: Path | None) -> dict:
    if binary is None or source is None:
        return {"exercised": False}
    directory.mkdir()
    ready, release, trace_file = (directory / name for name in ("ready.json", "release", "trace.json"))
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
        process = subprocess.Popen([sys.executable, str(child), str(source.resolve()), str(directory.resolve())],
                                   stdout=log, stderr=subprocess.STDOUT, cwd=source)
        try:
            deadline = time.monotonic() + 20
            while not ready.exists() and time.monotonic() < deadline and process.poll() is None:
                time.sleep(.01)
            assert ready.exists(), "Owned legacy provider did not start"
            endpoint = tuple(json.loads(ready.read_text(encoding="utf-8")))
            with Peer(endpoint) as owner, Peer(endpoint) as bot:
                owner.login("alice")
                bot.login("studio")
                found = payload(owner.request(MessageType.BUSINESS_BOTS_LOOKUP_REQUEST, {"query": "studio"}),
                                "business_bots_lookup_response")
                connect(owner, found["bots"][0]["id"], permissions=1)
                current = settings(owner)
                assert "media_deletion_events_available" not in current and "media_deletion_events_pending" not in current
                connection = connections(bot)["connections"][0]
                sdk_run(binary, endpoint, directory, {"mode": "media-deletion-events-settings", "username": "alice"},
                        "old-provider-absent-media-flags")
                sdk_run(binary, endpoint, directory, {"mode": "media-deletion-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_error": "unsupported_provider"},
                    "old-provider-unknown-media-route")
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
    assert trace.count(MEDIA_DELETION_EVENTS.value) == 1
    assert not any(value.startswith("business_bot") and value.endswith("events_request")
                   and value != MEDIA_DELETION_EVENTS.value for value in trace)
    assert not any(value.startswith("attachment_fetch") for value in trace)
    return {"exercised": True, "source": str(source.resolve()), "child_pid": process.pid,
            "absent_flags_false": True, "unknown_route_unsupported": True, "no_old_or_general_fallback": True}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--legacy-sdk-binary", type=Path)
    parser.add_argument("--legacy-provider-root", type=Path)
    args = parser.parse_args()
    directory = args.evidence_dir.resolve()
    directory.mkdir(parents=True, exist_ok=False)
    proof = {"stores": [], "bot_receipts": []}
    def save_partial() -> None:
        (directory / "partial-proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")

    for label in ("memory", "json", "sqlite"):
        proof["stores"].append(check_store(label, directory / label, args.sdk_binary, args.legacy_sdk_binary))
        save_partial()
        proof["bot_receipts"].append(check_bot_receipts(label, directory / ("bot-" + label), args.sdk_binary))
        save_partial()
        print("[ok] supported-media deletion observations/receipts", label, flush=True)
    proof["legacy"] = [check_legacy(label, directory / ("legacy-" + label), args.sdk_binary)
                       for label in ("json", "sqlite")]
    save_partial()
    proof["failed_consent"] = [check_legacy(label, directory / ("failed-" + label), args.sdk_binary, fail_save=True)
                               for label in ("json", "sqlite")]
    save_partial()
    proof["private_boundaries"] = check_private_boundaries(directory / "private", args.sdk_binary)
    save_partial()
    proof["authority"] = check_authority(directory / "authority")
    save_partial()
    proof["two_owners"] = check_two_owners(directory / "two-owners")
    save_partial()
    proof["legacy_provider"] = check_legacy_provider(directory / "old-provider", args.sdk_binary, args.legacy_provider_root)
    if args.sdk_binary:
        proof["sdk"] = hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest()
    proof["boundary"] = ("Named supported media/registry/Premium/legacy/fault/barrier/counter fixtures. Real TCP/SDK "
        "when supplied, JSON/SQLite new process. ID-only ordinary supported-media removal observations; no native UI, "
        "expiry/history-clear/account-delete/newformats/fullplayback/interoperability or stage acceptance.")
    (directory / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
