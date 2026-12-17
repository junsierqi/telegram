"""Ordinary plaintext edit observations: actual TCP, durable stores and optional Qt-free SDK."""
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
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_chats import CHAT, connect, get, update
from scripts.validate_business_bot_execution import child_service, connections, events, fixture, incoming
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, local_server
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.business_bot_runtime import BUSINESS_BOT_RUNTIME_FEATURE, prune_bot_runtime
from server.server.protocol import MessageType

EDIT_EVENTS = MessageType.BUSINESS_BOT_EDIT_EVENTS_REQUEST
EDIT_FIELDS = ("edit_access", "next_edit_event_id", "edit_events")
OLD_MARKERS = ("photo", "file", "voice", "music", "video", "video_note", "animation", "sticker")


def edit_events(bot: Peer, connection: dict, after: int = 0, limit: int = 30) -> dict:
    return payload(bot.request(EDIT_EVENTS, {"owner_user_id": "u_alice",
        "connection_id": connection["connection_id"], "after_event_id": after, "limit": limit}),
        "business_bot_edit_events_response")


def edit(peer: Peer, message: dict, text: str, formatting: dict | None = None) -> dict:
    body = {"conversation_id": CHAT, "message_id": message["message_id"], "text": text}
    if formatting is not None:
        body["formatting"] = formatting
    return payload(peer.request(MessageType.MESSAGE_EDIT_FORMATTED if formatting is not None else MessageType.MESSAGE_EDIT,
                                body), "message_edited")


def runtime(app) -> dict:
    return app.state.account_features["u_alice"][BUSINESS_BOT_RUNTIME_FEATURE]


def settings(owner: Peer) -> dict:
    return payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))


def check_sdk_shapes(app, endpoint: tuple, directory: Path, binary: Path | None, connection: dict) -> dict:
    if binary is None:
        return {"exercised": False}
    event_cases = [
        ("root", "extra", True), ("root", "next_event_id", True), ("root", "next_event_id", -1),
        ("root", "has_more", 1), ("root", "bot_user_id", "u_bob"),
        ("root", "owner_user_id", "u_bob"), ("root", "connection_id", "stale"),
        ("event", "extra", True), ("event", "event_id", 0), ("event", "conversation_id", "bad\n"),
        ("event", "peer_user_id", "u_alice"), ("message", "sender_user_id", "u_studio"),
        ("message", "text", "x" * 4097), ("message", "extra", "private"),
        ("late-message", "text", 42), ("envelope", "actor_user_id", "u_bob"),
        ("envelope", "session_id", "foreign"), ("envelope", "type", "profile_response"),
    ]
    flags = [("root", "edit_access_available", None), ("root", "edit_access_available", 1),
             ("root", "edit_access_pending", True), ("root", "edit_access_pending", []),
             ("missing", "edit_access_available", None), ("missing", "edit_access_pending", None)]
    original = app.dispatch
    for mode, route, mutations in (("edit-events", EDIT_EVENTS, event_cases),
                                    ("edit-settings", MessageType.BUSINESS_BOTS_GET_REQUEST, flags)):
        for index, (scope, key, value) in enumerate(mutations):
            witnessed = []

            def corrupted(request, **kwargs):
                response = original(request, **kwargs)
                if request.get("type") == route.value:
                    assert response["type"] != "error"
                    response = deepcopy(response)
                    body = response["payload"]
                    target = body
                    if scope in ("event", "message", "late-message"):
                        if scope == "late-message":
                            first = deepcopy(body["events"][0])
                            second = deepcopy(first)
                            second["event_id"] = first["event_id"] + 1
                            body["events"] = [first, second]
                            body["next_event_id"] = max(body["next_event_id"], second["event_id"])
                        target = body["events"][-1 if scope == "late-message" else 0]
                        if scope != "event":
                            target = target["message"]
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
                    "username": "alice" if mode == "edit-settings" else "studio",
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
            assert settings(owner)["edit_access_available"]
            assert edit_events(bot, connection) == expected
            sdk_run(binary, endpoint, directory, {"mode": "edit-events", "owner_user_id": "u_alice",
                "connection_id": connection["connection_id"], "expected_count": len(expected["events"]),
                "expected_next_event_id": expected["next_event_id"], "expected_has_more": int(expected["has_more"])},
                "new-process-edit-events")
        return {"parent_pid": os.getpid(), "child_pid": process.pid, "exact_edit_references_and_current_text": True}
    finally:
        release.set()
        process.join(10)
        assert not process.is_alive() and process.exitcode == 0


