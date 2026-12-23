"""ID-only ordinary plaintext removal notices over real TCP and durable Python stores."""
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

from scripts.validate_business_bot_chats import CHAT, connect, get, update
from scripts.validate_business_bot_edits import edit_events, runtime, settings
from scripts.validate_business_bot_execution import child_service, connections, events, fixture, incoming
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, local_server
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.business_bot_runtime import (
    BUSINESS_BOT_RUNTIME_FEATURE, MAX_RUNTIME_REVISION, bot_runtime, prune_bot_runtime,
)
from server.server.protocol import MessageType, ServiceError

DELETION_EVENTS = MessageType.BUSINESS_BOT_DELETION_EVENTS_REQUEST
DELETION_FIELDS = ("deletion_event_access", "next_deletion_event_id", "deletion_events")
OLD_MARKERS = ("photo", "file", "voice", "music", "video", "video_note", "animation", "sticker", "edit")


def deletion_events(bot: Peer, connection: dict, after: int = 0, limit: int = 30) -> dict:
    return payload(bot.request(DELETION_EVENTS, {"owner_user_id": connection["owner_user_id"],
        "connection_id": connection["connection_id"], "after_event_id": after, "limit": limit}),
        "business_bot_deletion_events_response")


def delete_single(peer: Peer, message: dict) -> dict:
    return payload(peer.request(MessageType.MESSAGE_DELETE, {
        "conversation_id": CHAT, "message_id": message["message_id"]}), "message_deleted")


def delete_batch(peer: Peer, messages: list[dict], everyone: bool, request_id: str) -> dict:
    return payload(peer.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {"conversation_id": CHAT,
        "message_ids": [message["message_id"] for message in messages], "for_everyone": everyone,
        "request_id": request_id}), "message_delete_batch_response")


def check_sdk_shapes(app, endpoint: tuple, directory: Path, binary: Path | None, connection: dict) -> dict:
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
    flags = [("root", "deletion_events_available", None), ("root", "deletion_events_available", 1),
             ("root", "deletion_events_pending", True), ("root", "deletion_events_pending", []),
             ("missing", "deletion_events_available", None), ("missing", "deletion_events_pending", None)]
    original = app.dispatch
    for mode, route, cases in (("deletion-events", DELETION_EVENTS, event_cases),
                                ("deletion-events-settings", MessageType.BUSINESS_BOTS_GET_REQUEST, flags)):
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
        with Peer(endpoint) as owner, Peer(endpoint) as bot:
            owner.login("alice")
            bot.login("studio")
            connection = connections(bot)["connections"][0]
            assert settings(owner)["deletion_events_available"]
            assert deletion_events(bot, connection) == expected
            sdk_run(binary, endpoint, directory, {"mode": "deletion-events", "owner_user_id": "u_alice",
                "connection_id": connection["connection_id"], "expected_count": len(expected["events"]),
                "message_id": expected["events"][0]["message_id"],
                "expected_next_event_id": expected["next_event_id"], "expected_has_more": 0},
                "new-process-deletion-events")
        return {"parent_pid": os.getpid(), "child_pid": process.pid, "exact_ID_only_notices": True}
    finally:
        release.set()
        process.join(10)
        assert not process.is_alive() and process.exitcode == 0


