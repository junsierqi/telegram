"""Opt-in registered Bot sessions: actual TCP, durable stores and Qt-free SDK."""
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
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_chats import CHAT, connect, get, update
from scripts.validate_business_bots import error, payload, registered_fixture
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.business_bots import BusinessBotsService
from server.server.services.business_bot_chats import BusinessBotChatsService
from server.server.services.business_bot_execution import BusinessBotExecutionService

CONNECTIONS = MessageType.BUSINESS_BOT_CONNECTIONS_REQUEST
EVENTS = MessageType.BUSINESS_BOT_EVENTS_REQUEST
REPLY = MessageType.BUSINESS_BOT_REPLY_REQUEST


def fixture(options: dict) -> tuple:
    app = ServerApplication(**options, business_bot_execution_enabled=True)
    registrations, identities = registered_fixture(app)
    app.business_bots = BusinessBotsService(app.state, registrations=registrations, execution_enabled=True)
    app.business_bot_chats = BusinessBotChatsService(app.state, app.business_bots, app.chat_service)
    app.business_bot_execution = BusinessBotExecutionService(
        app.state, app.business_bots, app.business_bot_chats, app.chat_service, auth=app.auth_service)
    return app, registrations, identities


def connections(bot: Peer) -> dict:
    return payload(bot.request(CONNECTIONS, {"after_owner_user_id": "", "limit": 30}),
                   "business_bot_connections_response")


def events(bot: Peer, connection: dict, after: int = 0, limit: int = 30) -> dict:
    return payload(bot.request(EVENTS, {"owner_user_id": "u_alice",
        "connection_id": connection["connection_id"], "after_event_id": after, "limit": limit}),
        "business_bot_events_response")


def reply_intent(connection: dict, **extra) -> dict:
    return {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
        "conversation_id": CHAT, "pause_revision": connection["pause_revision"],
        "request_id": "owned-reply", "text": "Actual attributed Bot reply", "reply_to_message_id": "", **extra}


def incoming(peer: Peer, text: str) -> dict:
    return payload(peer.request(MessageType.MESSAGE_SEND, {"conversation_id": CHAT, "text": text}),
                   "message_deliver")


def child_service(options: dict, registrations: tuple, ready, release) -> None:
    app = ServerApplication(**options, business_bot_registrations=registrations,
                            business_bot_execution_enabled=True)
    with local_server(app) as endpoint:
        ready.put({"endpoint": endpoint, "pid": os.getpid()})
        if not release.wait(25):
            raise TimeoutError("Owned execution restart fixture was not released")


def restart(options: dict, registrations: tuple, intent: dict, expected: dict) -> dict:
    context = multiprocessing.get_context("spawn")
    ready, release = context.Queue(), context.Event()
    process = context.Process(target=child_service, args=(options, registrations, ready, release))
    process.start()
    try:
        started = ready.get(timeout=20)
        assert started["pid"] == process.pid != os.getpid()
        with Peer(started["endpoint"]) as owner, Peer(started["endpoint"]) as bot:
            owner.login("alice")
            bot.login("studio")
            assert get(owner)["eligible"]
            connection = connections(bot)["connections"][0]
            assert events(bot, connection) == expected
            replay = payload(bot.request(REPLY, intent), "business_bot_reply_response")
            assert replay["replayed"] and replay["message"] is None
        return {"pid": process.pid, "parent_pid": os.getpid(), "events_cohort_receipt": True}
    finally:
        release.set()
        process.join(10)
        assert not process.is_alive() and process.exitcode == 0