def check_store(label: str, directory: Path, binary: Path | None, legacy_sdk: Path | None) -> dict:
    directory.mkdir()
    options = {} if label == "memory" else {
        "state_file" if label == "json" else "db_file": str(directory / ("state.json" if label == "json" else "state.sqlite3"))}
    app, registrations, identities = fixture(options)
    app.state.conversations[CHAT].messages.clear()
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as peer:
        owner.login("alice")
        bot.login("studio")
        peer.login("bob")
        old = incoming(peer, "Preconnection plaintext")
        connect(owner, identities["studio"], permissions=1)
        connection = connections(bot)["connections"][0]
        assert settings(owner)["edit_access_available"] and not settings(owner)["edit_access_pending"]
        edit(peer, old, "Preconnection edit stays outside observations")
        assert not edit_events(bot, connection)["events"]
        first = incoming(peer, "Original peer text")
        created_cursor = events(bot, connection)["next_event_id"]
        edit(peer, first, "First edited peer text Ω🙂\nSecond line")
        page = edit_events(bot, connection)
        assert len(page["events"]) == 1 and page["next_event_id"] == 1
        assert page["events"][0]["message"]["message_id"] == first["message_id"]
        assert not events(bot, connection, after=created_cursor)["events"]
        second = incoming(owner, "Original owner text")
        edit(owner, second, "Owner edited text")
        edit(peer, first, "Current peer text Ω🙂")
        formatting = {"spans": [{"offset": 0, "length": 7, "tags": "**"}], "blocks": []}
        edit(peer, first, "Current peer text Ω🙂", formatting)
        page = edit_events(bot, connection)
        assert [item["event_id"] for item in page["events"]] == [1, 2, 3, 4]
        assert [item["message"]["text"] for item in page["events"]] == [
            "Current peer text Ω🙂", "Owner edited text", "Current peer text Ω🙂", "Current peer text Ω🙂"]
        assert all(len(item["message"]) == 6 for item in page["events"])
        edit(peer, first, "Current peer text Ω🙂", formatting)
        assert edit_events(bot, connection) == page
        first_page = edit_events(bot, connection, limit=1)
        assert first_page["next_event_id"] == 1 and first_page["has_more"]
        assert edit_events(bot, connection, after=3)["events"][0]["event_id"] == 4
        before = deepcopy(runtime(app))
        body_before = deepcopy(app.state.conversations[CHAT].messages)
        sequence = app.state.conversations[CHAT].change_seq
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned edit-save failure")):
            error(peer.request(MessageType.MESSAGE_EDIT, {"conversation_id": CHAT,
                "message_id": first["message_id"], "text": "Must roll back"}), "unknown")
        assert runtime(app) == before and app.state.conversations[CHAT].messages == body_before
        assert app.state.conversations[CHAT].change_seq == sequence and edit_events(bot, connection) == page
        error(owner.request(EDIT_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "after_event_id": 0, "limit": 30}), "conversation_permission_denied")
        for fields in ({"after_event_id": True}, {"after_event_id": 5}, {"limit": 0}, {"extra": True}):
            error(bot.request(EDIT_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
                "after_event_id": 0, "limit": 30, **fields}), "invalid_input_payload")
        error(update(owner, get(owner), "pause"), "conversation_permission_denied")
        pause_revision = get(owner)["pause_revision"]
        error(bot.request(MessageType.BUSINESS_BOT_MARK_READ_REQUEST, {"owner_user_id": "u_alice",
            "connection_id": connection["connection_id"], "pause_revision": pause_revision,
            "conversation_id": CHAT, "message_id": first["message_id"]}), "conversation_permission_denied")
        error(bot.request(MessageType.BUSINESS_BOT_REPLY_REQUEST, {"owner_user_id": "u_alice",
            "connection_id": connection["connection_id"], "pause_revision": pause_revision,
            "conversation_id": CHAT, "request_id": "edit-does-not-grant-reply", "text": "Must be denied",
            "reply_to_message_id": first["message_id"]}), "conversation_permission_denied")
        features_before = deepcopy(app.state.account_features)
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
            assert edit_events(bot, connection) == page
            assert save.call_count == 0
        assert app.state.account_features == features_before
        sdk_run(binary, endpoint, directory, {"mode": "edit-settings", "username": "alice",
            "expected_edit_available": 1}, "settings")
        sdk_run(binary, endpoint, directory, {"mode": "edit-events", "owner_user_id": "u_alice",
            "connection_id": connection["connection_id"], "expected_count": 1, "limit": 1,
            "message_id": first["message_id"], "expected_text": "Current peer text Ω🙂",
            "expected_next_event_id": 1, "expected_has_more": 1}, "first-page")
        sdk_run(legacy_sdk, endpoint, directory, {"mode": "events", "owner_user_id": "u_alice",
            "connection_id": connection["connection_id"], "expected_count": 2}, "accepted328-created-feed")
        shapes = check_sdk_shapes(app, endpoint, directory, binary, connection)
        attached = upload_document(peer, conversation_id=CHAT, filename="caption.txt", mime_type="text/plain", contents=b"Canonical file")
        edit(peer, attached, "Attachment caption is separate")
        queued = payload(peer.request(MessageType.MESSAGE_SEND_FORMATTED, {"conversation_id": CHAT,
            "text": "Queued", "formatting": {"spans": [], "blocks": []},
            "scheduled_at_ms": int(time.time() * 1000) + 3600_000}), "message_deliver")
        assert queued["scheduled"]
        edit(peer, queued, "Edited queued text")
        assert edit_events(bot, connection) == page
        payload(owner.request(MessageType.MESSAGE_DELETE, {"conversation_id": CHAT,
            "message_id": second["message_id"]}), "message_deleted")
        assert [item["event_id"] for item in edit_events(bot, connection)["events"]] == [1, 3, 4]
        for blocker, target in ((owner, "u_bob"), (peer, "u_alice")):
            payload(blocker.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": target}), "block_user_ack")
            edit(peer, first, "Ordinary edit while blocked by " + target)
            assert runtime(app)["next_edit_event_id"] == 4
            assert not edit_events(bot, connection)["events"]
            payload(blocker.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": target}), "block_user_ack")
        payload(owner.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {"conversation_id": CHAT,
            "message_ids": [first["message_id"]], "for_everyone": False, "request_id": "a" * 32}),
            "message_delete_batch_response")
        edit(peer, first, "Edit hidden from owner")
        assert runtime(app)["next_edit_event_id"] == 4 and not edit_events(bot, connection)["events"]
        excluded = {"all_except": True, "include_types": [], "include_users": [],
                    "exclude_types": [], "exclude_users": ["u_bob"]}
        connect(owner, identities["studio"], permissions=3, recipients=excluded)
        excluded_connection = connections(bot)["connections"][0]
        unselected = incoming(peer, "Excluded recipient")
        edit(peer, unselected, "Excluded recipient edited text")
        assert not edit_events(bot, excluded_connection)["events"] and runtime(app)["next_edit_event_id"] == 0
        connect(owner, identities["studio"], permissions=3)
        stale = connection
        connection = connections(bot)["connections"][0]
        error(bot.request(EDIT_EVENTS, {"owner_user_id": "u_alice", "connection_id": stale["connection_id"],
            "after_event_id": 0, "limit": 30}), "conversation_permission_denied")
        edit(peer, first, "Prior incarnation remains unobserved")
        assert not edit_events(bot, connection)["events"]
        observed = incoming(peer, "New incarnation message")
        edit(peer, observed, "Current incarnation edit")
        paused = payload(update(owner, get(owner), "pause"), "business_bot_chat_response")
        edit(peer, observed, "Edited while paused")
        assert runtime(app)["next_edit_event_id"] == 1 and not edit_events(bot, connection)["events"]
        payload(update(owner, paused, "resume"), "business_bot_chat_response")
        with patch.object(app.business_bots, "execution_enabled", False):
            edit(peer, observed, "Edited with deployment disabled")
            assert runtime(app)["next_edit_event_id"] == 1
            error(bot.request(EDIT_EVENTS, {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
                "after_event_id": 0, "limit": 30}), "conversation_permission_denied")
        app.state.account_features["u_alice"]["premium"] = False
        edit(peer, observed, "Edited without owner Premium")
        assert runtime(app)["next_edit_event_id"] == 1
        app.state.account_features["u_alice"]["premium"] = True
        edit(peer, observed, "Final durable current text")
        expected = edit_events(bot, connection)
        assert [item["event_id"] for item in expected["events"]] == [1, 2]
        assert all(item["message"]["text"] == "Final durable current text" for item in expected["events"])
    restarted = restart(options, registrations, expected, binary, directory) if label != "memory" else None
    print("[ok] edit events, authority, rollback and current-text projection", label, flush=True)
    return {"store": label, "sdk_shapes": shapes, "restart": restarted,
            "old_created_cursor_unchanged": True, "format_only_and_noop": True,
            "atomic_save_rollback": True, "deleted_hidden_filtered": True,
            "scope_pause_blocks_source_premium": True, "queued_and_caption_excluded": True,
            "both_blocks_and_hidden_capture_denied": True, "recipient_exclusion": True,
            "minimal1_denies_reply_and_mark_read": True}


def check_legacy(directory: Path, binary: Path | None) -> dict:
    directory.mkdir()
    app, _, identities = fixture({})
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        connect(owner, identities["studio"], permissions=511)
        for ceiling in (3, 7, 15, 31, 63, 127, 255, 511):
            value = runtime(app)
            for key in EDIT_FIELDS:
                value.pop(key, None)
            value["activation_permissions"] = ceiling
            for index, name in enumerate(OLD_MARKERS):
                value[name + "_access"] = bool(index % 2)
            previous = deepcopy(value)
            with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
                current = settings(owner)
                assert not current["edit_access_available"] and current["edit_access_pending"]
                payload(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST,
                    {"revision": current["revision"], "configuration": current["configuration"]}))
                assert save.call_count == 0
            assert runtime(app) == previous
            features = deepcopy(app.state.account_features["u_alice"])
            prune_bot_runtime(features, "not-a-participant", bot_id=identities["studio"],
                              revision=current["revision"] + 1, conversation_ids={CHAT})
            pruned = features[BUSINESS_BOT_RUNTIME_FEATURE]
            assert not pruned["edit_access"] and pruned["activation_permissions"] == ceiling
            assert all(pruned[name + "_access"] == previous[name + "_access"] for name in OLD_MARKERS)
            sdk_run(binary, endpoint, directory, {"mode": "edit-settings", "username": "alice",
                "expected_edit_pending": 1}, "legacy-settings-" + str(ceiling))
    return {"ceilings": 8, "old_markers_preserved": 8, "GET_noop_prune_no_upgrade": True}


