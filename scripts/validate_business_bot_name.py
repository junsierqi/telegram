"""Actual global Bot name consent, canonical durable names and optional Qt-free SDK."""
from __future__ import annotations

import argparse
from copy import deepcopy
from dataclasses import asdict
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import threading
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_chats import CHAT, connect, get, update
from scripts.validate_business_bot_execution import connections, fixture, incoming
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, local_server
from server.server.protocol import MessageType

SET_NAME = MessageType.BUSINESS_BOT_SET_NAME_REQUEST
RESPONSE = "business_bot_set_name_response"


def intent(connection: dict, first: str = "Mary Jane", last: str = "Watson Parker") -> dict:
    return {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "first_name": first, "last_name": last}


def name_state(app) -> dict:
    return deepcopy({"users": {key: asdict(user) for key, user in app.state.users.items()},
        "conversations": app.state.conversations, "features": app.state.account_features})


def sdk_run(binary: Path | None, endpoint: tuple, directory: Path, scenario: dict, name: str) -> None:
    if binary is None:
        return
    source = directory / (name + ".json")
    source.write_text(json.dumps(scenario), encoding="utf-8")
    result = subprocess.run([str(binary.resolve()), str(endpoint[1]), str(source)],
        capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=35)
    (directory / (name + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
    assert result.returncode == 0, (name, result.stdout, result.stderr)


def check_sdk_ack(app, endpoint: tuple, directory: Path, binary: Path | None, connection: dict) -> int:
    if binary is None:
        return 0
    original = app.dispatch
    fields = [
        ("bot_user_id", "u_bob"), ("owner_user_id", "u_bob"), ("connection_id", "stale"),
        ("configuration_revision", 0), ("configuration_revision", 2),
        ("execution_permissions", 1), ("execution_permissions", 32), ("execution_permissions", 65),
        ("first_name", "Different"), ("last_name", None), ("display_name", "Different"),
        ("changed", 1), ("email", "must-not-be-returned"),
    ]
    cases = [("payload", key, value) for key, value in fields]
    cases += [("envelope", "actor_user_id", "u_bob"), ("envelope", "session_id", "foreign"),
              ("envelope", "type", "profile_response")]
    for index, (scope, key, value) in enumerate(cases):
        seen = []

        def corrupted(message, **kwargs):
            response = original(message, **kwargs)
            if message.get("type") == SET_NAME.value:
                assert response["type"] == RESPONSE and not response["payload"]["changed"]
                response = deepcopy(response)
                target = response["payload"] if scope == "payload" else response
                target[key] = value
                seen.append(True)
            return response

        before = name_state(app)
        with patch.object(app, "dispatch", corrupted):
            sdk_run(binary, endpoint, directory, {"mode": "set-name", **intent(connection),
                "expected_error": "bad_response"}, "sdk-malformed-" + str(index))
        assert seen == [True] and name_state(app) == before
    return len(cases)


def check_store(label: str, directory: Path, binary: Path | None) -> dict:
    directory.mkdir()
    options = {} if label == "memory" else {
        "state_file" if label == "json" else "db_file":
        str(directory / ("service.json" if label == "json" else "service.sqlite3"))}
    app, registrations, identities = fixture(options)
    writes = []
    save = app.state.save_runtime_state

    def saving():
        writes.append(1)
        save()

    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        status = connect(owner, identities["studio"], permissions=33)
        assert status["execution_permissions"] == 33 and not status["pending_execution_permissions"]
        connection = connections(bot)["connections"][0]
        assert get(owner)["execution_permissions"] == 1
        with patch.object(app.state, "save_runtime_state", saving):
            start = len(writes)
            version = app.state.conversations[CHAT].change_seq
            result = payload(bot.request(SET_NAME, intent(connection)), RESPONSE)
            assert set(result) == {"bot_user_id", "owner_user_id", "connection_id", "configuration_revision",
                "execution_permissions", "first_name", "last_name", "display_name", "changed"}
            assert result["changed"] and result["display_name"] == "Mary Jane Watson Parker"
            assert len(writes) == start + 1 and app.state.conversations[CHAT].change_seq == version + 1
            snapshot = deepcopy(result)
            assert not payload(bot.request(SET_NAME, intent(connection)), RESPONSE)["changed"]
            assert len(writes) == start + 1
            split = payload(bot.request(SET_NAME, intent(connection, "Mary", "Jane Watson Parker")), RESPONSE)
            assert split["changed"] and len(writes) == start + 2
            assert app.state.conversations[CHAT].change_seq == version + 1 and result == snapshot
            for first, last in (("A" * 33, "B" * 33), (chr(0x1f600) * 64, chr(0x4e2d) * 64),
                                ("Only First", "")):
                result = payload(bot.request(SET_NAME, intent(connection, first, last)), RESPONSE)
                assert (result["first_name"], result["last_name"]) == (first, last)
                profile = payload(owner.request(MessageType.PROFILE_GET_REQUEST, {}), "profile_response")
                assert (profile["first_name"], profile["last_name"]) == (first, last)
            before = name_state(app)
            invalid = [
                {"first_name": ""}, {"first_name": "A" * 65}, {"last_name": "B" * 65},
                {"first_name": chr(0x1f600) * 65}, {"first_name": " Leading"}, {"last_name": "Trailing "},
                {"first_name": "A\nB"}, {"first_name": "A\x7f"}, {"first_name": "A\x85B"},
                {"first_name": None}, {"first_name": True}, {"last_name": []},
            ]
            for override in invalid:
                count = len(writes)
                error(bot.request(SET_NAME, {**intent(connection), **override}), "invalid_registration_payload")
                assert name_state(app) == before and len(writes) == count
            for extra in ({"conversation_id": CHAT}, {"pause_revision": 0}, {"display_name": "Override"}):
                error(bot.request(SET_NAME, {**intent(connection), **extra}))
                assert name_state(app) == before
            missing = intent(connection)
            missing.pop("last_name")
            error(bot.request(SET_NAME, missing))
            for sender in (owner, bob):
                error(sender.request(SET_NAME, intent(connection)), "conversation_permission_denied")
                assert name_state(app) == before
            for override in ({"owner_user_id": "u_bob"}, {"owner_user_id": identities["studio"]},
                             {"owner_user_id": []}, {"connection_id": "stale"}):
                error(bot.request(SET_NAME, {**intent(connection), **override}), "conversation_permission_denied")
                assert name_state(app) == before
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned Bot name fault")):
                error(bot.request(SET_NAME, intent(connection)), "unknown")
            assert name_state(app) == before

        # Chat pause and recipient exclusion restrict chat actions, not global profile consent.
        connect(owner, identities["studio"], permissions=35)
        connection = connections(bot)["connections"][0]
        payload(update(owner, get(owner), "pause"), "business_bot_chat_response")
        assert get(owner)["paused"] and get(owner)["execution_permissions"] == 0
        payload(bot.request(SET_NAME, intent(connection, "Paused Chat", "Global Name")), RESPONSE)
        excluded = {"all_except": True, "include_types": [], "include_users": [],
                    "exclude_types": [], "exclude_users": ["u_bob"]}
        connect(owner, identities["studio"], permissions=33, recipients=excluded)
        connection = connections(bot)["connections"][0]
        assert not get(owner)["eligible"]
        payload(bot.request(SET_NAME, intent(connection, "Excluded Chat", "Global Name")), RESPONSE)

        for mask in (1, 3, 31):
            connect(owner, identities["studio"], permissions=mask)
            current = connections(bot)["connections"][0]
            before = name_state(app)
            error(bot.request(SET_NAME, intent(current)), "conversation_permission_denied")
            assert name_state(app) == before
        connect(owner, identities["studio"], permissions=33)
        connection = connections(bot)["connections"][0]
        before = name_state(app)
        for disabled in ("source", "premium", "registration"):
            if disabled == "source":
                context = patch.object(app.business_bots, "execution_enabled", False)
            elif disabled == "premium":
                context = patch.dict(app.state.account_features["u_alice"], {"premium": False})
            else:
                context = patch.dict(app.business_bots._registrations, {}, clear=True)
            with context:
                error(bot.request(SET_NAME, intent(connection)), "conversation_permission_denied")
            assert name_state(app) == before
        sdk_run(binary, endpoint, directory, {"mode": "set-name", **intent(connection)}, "sdk-name")
        if binary:
            sdk_run(binary, endpoint, directory,
                {"mode": "set-name", **intent(connection), "expected_changed": 0}, "sdk-name-no-op")
            sdk_run(binary, endpoint, directory, {"mode": "set-name", **intent(connection, "A" * 65, ""),
                "expected_error": "invalid_input_payload"}, "sdk-name-local-boundary")
        malformed_count = check_sdk_ack(app, endpoint, directory, binary, connection)
        barrier = threading.Barrier(3)
        competing_results, competing_errors = [], []

        def competing(first: str) -> None:
            try:
                with Peer(endpoint) as writer:
                    writer.login("studio")
                    barrier.wait(5)
                    result = payload(writer.request(SET_NAME, intent(connection, first, "Family")), RESPONSE)
                    competing_results.append((first, result))
            except BaseException as exc:
                competing_errors.append(repr(exc))

        threads = [threading.Thread(target=competing, args=(first,)) for first in ("Writer One", "Writer Two")]
        for thread in threads:
            thread.start()
        barrier.wait(5)
        for thread in threads:
            thread.join(15)
            assert not thread.is_alive(), "Actual competing name requests did not finish"
        assert not competing_errors and len(competing_results) == 2, competing_errors
        assert all(result["first_name"] == first and result["display_name"] == first + " Family"
                   for first, result in competing_results)
        payload(bot.request(SET_NAME, intent(connection, "Persisted Multi Word", "Family Multi Word")), RESPONSE)
        exported = app.account_lifecycle_service.archive_metadata("u_alice")["profile"]
        assert exported["first_name"] == "Persisted Multi Word" and exported["last_name"] == "Family Multi Word"
        if label != "memory":
            code = ("import json; from server.server.app import ServerApplication; "
                "from server.server.services.business_bots import BusinessBotRegistration; "
                "from scripts.validate_connection_resume import Peer,local_server; "
                "a=ServerApplication(**" + repr(options) + ",business_bot_execution_enabled=True,"
                "business_bot_registrations=tuple(BusinessBotRegistration(**x) for x in "
                + repr([asdict(item) for item in registrations]) + ")); "
                "u=a.state.users['u_alice']; "
                "assert (u.first_name,u.last_name)==('Persisted Multi Word','Family Multi Word'); "
                "print(json.dumps([u.first_name,u.last_name,u.display_name]))")
            child = subprocess.run([sys.executable, "-c", code], cwd=ROOT,
                capture_output=True, text=True, timeout=25)
            (directory / "restart.log").write_text(child.stdout + child.stderr, encoding="utf-8")
            assert child.returncode == 0, child.stderr
        connect(owner, "")
        before = name_state(app)
        error(bot.request(SET_NAME, intent(connection)), "conversation_permission_denied")
        assert name_state(app) == before
    return {"store": label, "strict_name_cases": len(invalid), "real_global33": True,
            "chat_pause_exclusion_independent": True, "canonical_rollback": True,
            "durable_process_restart": label != "memory", "sdk": bool(binary), "malformed_sdk_acks": malformed_count,
            "competing_tcp_results_immutable": True}


def check_legacy(directory: Path, binary: Path | None) -> dict:
    directory.mkdir()
    app, _, identities = fixture({"db_file": str(directory / "legacy.sqlite3")})
    ceilings = []
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        incoming(bob, "Actual recent peer message for legacy message-policy checks")
        for ceiling in (3, 7, 15, 31):
            connect(owner, identities["studio"], permissions=63)
            runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
            runtime["activation_permissions"] = ceiling
            app.state.save_runtime_state()
            before = name_state(app)
            status = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
            assert status["execution_permissions"] == ceiling
            assert status["pending_execution_permissions"] == 63 & ~ceiling
            connection = connections(bot)["connections"][0]
            error(bot.request(SET_NAME, intent(connection)), "conversation_permission_denied")
            connect(owner, identities["studio"], permissions=63)
            assert name_state(app) == before
            sdk_run(binary, endpoint, directory, {"mode": "owner-policy", "username": "alice",
                "conversation_id": CHAT, "expected_mask": ceiling, "expected_chat_mask": ceiling,
                "expected_pending_mask": 63 & ~ceiling, "expected_chat_pending_mask": 31 & ~ceiling},
                "sdk-ceiling-" + str(ceiling))
            # Restricting one peer retires the CID but cannot activate a new global right.
            payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
            runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
            assert runtime["activation_permissions"] == ceiling
            connect(owner, identities["studio"], permissions=33)
            assert app.business_bots.get("u_alice")["execution_permissions"] == 33
            assert app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] == 255
            ceilings.append(ceiling)
        connection = connections(bot)["connections"][0]
        payload(bot.request(SET_NAME, intent(connection)), RESPONSE)
    return {"historical_ceilings": ceilings, "genuine_owner_change255": True,
            "get_noop_internal_restriction_preserve": True}


def check_authority_race() -> dict:
    app, _, identities = fixture({})
    entered, release, revoker_entered, revoked = (threading.Event() for _ in range(4))
    save, dispatch = app.state.save_runtime_state, app.dispatch
    results, errors = {}, []

    def held_save():
        if not entered.is_set():
            entered.set()
            assert release.wait(10), "Owned name transaction was not released"
        save()

    def traced(message, **kwargs):
        if message.get("type") == MessageType.BUSINESS_BOTS_UPDATE_REQUEST.value:
            revoker_entered.set()
        return dispatch(message, **kwargs)

    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        connect(owner, identities["studio"], permissions=33)
        connection = connections(bot)["connections"][0]
        owner_configuration = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))

        def rename():
            try:
                results["name"] = payload(bot.request(SET_NAME, intent(connection)), RESPONSE)
            except BaseException as exc:
                errors.append(repr(exc))

        def revoke():
            try:
                desired = deepcopy(owner_configuration["configuration"])
                desired["permissions"] = 1
                results["revoke"] = payload(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST,
                    {"revision": owner_configuration["revision"], "configuration": desired}))
                revoked.set()
            except BaseException as exc:
                errors.append(repr(exc))

        with patch.object(app.state, "save_runtime_state", held_save), patch.object(app, "dispatch", traced):
            writer = threading.Thread(target=rename)
            writer.start()
            assert entered.wait(5), "Actual name mutation did not reach durable save"
            revoker = threading.Thread(target=revoke)
            revoker.start()
            try:
                assert revoker_entered.wait(5), "Actual owner revocation did not enter dispatcher"
                assert not revoked.is_set(), "Revocation crossed an incomplete canonical name transaction"
            finally:
                release.set()
            for thread in (writer, revoker):
                thread.join(15)
                assert not thread.is_alive(), "Actual name/revocation lock order did not finish"
        assert not errors and results["name"]["first_name"] == "Mary Jane", errors
        assert results["revoke"]["execution_permissions"] == 1
        before = name_state(app)
        error(bot.request(SET_NAME, intent(connection)), "conversation_permission_denied")
        assert name_state(app) == before
    return {"real_tcp_name_save_blocks_revocation": True, "retired_connection_denied": True}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    proof = {"stores": []}
    for label in ("memory", "json", "sqlite"):
        proof["stores"].append(check_store(label, args.evidence_dir / label, args.sdk_binary))
        print("[ok] actual global Bot names", label, flush=True)
    proof["authority_race"] = check_authority_race()
    proof["legacy"] = check_legacy(args.evidence_dir / "legacy", args.sdk_binary)
    proof["sdk_sha256"] = hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest() if args.sdk_binary else None
    (args.evidence_dir / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