def check_store(label: str, directory: Path, binary: Path | None, legacy_sdk: Path | None) -> dict:
    directory.mkdir()
    options = {} if label == "memory" else {
        "state_file" if label == "json" else "db_file": str(directory / "state")}
    app, registrations, identities = fixture(options)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as peer, Peer(endpoint) as bot:
        owner.login("alice")
        peer.login("bob")
        bot.login("studio")
        old = incoming(peer, "Preconnection removal target")
        connect(owner, identities["studio"], permissions=1)
        connection = connections(bot)["connections"][0]
        assert settings(owner)["deletion_events_available"] and not settings(owner)["deletion_events_pending"]
        delete_single(peer, old)
        assert not deletion_events(bot, connection)["events"]
        first = incoming(peer, "Peer single removal")
        second = incoming(owner, "Owner batch removal")
        third = incoming(owner, "Owner-only removal")
        fourth = incoming(peer, "Peer hide does not remove owner view")
        cursor = events(bot, connection)["next_event_id"]
        delete_single(peer, first)
        delete_batch(owner, [second], True, "1" * 32)
        delete_batch(owner, [second], True, "1" * 32)
        delete_batch(owner, [third], False, "2" * 32)
        delete_batch(peer, [fourth], False, "3" * 32)
        expected_ids = [message["message_id"] for message in (first, second, third)]
        page = deletion_events(bot, connection)
        assert [row["message_id"] for row in page["events"]] == expected_ids
        assert [row["event_id"] for row in page["events"]] == [1, 2, 3]
        assert all(set(row) == {"event_id", "conversation_id", "peer_user_id", "message_id"}
                   for row in page["events"])
        assert runtime(app)["next_event_id"] == cursor and runtime(app)["next_edit_event_id"] == 0
        assert not events(bot, connection, after=cursor)["events"] and not edit_events(bot, connection)["events"]
        assert len(events(bot, connection)["events"]) == 1
        first_page = deletion_events(bot, connection, limit=1)
        assert first_page["next_event_id"] == 1 and first_page["has_more"]
        assert deletion_events(bot, connection, after=2)["events"][0]["message_id"] == third["message_id"]
        for fields in ({"after_event_id": True}, {"after_event_id": 4}, {"limit": 0}, {"extra": True}):
            error(bot.request(DELETION_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
                "after_event_id": 0, "limit": 30, **fields}), "invalid_input_payload")
        error(owner.request(DELETION_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "after_event_id": 0, "limit": 30}), "conversation_permission_denied")
        action = {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "conversation_id": CHAT, "pause_revision": get(owner)["pause_revision"],
            "message_ids": [fourth["message_id"]], "request_id": "4" * 32}
        for operation in (MessageType.BUSINESS_BOT_DELETE_MESSAGES_REQUEST,
                          MessageType.BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_REQUEST):
            error(bot.request(operation, action), "conversation_permission_denied")
        error(bot.request(MessageType.BUSINESS_BOT_MARK_READ_REQUEST, {
            **{key: value for key, value in action.items() if key not in ("request_id", "message_ids")},
            "message_id": fourth["message_id"]}), "conversation_permission_denied")
        error(bot.request(MessageType.BUSINESS_BOT_REPLY_REQUEST, {
            **{key: value for key, value in action.items() if key != "message_ids"},
            "text": "Must be denied", "reply_to_message_id": ""}), "conversation_permission_denied")
        snapshot = deepcopy(app.state.account_features)
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
            assert deletion_events(bot, connection) == page and save.call_count == 0
        assert app.state.account_features == snapshot
        sdk_run(binary, endpoint, directory, {"mode": "deletion-events-settings", "username": "alice",
            "expected_deletion_events_available": 1}, "settings")
        sdk_run(binary, endpoint, directory, {"mode": "deletion-events", "owner_user_id": "u_alice",
            "connection_id": connection["connection_id"], "expected_count": 1, "limit": 1,
            "message_id": first["message_id"], "expected_next_event_id": 1, "expected_has_more": 1}, "first-page")
        sdk_run(binary, endpoint, directory, {"mode": "invalid-deletion-events", "owner_user_id": "u_alice",
            "connection_id": connection["connection_id"], "expected_error": "invalid_input_payload"}, "invalid-query")
        sdk_run(legacy_sdk, endpoint, directory, {"mode": "events", "owner_user_id": "u_alice",
            "connection_id": connection["connection_id"], "expected_count": 1}, "accepted329-created-feed")
        shapes = check_sdk_shapes(app, endpoint, directory, binary, connection)
        attached = upload_document(peer, conversation_id=CHAT, filename="not-plaintext.txt",
                                   mime_type="text/plain", contents=b"Canonical file")
        delete_single(peer, attached)
        queued = payload(peer.request(MessageType.MESSAGE_SEND_FORMATTED, {"conversation_id": CHAT,
            "text": "Queued", "formatting": {"spans": [], "blocks": []},
            "scheduled_at_ms": int(time.time() * 1000) + 3600_000}), "message_deliver")
        delete_single(peer, queued)
        assert deletion_events(bot, connection) == page
        for index, everyone in enumerate((True, False), 5):
            target = incoming(owner, "Canonical fault target")
            before_features = deepcopy(app.state.account_features)
            before_rows = deepcopy(app.state.conversations[CHAT].messages)
            before_changes = deepcopy(app.state.conversations[CHAT].changes)
            before_views = deepcopy(app.state.history_views)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned canonical deletion fault")):
                error(owner.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {"conversation_id": CHAT,
                    "message_ids": [target["message_id"]], "for_everyone": everyone,
                    "request_id": str(index) * 32}), "unknown")
            assert app.state.account_features == before_features and app.state.history_views == before_views
            assert app.state.conversations[CHAT].messages == before_rows
            assert app.state.conversations[CHAT].changes == before_changes
            assert deletion_events(bot, connection) == page
        # Give this independent access-denial phase its own session budget;
        # preceding message fixtures must not depend on rate-limit refill time.
        peer.login("bob")
        target = incoming(peer, "Blocked capture target")
        for blocker, blocked in ((owner, "u_bob"), (peer, "u_alice")):
            payload(blocker.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": blocked}), "block_user_ack")
            assert not deletion_events(bot, connection)["events"]
            if not next(row for row in app.state.conversations[CHAT].messages
                        if row["message_id"] == target["message_id"]).get("deleted"):
                delete_single(peer, target)
            payload(blocker.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": blocked}), "block_user_ack")
            assert deletion_events(bot, connection) == page
            target = incoming(peer, "Next blocked capture target")
        connect(owner, identities["studio"], permissions=31)
        old_connection = connection
        connection = connections(bot)["connections"][0]
        error(bot.request(DELETION_EVENTS, {"owner_user_id": "u_alice", "connection_id": old_connection["connection_id"],
            "after_event_id": 0, "limit": 30}), "conversation_permission_denied")
        paused_target = incoming(peer, "Paused target")
        paused = payload(update(owner, get(owner), "pause"), "business_bot_chat_response")
        delete_single(peer, paused_target)
        assert not deletion_events(bot, connection)["events"]
        payload(update(owner, paused, "resume"), "business_bot_chat_response")
        assert runtime(app)["next_deletion_event_id"] == 0
        disabled_target = incoming(peer, "Disabled deployment target")
        with patch.object(app.business_bots, "execution_enabled", False):
            delete_single(peer, disabled_target)
            error(bot.request(DELETION_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
                "after_event_id": 0, "limit": 30}), "conversation_permission_denied")
        premium_target = incoming(peer, "Premium loss target")
        app.state.account_features["u_alice"]["premium"] = False
        delete_single(peer, premium_target)
        app.state.account_features["u_alice"]["premium"] = True
        assert runtime(app)["next_deletion_event_id"] == 0
        excluded = {"all_except": True, "include_types": [], "include_users": [],
                    "exclude_types": [], "exclude_users": ["u_bob"]}
        connect(owner, identities["studio"], permissions=31, recipients=excluded)
        excluded_connection = connections(bot)["connections"][0]
        delete_single(peer, incoming(peer, "Excluded target"))
        assert not deletion_events(bot, excluded_connection)["events"]
        # The final transaction phase uses fresh fixture sessions, retaining real rate limits.
        owner.login("alice")
        peer.login("bob")
        bot.login("studio")
        connect(owner, identities["studio"], permissions=31)
        connection = connections(bot)["connections"][0]
        bot_target = incoming(peer, "Bot received deletion transaction")
        action = {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "conversation_id": CHAT, "pause_revision": get(owner)["pause_revision"],
            "message_ids": [bot_target["message_id"]], "request_id": "a" * 32}
        before_features = deepcopy(app.state.account_features)
        before_rows = deepcopy(app.state.conversations[CHAT].messages)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned Bot deletion fault")):
            error(bot.request(MessageType.BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_REQUEST, action), "unknown")
        assert app.state.account_features == before_features and app.state.conversations[CHAT].messages == before_rows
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
        assert "a" * 32 in runtime(app)["deletions"]
        expected = deletion_events(bot, connection)
        assert len(expected["events"]) == 1 and expected["events"][0]["message_id"] == bot_target["message_id"]
        assert expected["next_event_id"] == 1 and not expected["has_more"]
    restarted = restart(options, registrations, expected, binary, directory) if label != "memory" else None
    return {"store": label, "sdk_shapes": shapes, "restart": restarted,
            "single_batch_owner_hide_peer_hide": True, "ID_only_no_body": True,
            "independent_old_cursors": True, "minimal1_no_action_grant": True,
            "canonical_and_bot_receipt_rollback": True, "concurrent_replay_one_notice": True,
            "blocks_pause_recipients_source_premium": True, "media_and_scheduled_excluded": True}


def check_legacy(directory: Path, binary: Path | None) -> dict:
    directory.mkdir()
    app, _, identities = fixture({})
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        connect(owner, identities["studio"], permissions=511)
        for ceiling in (3, 7, 15, 31, 63, 127, 255, 511):
            value = runtime(app)
            for key in DELETION_FIELDS:
                value.pop(key, None)
            value["activation_permissions"] = ceiling
            for index, name in enumerate(OLD_MARKERS):
                value[name + "_access"] = bool(index % 2)
            previous = deepcopy(value)
            with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
                current = settings(owner)
                assert current["deletion_events_pending"] and not current["deletion_events_available"]
                payload(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST,
                    {"revision": current["revision"], "configuration": current["configuration"]}))
                assert save.call_count == 0
            assert runtime(app) == previous
            features = deepcopy(app.state.account_features["u_alice"])
            prune_bot_runtime(features, "not-a-participant", bot_id=identities["studio"],
                              revision=current["revision"] + 1, conversation_ids={CHAT})
            pruned = features[BUSINESS_BOT_RUNTIME_FEATURE]
            assert not pruned["deletion_event_access"] and pruned["activation_permissions"] == ceiling
            assert all(pruned[name + "_access"] == previous[name + "_access"] for name in OLD_MARKERS)
            sdk_run(binary, endpoint, directory, {"mode": "deletion-events-settings", "username": "alice",
                "expected_deletion_events_pending": 1}, "legacy-settings-" + str(ceiling))
    return {"ceilings": 8, "old_markers_preserved": 9, "GET_noop_prune_no_upgrade": True}