def check_failed_consent(label: str, directory: Path) -> dict:
    directory.mkdir()
    options = {"state_file" if label == "json" else "db_file": str(directory / "state")}
    app, _, identities = fixture(options)
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        connect(owner, identities["studio"], permissions=1)
        for key in EDIT_FIELDS:
            runtime(app).pop(key)
        app.state.save_runtime_state()
        previous = deepcopy(runtime(app))
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned consent-save failure")):
            error(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST, {
                "revision": settings(owner)["revision"],
                "configuration": {**settings(owner)["configuration"], "permissions": 3}}), "unknown")
        assert runtime(app) == previous and settings(owner)["edit_access_pending"]
    restored = ServerApplication(**options)
    assert restored.state.account_features["u_alice"][BUSINESS_BOT_RUNTIME_FEATURE] == previous
    return {"store": label, "failed_save_no_upgrade": True, "object_reload": True}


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
                assert "edit_access_available" not in current and "edit_access_pending" not in current
                connection = connections(bot)["connections"][0]
                sdk_run(binary, endpoint, directory, {"mode": "edit-settings", "username": "alice"}, "absent-edit-flags")
                sdk_run(binary, endpoint, directory, {"mode": "edit-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_error": "unsupported_provider"},
                    "unknown-edit-route")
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
    assert trace.count(EDIT_EVENTS.value) == 1 and MessageType.BUSINESS_BOT_EVENTS_REQUEST.value not in trace
    assert not any(value.startswith("attachment_fetch") for value in trace)
    return {"exercised": True, "source": str(source.resolve()), "child_pid": process.pid,
            "absent_flags_false": True, "unknown_route_unsupported": True, "no_created_or_general_fallback": True}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--legacy-sdk-binary", type=Path)
    parser.add_argument("--legacy-provider-root", type=Path)
    args = parser.parse_args()
    directory = args.evidence_dir.resolve()
    directory.mkdir(parents=True, exist_ok=False)
    proof = {"stores": [check_store(label, directory / label, args.sdk_binary, args.legacy_sdk_binary)
                        for label in ("memory", "json", "sqlite")],
             "legacy": check_legacy(directory / "legacy", args.sdk_binary),
             "failed_consent": [check_failed_consent(label, directory / ("failed-" + label)) for label in ("json", "sqlite")],
             "legacy_provider": check_legacy_provider(directory / "old-provider", args.sdk_binary, args.legacy_provider_root),
             "boundary": "Registry/Premium/history/fault fixtures named; actual TCP and SDK when supplied. No native UI, rich edit payload, deletion notifications, external Telegram interoperability or whole-stage acceptance."}
    if args.sdk_binary:
        proof["sdk"] = hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest()
    (directory / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
    print("[ok] ordinary plaintext edit observations and durable current-authority projection", flush=True)


if __name__ == "__main__":
    main()
