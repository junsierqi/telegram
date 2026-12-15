"""Actual owner-only bot chat controls. No delegated bot actions are claimed."""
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
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bots import configuration, error, payload, registered_fixture
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.business_bot_chats import BusinessBotChatsService
from server.server.services.business_bots import (
    BUSINESS_BOT_CHATS_FEATURE, BusinessBotsService,
)
from server.server.state import ConversationRecord

GET = MessageType.BUSINESS_BOT_CHAT_GET_REQUEST
UPDATE = MessageType.BUSINESS_BOT_CHAT_UPDATE_REQUEST
CHAT = "conv_alice_bob"


def fixture(options: dict) -> tuple[ServerApplication, tuple, dict]:
    app = ServerApplication(**options)
    registrations, identities = registered_fixture(app)
    app.business_bots = BusinessBotsService(app.state, registrations=registrations)
    app.business_bot_chats = BusinessBotChatsService(app.state, app.business_bots, app.chat_service)
    return app, registrations, identities


def get(peer: Peer, conversation: str = CHAT) -> dict:
    return payload(peer.request(GET, {"conversation_id": conversation}), "business_bot_chat_response")


def update(peer: Peer, current: dict, action: str) -> dict:
    return peer.request(UPDATE, {"conversation_id": current["conversation_id"], "action": action,
        "configuration_revision": current["configuration_revision"], "pause_revision": current["pause_revision"]})


def connect(owner: Peer, bot: str, *, permissions: int = 3, recipients: dict | None = None) -> dict:
    current = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
    desired = configuration(bot, permissions=permissions if bot else 1)
    if recipients is not None:
        desired["recipients"] = recipients
    return payload(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST,
        {"revision": current["revision"], "configuration": desired}))


def child_service(options: dict, registrations: tuple, ready, release) -> None:
    try:
        app = ServerApplication(**options, business_bot_registrations=registrations)
        with local_server(app) as endpoint:
            ready.put({"endpoint": endpoint, "pid": os.getpid()})
            if not release.wait(25):
                raise TimeoutError("Owned restart fixture was not released")
    except BaseException as exception:
        ready.put({"error": repr(exception)})
        raise


def restart(options: dict, registrations: tuple, expected: dict) -> dict:
    context = multiprocessing.get_context("spawn")
    ready, release = context.Queue(), context.Event()
    process = context.Process(target=child_service, args=(options, registrations, ready, release))
    process.start()
    try:
        started = ready.get(timeout=20)
        assert "error" not in started and started["pid"] == process.pid != os.getpid(), started
        with Peer(started["endpoint"]) as owner:
            owner.login("alice")
            assert get(owner) == expected
        return {"service_pid": process.pid, "parent_pid": os.getpid(), "actual_tcp_read": True}
    finally:
        release.set()
        process.join(10)
        assert not process.is_alive() and process.exitcode == 0, "Owned restart service did not exit cleanly"