def check_failed_consent(label: str, directory: Path) -> dict:
    directory.mkdir()
    options = {"state_file" if label == "json" else "db_file": str(directory / "state")}
    app, _, identities = fixture(options)
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        connect(owner, identities["studio"], permissions=1)
        for key in DELETION_FIELDS:
            runtime(app).pop(key)
        app.state.save_runtime_state()
        previous = deepcopy(runtime(app))
        current = settings(owner)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned deletion consent fault")):
            error(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST, {"revision": current["revision"],
                "configuration": {**current["configuration"], "permissions": 3}}), "unknown")
        assert runtime(app) == previous and settings(owner)["deletion_events_pending"]
    restored = ServerApplication(**options)
    assert restored.state.account_features["u_alice"][BUSINESS_BOT_RUNTIME_FEATURE] == previous
    return {"store": label, "failed_save_no_upgrade": True, "object_reload": True}


def check_private_boundaries() -> dict:
    app, _, identities = fixture({})
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as peer, Peer(endpoint) as bot:
        owner.login("alice")
        peer.login("bob")
        bot.login("studio")
        connect(owner, identities["studio"], permissions=1)
        connection = connections(bot)["connections"][0]
        target = incoming(peer, "Private shape target")
        delete_single(peer, target)
        original = deepcopy(runtime(app))
        malformed = []
        for key, value in (("deletion_event_access", 1), ("next_deletion_event_id", True),
                           ("next_deletion_event_id", -1), ("next_deletion_event_id", MAX_RUNTIME_REVISION + 1),
                           ("deletion_events", {}), ("deletion_event_access", False)):
            malformed.append({**deepcopy(original), key: value})
        partial = deepcopy(original)
        partial.pop("deletion_events")
        malformed.append(partial)
        for update in ({"event_id": 0}, {"conversation_id": "bad\n"}, {"message_id": "unobserved"}, {"text": "old body"}):
            value = deepcopy(original)
            value["deletion_events"][0].update(update)
            malformed.append(value)
        for value in malformed:
            try:
                bot_runtime({BUSINESS_BOT_RUNTIME_FEATURE: value}, identities["studio"], value["configuration_revision"])
            except ServiceError:
                pass
            else:
                raise AssertionError("Malformed private deletion references accepted")
        features = app.state.account_features["u_alice"]
        prune_bot_runtime(features, "not-a-participant", bot_id=identities["studio"],
                          revision=original["configuration_revision"], conversation_ids=set())
        gap = deletion_events(bot, connection)
        assert not gap["events"] and gap["next_event_id"] == 1 and not gap["has_more"]
        overflow = incoming(owner, "Ordinary deletion survives notification overflow")
        runtime(app)["next_deletion_event_id"] = MAX_RUNTIME_REVISION
        delete_single(owner, overflow)
        assert BUSINESS_BOT_RUNTIME_FEATURE not in app.state.account_features["u_alice"]
        assert next(row for row in app.state.conversations[CHAT].messages
                    if row["message_id"] == overflow["message_id"])["deleted"]
    return {"malformed_private_shapes": len(malformed), "pruned_gap_advances": True,
            "trusted_counter_overflow_retires_without_blocking_ordinary_delete": True}