def verify_store(label: str, directory: Path) -> dict:
    directory.mkdir()
    options = {} if label == "memory" else {
        "state_file" if label == "json" else "db_file": str(directory / ("state.json" if label == "json" else "state.sqlite3"))}
    app, registrations, identities = fixture(options)
    # Named empty-history private-chat fixture distinguishes configuration cohort from current history.
    app.state.conversations[CHAT].messages.clear()
    recipients = {"all_except": False, "include_types": ["new_chats"], "include_users": [],
                  "exclude_types": [], "exclude_users": []}
    steps = []
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        assert not connections(bot)["connections"]
        connect(owner, identities["studio"], recipients=recipients)
        connection = connections(bot)["connections"][0]
        assert get(owner)["execution_permissions"] == 1
        assert not events(bot, connection)["events"]
        first = incoming(bob, "First actual incoming text")
        assert get(owner)["eligible"] and get(owner)["execution_permissions"] == 3
        page = events(bot, connection, limit=1)
        assert len(page["events"]) == 1 and page["events"][0]["message"]["message_id"] == first["message_id"]
        assert not page["has_more"]
        error(owner.request(CONNECTIONS, {"after_owner_user_id": "", "limit": 30}), "conversation_permission_denied")
        for key, value in (("owner_user_id", "u_bob"), ("connection_id", "business:u_alice:0"),
                           ("after_event_id", True), ("limit", 31)):
            request = {"owner_user_id": "u_alice", "connection_id": connection["connection_id"], "after_event_id": 0, "limit": 30, key: value}
            assert bot.request(EVENTS, request)["type"] == "error"
        error(bot.request(CONNECTIONS, {"after_owner_user_id": "", "limit": 30}, credential=""), "invalid_session")
        steps.append("own registered session, strict scope/schema, no history, stable NewChats cohort")

        payload(owner.request(MessageType.DRAFT_SAVE_REQUEST, {"conversation_id": CHAT,
            "text": "Owner's unfinished text", "reply_to_message_id": first["message_id"]}), "draft_save_response")
        draft = deepcopy(app.drafts_service.get("u_alice", CHAT))
        intent = reply_intent(connection, reply_to_message_id=first["message_id"])
        before_rows = deepcopy(app.state.conversations[CHAT].messages)
        before_features = deepcopy(app.state.account_features)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned canonical send failure")):
            error(bot.request(REPLY, intent), "unknown")
        assert app.state.conversations[CHAT].messages == before_rows
        assert app.state.account_features == before_features
        sent = payload(bot.request(REPLY, intent), "business_bot_reply_response")
        assert not sent["replayed"] and sent["message"]["sender_user_id"] == "u_alice"
        assert sent["message"]["business_bot"]["id"] == identities["studio"]
        delivered = owner.expect_delivery(sent["message_id"])
        assert delivered["business_bot"] == sent["message"]["business_bot"]
        replay = payload(bot.request(REPLY, intent), "business_bot_reply_response")
        assert replay["replayed"] and replay["message"] is None and replay["message_id"] == sent["message_id"]
        error(bot.request(REPLY, {**intent, "text": "Conflicting retry"}), "business_bots_conflict")
        assert len(app.state.conversations[CHAT].messages) == 2
        assert app.drafts_service.get("u_alice", CHAT) == draft
        assert app.state.conversations[CHAT].participant_user_ids == ["u_alice", "u_bob"]
        error(bot.request(MessageType.MESSAGE_SEND, {"conversation_id": CHAT, "text": "Ordinary impersonation"}), "conversation_access_denied")
        steps.append("atomic message/event/receipt rollback, attributed push, retry/conflict, owner draft and membership")

        second = events(bot, connection, page["next_event_id"], 1)
        assert second["events"][0]["message"]["message_id"] == sent["message_id"]
        assert not second["has_more"] and not events(bot, connection, second["next_event_id"])["events"]
        paused = payload(update(owner, get(owner), "pause"), "business_bot_chat_response")
        assert not events(bot, connection)["events"]
        error(bot.request(REPLY, {**intent, "pause_revision": paused["pause_revision"]}), "conversation_permission_denied")
        resumed = payload(update(owner, paused, "resume"), "business_bot_chat_response")
        error(bot.request(REPLY, intent), "business_bots_conflict")
        intent["pause_revision"] = resumed["pause_revision"]
        app.state.account_features["u_alice"]["premium"] = False
        assert not connections(bot)["connections"]
        error(bot.request(REPLY, intent), "conversation_permission_denied")
        app.state.account_features["u_alice"]["premium"] = True
        registration = app.business_bots._registrations.pop(identities["studio"])
        error(bot.request(REPLY, intent), "conversation_permission_denied")
        app.business_bots._registrations[identities["studio"]] = registration
        row = app.state.conversations[CHAT].messages[0]
        created = row["created_at_ms"]
        row["created_at_ms"] = 1
        assert get(owner)["execution_permissions"] == 1
        error(bot.request(REPLY, {**intent, "request_id": "expired"}), "conversation_permission_denied")
        row["created_at_ms"] = created
        steps.append("pagination, pause/revision, Premium/source revocation and recent-incoming requirement")
        persisted = events(bot, connection)
        app.state.save_runtime_state()
    restarted = restart(options, registrations, intent, persisted) if options else None
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        removed = payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
        assert not removed["eligible"]
        error(bot.request(REPLY, intent), "conversation_permission_denied")
        connect(owner, "")
        assert not connections(bot)["connections"]
        connect(owner, identities["studio"], recipients=recipients)
        replacement = connections(bot)["connections"][0]
        assert replacement["connection_id"] != intent["connection_id"]
        assert not events(bot, replacement)["events"]
        error(bot.request(REPLY, intent), "conversation_permission_denied")
    steps.append("remove/disconnect/reconnect retire old connection and preconnection events")
    return {"store": label, "steps": steps, "restart": restarted}