def verify_store(label: str, directory: Path) -> dict:
    directory.mkdir()
    options = {} if label == "memory" else {
        "state_file" if label == "json" else "db_file": str(directory / ("state.json" if label == "json" else "state.sqlite3"))}
    app, registrations, identities = fixture(options)
    steps = []
    original_rows = deepcopy(app.state.conversations[CHAT].messages)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as second, Peer(endpoint) as bob:
        owner.login("alice")
        second.login("alice")
        bob.login("bob")
        empty = get(owner)
        assert not empty["eligible"] and not empty["paused"] and empty["current_bot"] is None
        assert empty["execution_available"] is False and empty["pause_revision"] == 0
        connect(owner, identities["studio"])
        assert any(item["type"] == "business_bots_changed" for item in owner.pending), "Origin observer was not invalidated"
        current = get(owner)
        assert current["eligible"] and current["can_pause"] and current["can_remove"]
        assert current["user_id"] == "u_alice" and current["peer_user_id"] == "u_bob"
        assert get(bob)["bot_id"] == ""
        before = deepcopy(app.state.account_features)
        invalid = [None, {}, {"conversation_id": CHAT, "actor_user_id": "u_bob"}]
        for candidate in invalid:
            error(owner.request(GET, candidate))
        error(owner.request(GET, {"conversation_id": CHAT}, credential=""), "invalid_session")
        assert owner.request(GET, {"conversation_id": CHAT}, actor="u_bob")["type"] == "error"
        for value in (None, True, "", "unknown", identities["studio"]):
            result = owner.request(GET, {"conversation_id": value})
            assert result["type"] == "error", result
        fixtures = {
            "owned-group": ConversationRecord("owned-group", ["u_alice", "u_bob"], peer_kind="group"),
            "owned-channel": ConversationRecord("owned-channel", ["u_alice", "u_bob"], peer_kind="channel"),
            "owned-self": ConversationRecord("owned-self", ["u_alice", "u_alice"], peer_kind="user"),
            "owned-bot": ConversationRecord("owned-bot", ["u_alice", identities["studio"]], peer_kind="user"),
            "owned-foreign": ConversationRecord("owned-foreign", ["u_bob", identities["studio"]], peer_kind="user"),
        }
        app.state.conversations.update(fixtures)
        for identifier in fixtures:
            assert owner.request(GET, {"conversation_id": identifier})["type"] == "error"
        app.state.conversations = {key: value for key, value in app.state.conversations.items() if key not in fixtures}
        for key, value in [("configuration_revision", True), ("configuration_revision", -1),
                           ("pause_revision", None), ("pause_revision", 0.5), ("action", []), ("action", "execute")]:
            request = {"conversation_id": CHAT, "configuration_revision": current["configuration_revision"],
                "pause_revision": 0, "action": "pause", key: value}
            error(owner.request(UPDATE, request))
        assert before == app.state.account_features and get(owner) == current
        steps.append("healthy controls then strict schema/session/actor/private-peer/revision/action denial")

        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned pause save failure")):
            error(update(owner, current, "pause"), "unknown")
        assert before == app.state.account_features and get(owner) == current
        paused = payload(update(owner, current, "pause"), "business_bot_chat_response")
        assert paused["paused"] and paused["pause_revision"] == 1 and paused["configuration_revision"] == 1
        assert get(second) == paused
        assert any(item["type"] == "business_bot_chat_changed" for item in second.pending)
        get(bob)
        assert not any(item["type"] == "business_bot_chat_changed" for item in bob.pending)
        error(update(owner, current, "pause"), "business_bots_conflict")
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("No-op must not save")):
            assert payload(update(owner, paused, "pause"), "business_bot_chat_response") == paused
        exported = owner.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})
        assert exported["type"] == "account_export_response", exported
        assert exported["payload"]["profile"][BUSINESS_BOT_CHATS_FEATURE]["paused_users"] == ["u_bob"]
        steps.append("actual atomic pause/no-op/stale/rollback/owner-private hints and export")

        # The named Premium/source fixtures remove capabilities, not account authority to restrict access.
        app.state.account_features["u_alice"]["premium"] = False
        resumed = payload(update(owner, paused, "resume"), "business_bot_chat_response")
        assert not resumed["paused"] and resumed["pause_revision"] == 2
        paused = payload(update(owner, resumed, "pause"), "business_bot_chat_response")
        before = deepcopy(app.state.account_features)
        app.business_bots._registrations.pop(identities["studio"])
        retired = get(owner)
        assert retired["current_bot"] is None and retired["paused"]
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned remove failure")):
            error(update(owner, retired, "remove"), "unknown")
        assert before == app.state.account_features
        removed = payload(update(owner, retired, "remove"), "business_bot_chat_response")
        assert not removed["eligible"] and not removed["paused"] and removed["configuration_revision"] == 2
        canonical = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
        assert canonical["configuration"]["recipients"]["exclude_users"] == ["u_bob"]
        assert canonical["configuration"]["permissions"] == 3 and canonical["configuration"]["bot_id"] == identities["studio"]
        assert app.state.account_features["u_alice"][BUSINESS_BOT_CHATS_FEATURE]["paused_users"] == []
        assert payload(update(owner, removed, "remove"), "business_bot_chat_response") == removed
        steps.append("nonPremium pause/resume and registry-retired restrictive canonical remove/rollback/no-op")

        app.business_bots._registrations = {entry.user_id: entry for entry in registrations}
        app.state.account_features["u_alice"]["premium"] = True
        recipients = configuration(identities["studio"])["recipients"]
        recipients.update(all_except=False, include_users=["u_bob"])
        connect(owner, identities["studio"], recipients=recipients)
        selected = get(owner)
        assert selected["eligible"]
        removed = payload(update(owner, selected, "remove"), "business_bot_chat_response")
        assert not removed["eligible"]
        canonical = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
        assert canonical["configuration"]["recipients"]["include_users"] == ["u_bob"]
        assert canonical["configuration"]["recipients"]["exclude_users"] == ["u_bob"]
        recipients.update(include_users=[], include_types=["non_contacts"], exclude_users=[])
        connect(owner, identities["studio"], recipients=recipients)
        assert get(owner)["eligible"] == ("u_bob" not in app.state.contacts.get("u_alice", ()))
        recipients["exclude_users"] = ["u_bob"]
        connect(owner, identities["studio"], recipients=recipients)
        assert not get(owner)["eligible"]
        steps.append("selected-last-peer exclusion and category/exclusion precedence preserve canonical inputs")
        connect(owner, identities["studio"])
        current = get(owner)
        payload(update(owner, current, "pause"), "business_bot_chat_response")
        connect(owner, identities["studio_own"])
        assert BUSINESS_BOT_CHATS_FEATURE not in app.state.account_features["u_alice"]
        assert not get(owner)["paused"] and get(owner)["pause_revision"] == 0
        connect(owner, "")
        assert BUSINESS_BOT_CHATS_FEATURE not in app.state.account_features["u_alice"] and not get(owner)["eligible"]
        steps.append("actual bot replacement/disconnect atomically retire the old bot pause policy")

        connect(owner, identities["studio"])
        current = get(owner)
        persisted = payload(update(owner, current, "pause"), "business_bot_chat_response")
        assert persisted["paused"]
        assert original_rows == app.state.conversations[CHAT].messages
        with Peer(endpoint) as bot:
            bot.login("studio")
            response = bot.request(MessageType.MESSAGE_SEND, {"conversation_id": CHAT, "text": "Denied bot send"})
            assert response["type"] == "error" and original_rows == app.state.conversations[CHAT].messages
        app.state.save_runtime_state()
    restarted = restart(options, registrations, persisted) if options else None
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bob:
        owner.login("alice")
        bob.login("bob")
        before = deepcopy(app.state.account_features)
        owner.pending.clear()
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned delete failure")):
            error(bob.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "bob_pw"}), "unknown")
        assert app.state.account_features == before
        payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
        assert not any(item["type"] == "business_bots_changed" for item in owner.pending), "Failed deletion published invalidation"
        deleted = bob.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "bob_pw"})
        assert deleted["type"] == "account_delete_response", deleted
        assert app.state.account_features["u_alice"][BUSINESS_BOT_CHATS_FEATURE]["paused_users"] == []
        payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
        assert any(item["type"] == "business_bots_changed" and item["payload"] == {"user_id": "u_alice"}
                   for item in owner.pending), "Committed deletion did not invalidate the affected owner's policy"
        deleted = owner.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
        assert deleted["type"] == "account_delete_response" and "u_alice" not in app.state.account_features
    steps.append("actual separate-process durable restart where applicable; account delete rollback/pruning and no action grant")
    proof = {"store": label, "steps": steps, "restart": restarted, "execution_available": False}
    (directory / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    for step in steps:
        print("[ok]", label, step, flush=True)
    return proof


def verify_capacity(directory: Path) -> dict:
    directory.mkdir()
    app, _, identities = fixture({})
    peers = []
    for index in range(100):
        username = "bot_capacity_" + str(index)
        created = app.auth_service.register(username=username, password=username + "_pw",
            display_name="Owned capacity user " + str(index), device_id="owned-capacity-" + str(index))
        peers.append(created["user_id"])
    recipients = configuration(identities["studio"])["recipients"]
    recipients["exclude_users"] = sorted(peers)
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        connect(owner, identities["studio"], recipients=recipients)
        current = get(owner)
        assert current["eligible"]
        baseline = deepcopy(app.state.account_features)
        error(update(owner, current, "remove"))
        assert baseline == app.state.account_features and get(owner) == current
        recipients["exclude_users"] = sorted(peers[:99])
        connect(owner, identities["studio"], recipients=recipients)
        removed = payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
        assert not removed["eligible"]
        actual = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))["configuration"]["recipients"]["exclude_users"]
        assert len(actual) == 100 and "u_bob" in actual and set(actual) == set(peers[:99]) | {"u_bob"}
    proof = {"ordinary_registered_peers": 100, "full_exclusion_failure_unchanged": True,
        "last_available_slot_actual_remove": True}
    (directory / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual capacity100 exclusion rejects overflow without state change and fills last slot", flush=True)
    return proof


def verify_sdk(binary: Path, directory: Path) -> dict:
    directory.mkdir()
    app, _, identities = fixture({})
    original = app.dispatch
    witnessed = []
    variant = [None]
    update_only = [False]
    requests = []

    def dispatch(message: dict, **kwargs) -> dict:
        result = original(message, **kwargs)
        if message.get("type", "").startswith("business_bot_chat_"):
            requests.append(message["type"])
        if (result.get("type") == "business_bot_chat_response" and variant[0] is not None
                and (not update_only[0] or message.get("type") == "business_bot_chat_update_request")):
            candidate = deepcopy(result)
            variant[0](candidate)
            witnessed.append(True)
            return candidate
        return result

    def run(endpoint, mode, label):
        result = subprocess.run([str(binary.resolve()), str(endpoint[1]), mode], capture_output=True,
            text=True, encoding="utf-8", errors="replace", timeout=30)
        (directory / (label + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (label, result.returncode, result.stderr[-1200:])

    with local_server(app) as endpoint, Peer(endpoint) as owner, patch.object(app, "dispatch", side_effect=dispatch):
        owner.login("alice")
        connect(owner, identities["studio"])
        run(endpoint, "flow", "actual-flow")
        run(endpoint, "get", "healthy-removed")
        connect(owner, identities["studio"])
        run(endpoint, "get", "healthy-connected")
        invalid_count = len(requests)
        run(endpoint, "invalid", "local-invalid")
        assert len(requests) == invalid_count
        variants = []
        for field in ("user_id", "conversation_id", "peer_user_id", "bot_id", "current_bot", "configuration_revision",
                      "pause_revision", "eligible", "paused", "can_pause", "can_remove", "execution_available"):
            variants.append(("missing-" + field, lambda reply, key=field: reply["payload"].pop(key)))
        for key, value in [("user_id", "u_bob"), ("conversation_id", "foreign"), ("peer_user_id", "u_alice"),
                           ("bot_id", "u_bob"), ("configuration_revision", True), ("pause_revision", -1),
                           ("pause_revision", 0.5), ("eligible", 1), ("paused", None), ("execution_available", True),
                           ("current_bot", []), ("can_remove", False)]:
            variants.append(("wrong-" + key + str(len(variants)), lambda reply, field=key, item=value: reply["payload"].__setitem__(field, item)))
        variants += [
            ("wrong-actor-envelope", lambda reply: reply.__setitem__("actor_user_id", "u_bob")),
            ("wrong-session-envelope", lambda reply: reply.__setitem__("session_id", "owned-wrong-session")),
            ("identity-role", lambda reply: reply["payload"]["current_bot"].__setitem__("is_bot", False)),
            ("identity-id", lambda reply: reply["payload"]["current_bot"].__setitem__("id", "different-bot")),
        ]
        baseline = deepcopy(app.state.account_features)
        for index, (label, edit) in enumerate(variants):
            before = len(witnessed)
            variant[0] = edit
            run(endpoint, "bad", str(index) + "-" + label)
            assert len(witnessed) == before + 1 and baseline == app.state.account_features, label
        variant[0] = None
        run(endpoint, "get", "healthy-after-malformed")
        update_only[0] = True
        for field, value in (("paused", False), ("configuration_revision", 100000), ("pause_revision", 100000)):
            current = get(owner)
            if current["paused"]:
                payload(update(owner, current, "resume"), "business_bot_chat_response")
            before = len(witnessed)
            variant[0] = lambda reply, key=field, item=value: reply["payload"].__setitem__(key, item)
            run(endpoint, "bad-update", "committed-bad-update-" + field)
            variant[0] = None
            assert len(witnessed) == before + 1 and get(owner)["paused"]
        run(endpoint, "get", "healthy-after-committed-malformed")
    return {"witnessed_malformed": len(witnessed), "healthy_controls": 4,
        "actual_flow": True, "local_invalid_domain_requests": 0, "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest()}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--sdk", type=Path)
    arguments = parser.parse_args()
    directory = arguments.evidence_dir or Path(tempfile.mkdtemp(prefix="business-bot-chats-"))
    directory.mkdir(parents=True, exist_ok=True)
    proof = {"stores": [verify_store(label, directory / label) for label in ("memory", "json", "sqlite")]}
    proof["capacity"] = verify_capacity(directory / "capacity")
    if arguments.sdk:
        proof["sdk"] = verify_sdk(arguments.sdk, directory / "sdk")
    (directory / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