def check_two_owners() -> dict:
    app, _, identities = fixture({})
    app.state.account_features["u_bob"] = {"premium": True}
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as peer, Peer(endpoint) as bot, Peer(endpoint) as other:
        owner.login("alice")
        peer.login("bob")
        bot.login("studio")
        other.login("studio_global")
        connect(owner, identities["studio"], permissions=1)
        connect(peer, identities["studio_global"], permissions=1)
        left, right = connections(bot)["connections"][0], connections(other)["connections"][0]
        shared = incoming(owner, "Both consenting owners observed")
        delete_single(owner, shared)
        assert deletion_events(bot, left)["events"][0]["message_id"] == shared["message_id"]
        assert deletion_events(other, right)["events"][0]["message_id"] == shared["message_id"]
        local = incoming(peer, "Independent local removals")
        delete_batch(owner, [local], False, "b" * 32)
        assert len(deletion_events(bot, left)["events"]) == 2
        assert len(deletion_events(other, right)["events"]) == 1
        delete_batch(peer, [local], False, "c" * 32)
        assert len(deletion_events(bot, left)["events"]) == len(deletion_events(other, right)["events"]) == 2
    return {"global_notifies_both_consenting_owners": True, "local_notifies_only_hiding_owner": True}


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
            endpoint = tuple(json.loads(ready.read_text()))
            with Peer(endpoint) as owner, Peer(endpoint) as bot:
                owner.login("alice")
                bot.login("studio")
                found = payload(owner.request(MessageType.BUSINESS_BOTS_LOOKUP_REQUEST, {"query": "studio"}),
                                "business_bots_lookup_response")
                connect(owner, found["bots"][0]["id"], permissions=1)
                current = settings(owner)
                assert "deletion_events_available" not in current and "deletion_events_pending" not in current
                connection = connections(bot)["connections"][0]
                sdk_run(binary, endpoint, directory, {"mode": "deletion-events-settings", "username": "alice"},
                        "absent-deletion-flags")
                sdk_run(binary, endpoint, directory, {"mode": "deletion-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_error": "unsupported_provider"},
                    "unknown-deletion-route")
        finally:
            release.write_text("release")
            try:
                process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.terminate()
                process.wait(timeout=10)
                raise
        assert process.returncode == 0
    trace = json.loads(trace_file.read_text())
    assert trace.count(DELETION_EVENTS.value) == 1
    assert MessageType.BUSINESS_BOT_EVENTS_REQUEST.value not in trace
    assert MessageType.BUSINESS_BOT_EDIT_EVENTS_REQUEST.value not in trace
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
    proof = {"stores": []}
    for label in ("memory", "json", "sqlite"):
        proof["stores"].append(check_store(label, directory / label, args.sdk_binary, args.legacy_sdk_binary))
        print("[ok] ID-only deletion observations and canonical transactions", label, flush=True)
    proof["legacy"] = check_legacy(directory / "legacy", args.sdk_binary)
    proof["failed_consent"] = [check_failed_consent(label, directory / ("failed-" + label))
                               for label in ("json", "sqlite")]
    proof["private_boundaries"] = check_private_boundaries()
    proof["two_owners"] = check_two_owners()
    proof["legacy_provider"] = check_legacy_provider(
        directory / "old-provider", args.sdk_binary, args.legacy_provider_root)
    if args.sdk_binary:
        proof["sdk"] = hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest()
    proof["boundary"] = ("Named registry/Premium/history/legacy/fault/time/counter fixtures; actual TCP/SDK when supplied. "
        "Only ordinary plaintext canonical single/batch/owner-hide notifications. No native UI, media/expiry/history-clear/"
        "account-delete notification, external Telegram interoperability or whole-stage acceptance.")
    (directory / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