def verify_boundaries(directory: Path) -> dict:
    directory.mkdir()
    app, registrations, identities = fixture({})
    # Default-disabled legacy configuration must not become executable at startup.
    app.business_bots.execution_enabled = False
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        saved = connect(owner, identities["studio"])
        assert not saved["execution_available"]
        app.business_bots.execution_enabled = True
        legacy = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
        assert legacy["execution_reconnect_required"] and not legacy["execution_available"]
        assert connect(owner, identities["studio"])["execution_reconnect_required"]
        assert connect(owner, identities["studio"], permissions=1)["execution_permissions"] == 1
    dropped = []

    def configure(server) -> None:
        dropped.append(drop_first_reply(server,
            lambda result: result.get("type") == "business_bot_reply_response",
            "message_id"))

    with local_server(app, configure) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bob:
        owner.login("alice")
        bob.login("bob")
        connect(owner, identities["studio"], permissions=3)
        incoming(bob, "Incoming before lost reply")
        with Peer(endpoint) as bot:
            bot.login("studio")
            connection = connections(bot)["connections"][0]
            intent = reply_intent(connection, request_id="lost-owned-reply")
            bot.socket.settimeout(0.4)
            try:
                bot.request(REPLY, intent)
            except TimeoutError:
                pass
            else:
                raise AssertionError("Expected real lost reply frame")
        assert len(dropped[0]) == 1
        count = len(app.state.conversations[CHAT].messages)
        with Peer(endpoint) as bot:
            bot.login("studio")
            result = payload(bot.request(REPLY, intent), "business_bot_reply_response")
            assert result["replayed"] and result["message"] is None
            assert result["message_id"] == dropped[0][0]
        assert count == len(app.state.conversations[CHAT].messages)
        # Two independently authenticated devices race the same actual command.
        gate = threading.Barrier(2)
        results, failures = [], []

        def send_race() -> None:
            try:
                with Peer(endpoint) as bot:
                    bot.login("studio")
                    gate.wait(timeout=5)
                    results.append(payload(bot.request(REPLY, {**intent, "request_id": "race-owned-reply"}),
                                           "business_bot_reply_response"))
            except BaseException as exception:
                failures.append(repr(exception))

        workers = [threading.Thread(target=send_race) for _ in range(2)]
        for worker in workers:
            worker.start()
        for worker in workers:
            worker.join(10)
        assert not failures and not any(worker.is_alive() for worker in workers), failures
        assert len(results) == 2 and results[0]["message_id"] == results[1]["message_id"]
        assert sorted(result["replayed"] for result in results) == [False, True]
        assert count + 1 == len(app.state.conversations[CHAT].messages)
        # Current visible canonical data gates reads, while receipts never resurrect deleted payload.
        deleted = owner.request(MessageType.MESSAGE_DELETE, {"conversation_id": CHAT,
            "message_id": results[0]["message_id"]})
        assert deleted["type"] == "message_deleted", deleted
        with Peer(endpoint) as bot:
            bot.login("studio")
            result = payload(bot.request(REPLY, {**intent, "request_id": "race-owned-reply"}),
                             "business_bot_reply_response")
            assert result["replayed"] and result["message"] is None
            assert all(item["message"]["message_id"] != results[0]["message_id"]
                       for item in events(bot, connection)["events"])
        # Ordinary sender-supplied attribution is ignored by the established public send path.
        forged = payload(owner.request(MessageType.MESSAGE_SEND, {"conversation_id": CHAT,
            "text": "Owner normal message", "business_bot": {"id": identities["studio"],
                "name": "Forged", "username": "studio"}}), "message_deliver")
        assert forged.get("business_bot") is None
        before_features = deepcopy(app.state.account_features)
        before_rows = deepcopy(app.state.conversations[CHAT].messages)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned cleanup failure")):
            error(bob.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "bob_pw"}), "unknown")
        assert app.state.account_features == before_features
        assert app.state.conversations[CHAT].messages == before_rows
        assert bob.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "bob_pw"})["type"] == "account_delete_response"
        runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
        assert not runtime["events"] and not runtime["receipts"]
        assert "u_bob" not in runtime["existing_users"]
        with Peer(endpoint) as bot:
            bot.login("studio")
            assert bot.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "studio_pw"})["type"] == "account_delete_response"
        assert "business_bot_runtime" not in app.state.account_features["u_alice"]
    return {"default_off_legacy_reconnect": True, "lost_reply_frames": len(dropped[0]),
        "concurrent_devices_single_message": True, "deleted_receipt_payload_null": True,
        "ordinary_send_cannot_forge_author": True}


def verify_sdk(binary: Path, directory: Path) -> dict:
    directory.mkdir()
    app, _, identities = fixture({})
    original = app.dispatch
    variant = [None]
    target = [""]
    witnessed = []
    requests = []

    def dispatch(message: dict, **kwargs) -> dict:
        result = original(message, **kwargs)
        if message.get("type", "").startswith("business_bot_"):
            requests.append(message["type"])
        if variant[0] is not None and result.get("type") == target[0]:
            result = deepcopy(result)
            variant[0](result)
            witnessed.append(message["type"])
        return result

    counter = [0]

    def run(endpoint: tuple, scenario: dict) -> None:
        counter[0] += 1
        stem = f"{counter[0]:03d}-{scenario['mode']}"
        input_file = directory / (stem + ".json")
        input_file.write_text(json.dumps(scenario, ensure_ascii=False), encoding="utf-8")
        result = subprocess.run([str(binary.resolve()), str(endpoint[1]), str(input_file.resolve())],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
        (directory / (stem + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (stem, result.returncode, result.stderr[-1200:])

    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bob, Peer(endpoint) as bot, patch.object(app, "dispatch", side_effect=dispatch):
        owner.login("alice")
        bob.login("bob")
        bot.login("studio")
        connect(owner, identities["studio"])
        connection = connections(bot)["connections"][0]
        incoming_message = incoming(bob, "Actual SDK incoming")
        scope = {"owner_user_id": "u_alice", "connection_id": connection["connection_id"]}
        run(endpoint, {"mode": "connections", **scope, "expected_count": 1})
        run(endpoint, {"mode": "events", **scope, "expected_count": 1,
                       "message_id": incoming_message["message_id"], "expected_text": incoming_message["text"]})
        run(endpoint, {"mode": "owner-policy", "username": "alice", "conversation_id": CHAT,
                       "expected_mask": 3, "expected_chat_mask": 3})
        baseline_requests = len(requests)
        run(endpoint, {"mode": "local", **scope})
        assert len(requests) == baseline_requests
        base_version = app.state.conversations[CHAT].change_seq
        reply = {"mode": "reply", **reply_intent(connection, request_id="sdk-fresh", text="SDK Bot text")}
        run(endpoint, reply)
        sent = app.state.conversations[CHAT].messages[-1]
        run(endpoint, {**reply, "expected_replayed": 1})
        run(endpoint, {"mode": "owner-history", "username": "alice", "conversation_id": CHAT,
            "message_id": sent["message_id"], "bot_user_id": identities["studio"],
            "base_version": base_version, "cursor_message_id": incoming_message["message_id"]})
        healthy = 7
        variants = []
        for mode, response, fields in (
            ("connections", "business_bot_connections_response", ("bot_user_id", "connections", "has_more", "next_owner_user_id")),
            ("events", "business_bot_events_response", ("events", "next_event_id", "has_more", "connection_id", "owner_user_id")),
            ("reply", "business_bot_reply_response", ("message", "message_id", "request_id", "replayed", "bot_user_id"))):
            for field in fields:
                variants.append((mode, response, lambda r, key=field: r["payload"].pop(key)))
            variants.extend((mode, response, edit) for edit in (
                lambda r: r.__setitem__("actor_user_id", "u_bob"),
                lambda r: r.__setitem__("session_id", "owned-wrong-session"),
                lambda r: r["payload"].__setitem__("bot_user_id", "u_bob")))
        variants.extend([
            ("events", "business_bot_events_response", lambda r: r["payload"]["events"][0]["message"].__setitem__("business_bot", {"id": "x"})),
            ("connections", "business_bot_connections_response", lambda r: r["payload"]["connections"][0].__setitem__("execution_permissions", 8)),
        ])
        for index, (mode, response, edit) in enumerate(variants):
            target[0], variant[0] = response, edit
            before = len(witnessed)
            scenario = {"mode": mode, **scope, "expected_error": "bad_response"}
            if mode == "reply":
                scenario.update(reply_intent(connection, request_id=f"malformed-committed-{index}"))
                count_before = len(app.state.conversations[CHAT].messages)
            run(endpoint, scenario)
            assert len(witnessed) == before + 1
            variant[0] = None
            if mode == "reply":
                assert len(app.state.conversations[CHAT].messages) == count_before + 1
                run(endpoint, {**scenario, "expected_error": "", "expected_replayed": 1})
        run(endpoint, {"mode": "connections", **scope, "expected_count": 1})
    return {"batches": counter[0], "healthy_controls": healthy + 1,
        "witnessed_malformed": len(witnessed), "local_invalid_domain_requests": 0,
        "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest()}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=True)
    result = {"stores": [verify_store(label, args.evidence_dir / label)
                         for label in ("memory", "json", "sqlite")]}
    result["boundaries"] = verify_boundaries(args.evidence_dir / "boundaries")
    if args.sdk_binary:
        result["sdk"] = verify_sdk(args.sdk_binary, args.evidence_dir / "sdk")
    (args.evidence_dir / "proof.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
