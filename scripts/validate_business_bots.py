"""Actual owner-private bot configuration checks; delegated actions stay unavailable."""
from __future__ import annotations

import argparse
from copy import deepcopy
from dataclasses import asdict
import json
from pathlib import Path
import sys
import subprocess
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication, create_app
from server.server.protocol import MessageType
from server.server.services.business_bots import (
    BUSINESS_BOTS_FEATURE, BusinessBotRegistration, BusinessBotsService,
    empty_bot_configuration, read_business_bot_registrations,
)


GET = MessageType.BUSINESS_BOTS_GET_REQUEST
LOOKUP = MessageType.BUSINESS_BOTS_LOOKUP_REQUEST
UPDATE = MessageType.BUSINESS_BOTS_UPDATE_REQUEST


def registered_fixture(app: ServerApplication) -> tuple[tuple[BusinessBotRegistration, ...], dict]:
    """Owned real service users and explicit trusted source data, never inferred roles."""
    identities = {}
    specs = [("studio", "Studio exact", "", True),
             ("studio_global", "Studio global", "", True),
             ("studio_own", "Studio own", "u_alice", True),
             ("studio_extra", "Studio extra", "", True),
             ("legacybot", "Legacy bot", "", False),
             ("humanbot", "Ordinary human with a bot suffix", "", None)]
    registrations = []
    for username, name, owner, supports in specs:
        user = app.auth_service.register(username=username, password=username + "_pw",
            display_name=name, device_id="owned-bots-fixture-" + username)
        identities[username] = user["user_id"]
        if supports is not None:
            registrations.append(BusinessBotRegistration(user["user_id"], owner, supports))
    app.state.account_features["u_alice"] = {"premium": True}
    app.state.save_runtime_state()
    return tuple(registrations), identities


def payload(reply: dict, expected: str = "business_bots_response") -> dict:
    assert reply["type"] == expected, reply
    return reply["payload"]


def error(reply: dict, expected: str = "invalid_input_payload") -> None:
    assert reply["type"] == "error" and reply["payload"]["code"] == expected, reply


def configuration(bot_id: str, *, permissions: int = 1) -> dict:
    value = empty_bot_configuration()
    value["bot_id"] = bot_id
    value["permissions"] = permissions
    return value


def verify_registry(evidence: Path) -> None:
    path = evidence / "registry.json"
    good = {"version": 1, "registrations": [asdict(BusinessBotRegistration("u_bot", "u_owner"))]}
    path.write_text(json.dumps(good), encoding="utf-8")
    assert read_business_bot_registrations(path) == (BusinessBotRegistration("u_bot", "u_owner"),)
    invalid = [[], {**good, "version": True}, {**good, "extra": 1},
               {**good, "registrations": [good["registrations"][0]] * 2},
               {**good, "registrations": [{"user_id": "", "supports_business": True}]},
               {**good, "registrations": [{"user_id": "u_bot", "supports_business": 1}]},
               {**good, "registrations": [{"user_id": "u_bot", "is_bot": True}]},
               {**good, "registrations": [None]},
               {**good, "registrations": [{"user_id": str(index)} for index in range(121)]}]
    for index, value in enumerate(invalid):
        path.write_text(json.dumps(value), encoding="utf-8")
        try:
            read_business_bot_registrations(path)
        except ValueError:
            pass
        else:
            raise AssertionError(("accepted invalid source", index))
    path.write_bytes(b" " * (1024 * 1024 + 1))
    try:
        read_business_bot_registrations(path)
    except ValueError:
        pass
    else:
        raise AssertionError("accepted oversized source")
    print("[ok] registry healthy control and strict schema/type/duplicate/size counterexamples")


def verify_store(label: str, evidence: Path) -> dict:
    directory = evidence / label
    directory.mkdir()
    storage = {} if label == "memory" else {
        "state_file" if label == "json" else "db_file": str(directory / ("state.json" if label == "json" else "state.sqlite3")),
    }
    app = ServerApplication(**storage)
    registrations, identities = registered_fixture(app)
    if storage:
        app = create_app(**storage, business_bot_registrations=registrations)
    else:
        # The canonical service shares the actual in-memory container after owned user setup.
        app.business_bots = BusinessBotsService(app.state, registrations=registrations)
    steps = []
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as other, Peer(endpoint) as companion:
        owner.login("alice")
        companion.login("alice")
        other.login("bob")
        initial = payload(owner.request(GET, {}))
        assert initial["revision"] == 0 and initial["configuration"] == empty_bot_configuration()
        assert initial["premium"] and initial["can_edit"] and not initial["can_disconnect"]
        assert initial["configuration_available"] and initial["execution_available"] is False
        assert initial["current_bot"] is None and not payload(other.request(GET, {}))["premium"]
        result = payload(owner.request(LOOKUP, {"query": "studio"}), "business_bots_lookup_response")
        assert result["state"] == "ready" and result["query"] == "studio"
        assert [item["id"] for item in result["bots"]] == [identities[name] for name in ("studio", "studio_own", "studio_global")]
        assert result["bots"][1]["own_result"] and all(item["is_bot"] and item["supports_business"] for item in result["bots"])
        assert not payload(owner.request(LOOKUP, {"query": "humanbot"}), "business_bots_lookup_response")["bots"]
        assert payload(owner.request(LOOKUP, {"query": "legacybot"}), "business_bots_lookup_response")["state"] == "unsupported"
        assert payload(owner.request(LOOKUP, {"query": ""}), "business_bots_lookup_response")["state"] == "empty"
        steps.append("trusted identity/source ordering/max3/unsupported/ordinary name counterexample")
        print("[ok]", label, steps[-1])

        baseline = deepcopy(app.state.account_features)
        invalid = []
        for field, value in [("permissions", True), ("permissions", 0), ("permissions", 2),
                             ("permissions", 0x8001), ("bot_id", None), ("bot_id", "u_alice")]:
            candidate = configuration(identities["studio"])
            candidate[field] = value
            invalid.append((field + repr(value), {"revision": 0, "configuration": candidate}))
        candidate = configuration(identities["studio"])
        candidate["is_bot"] = True
        invalid.append(("client role", {"revision": 0, "configuration": candidate}))
        for field, value in [("include_types", ["unknown"]), ("include_users", ["unknown"]),
                             ("include_users", ["conv_alice_bob"]), ("all_except", 1)]:
            candidate = configuration(identities["studio"])
            candidate["recipients"][field] = value
            invalid.append((field + repr(value), {"revision": 0, "configuration": candidate}))
        invalid.extend(("revision" + repr(value), {"revision": value, "configuration": configuration(identities["studio"])})
                       for value in (True, -1, "0", None))
        for name, request in invalid:
            assert payload(owner.request(GET, {})) == initial, name
            error(owner.request(UPDATE, request))
            assert app.state.account_features == baseline, name
        for request in ({"user_id": "u_bob"}, {"is_bot": True}):
            error(owner.request(GET, request))
        error(owner.request(LOOKUP, {"query": "studio", "is_bot": True}))
        error(owner.request(LOOKUP, {"query": "not a username"}))
        error(owner.request(GET, {}, credential=""), "invalid_session")
        assert owner.request(GET, {}, actor="u_bob")["type"] == "error"
        for identifier in (identities["humanbot"], identities["legacybot"], "u_bob", "u_missing"):
            error(owner.request(UPDATE, {"revision": 0, "configuration": configuration(identifier)}),
                  "conversation_permission_denied")
        error(other.request(UPDATE, {"revision": 0, "configuration": configuration(identities["studio"])}),
              "conversation_permission_denied")
        error(owner.request(UPDATE, {"revision": 1, "configuration": configuration(identities["studio"])}),
              "business_bots_conflict")
        assert app.state.account_features == baseline
        steps.append("healthy controls then exact malformed/schema/actor/Premium/identity/revision rejections")
        print("[ok]", label, steps[-1])

        desired = configuration(identities["studio"], permissions=0x7FFF)
        desired["recipients"]["all_except"] = False
        desired["recipients"]["include_users"] = ["u_bob", "u_bob"]
        desired["recipients"]["exclude_types"] = ["non_contacts"]
        canonical = deepcopy(desired)
        canonical["recipients"]["include_users"] = ["u_bob"]
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned bot save failure")):
            error(owner.request(UPDATE, {"revision": 0, "configuration": desired}), "unknown")
        assert app.state.account_features == baseline and payload(owner.request(GET, {})) == initial
        saved = payload(owner.request(UPDATE, {"revision": 0, "configuration": desired}))
        assert saved["revision"] == 1 and saved["configuration"] == canonical
        assert saved["current_bot"]["id"] == identities["studio"] and saved["execution_available"] is False
        assert payload(companion.request(GET, {})) == saved
        assert any(item["type"] == "business_bots_changed" for item in companion.pending)
        payload(other.request(GET, {}))
        assert not any(item["type"] == "business_bots_changed" for item in other.pending)
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("No-op saved again")):
            assert payload(owner.request(UPDATE, {"revision": 1, "configuration": canonical})) == saved
        error(owner.request(UPDATE, {"revision": 0, "configuration": desired}), "business_bots_conflict")
        assert payload(owner.request(GET, {})) == saved
        exported = owner.request(MessageType.ACCOUNT_EXPORT_REQUEST, {})
        assert exported["type"] == "account_export_response", exported
        record = exported["payload"]["profile"][BUSINESS_BOTS_FEATURE]
        assert record == {"revision": 1, "configuration": canonical, "execution_available": False}
        assert "owner_user_id" not in json.dumps(record)
        steps.append("atomic rollback/save/no-op/current conflict/private hints/export")
        print("[ok]", label, steps[-1])

        with Peer(endpoint) as bot:
            bot.login("studio")
            before = deepcopy(app.state.conversations["conv_alice_bob"].messages)
            denied = bot.request(MessageType.MESSAGE_SEND, {"conversation_id": "conv_alice_bob", "text": "Not authorized"})
            assert denied["type"] == "error", denied
            assert app.state.conversations["conv_alice_bob"].messages == before
        assert payload(owner.request(GET, {}))["execution_available"] is False
        app.state.account_features["u_alice"]["premium"] = False
        app.state.save_runtime_state()
        readonly = payload(owner.request(GET, {}))
        assert not readonly["can_edit"] and readonly["can_disconnect"]
        changed = deepcopy(canonical)
        changed["permissions"] = 1
        error(owner.request(UPDATE, {"revision": 1, "configuration": changed}), "conversation_permission_denied")
        cleared = payload(owner.request(UPDATE, {"revision": 1, "configuration": empty_bot_configuration()}))
        assert cleared["revision"] == 2 and cleared["current_bot"] is None
        app.state.account_features["u_alice"]["premium"] = True
        app.state.save_runtime_state()
        saved = payload(owner.request(UPDATE, {"revision": 2, "configuration": canonical}))
        assert saved["revision"] == 3
        steps.append("requested rights grant no message access; Premium loss still permits safe disconnect")
        print("[ok]", label, steps[-1])

        deleted = other.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "bob_pw"})
        assert deleted["type"] == "account_delete_response", deleted
        pruned = payload(owner.request(GET, {}))
        assert pruned["revision"] == 4 and pruned["configuration"]["recipients"]["include_users"] == []
        with Peer(endpoint) as bot:
            bot.login("studio")
            before_features = deepcopy(app.state.account_features)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned deletion save failure")):
                error(bot.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "studio_pw"}), "unknown")
            assert app.state.account_features == before_features and identities["studio"] in app.state.users
            deleted = bot.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "studio_pw"})
            assert deleted["type"] == "account_delete_response", deleted
        final = payload(owner.request(GET, {}))
        assert final["revision"] == 5 and final["configuration"] == empty_bot_configuration()
        assert identities["studio"] not in {entry["id"] for entry in payload(
            owner.request(LOOKUP, {"query": "studio"}), "business_bots_lookup_response")["bots"]}
        steps.append("recipient/bot deletion pruning and original account transaction rollback")
        print("[ok]", label, steps[-1])
    if storage:
        restored = create_app(**storage, business_bot_registrations=registrations)
        assert restored.business_bots.get("u_alice") == final
        assert "u_bob" not in restored.state.users and identities["studio"] not in restored.state.users
        empty_source = create_app(**storage)
        assert not empty_source.business_bots.lookup("u_alice", "studio")["bots"]
        steps.append("actual factory/registered source and JSON/SQLite new-instance reload; default empty source")
        print("[ok]", label, steps[-1])
    result = {"label": label, "steps": steps, "final_revision": final["revision"],
              "execution_available": False, "registration_fixture": "actual registered users; explicit trusted source data"}
    (directory / "proof.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return result


def check_sdk(binary: Path, evidence: Path) -> dict:
    evidence.mkdir()
    database = evidence / "service.sqlite3"
    app = ServerApplication(db_file=str(database))
    registrations, identities = registered_fixture(app)
    app = create_app(db_file=str(database), business_bot_registrations=registrations)
    operations = []

    def run(endpoint, mode: str, label: str) -> None:
        command = [str(binary.resolve()), str(endpoint[1]), mode, identities["studio"]]
        result = subprocess.run(command, capture_output=True, text=True, timeout=30)
        (evidence / (label + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (label, result.returncode, result.stderr[-1200:])

    with local_server(app) as endpoint:
        run(endpoint, "read", "real-lifecycle")
    assert app.business_bots.get("u_alice")["revision"] == 2

    app = create_app(db_file=str(evidence / "malformed.sqlite3"))
    registrations, identities = registered_fixture(app)
    app = create_app(db_file=str(evidence / "malformed.sqlite3"), business_bot_registrations=registrations)
    source_dispatch = app.dispatch
    witnessed = []
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        desired = configuration(identities["studio"])
        saved = payload(owner.request(UPDATE, {"revision": 0, "configuration": desired}))
        lookup = payload(owner.request(LOOKUP, {"query": "studio"}), "business_bots_lookup_response")
        for mode in ("get", "lookup", "update"):
            run(endpoint, mode, "healthy-" + mode)
        baseline = deepcopy(app.state.account_features)
        variants = []

        def add(mode, name, edit):
            template = {"type": "business_bots_lookup_response" if mode == "lookup" else "business_bots_response",
                        "payload": deepcopy(lookup if mode == "lookup" else saved)}
            variants.append((mode, name, edit, template))

        for mode in ("get", "update"):
            for key in ("user_id", "revision", "premium", "can_edit", "can_disconnect", "configuration_available",
                        "execution_available", "configuration", "current_bot"):
                add(mode, "missing-" + key, lambda frame, key=key: frame["payload"].pop(key))
            for index, (key, value) in enumerate([
                ("user_id", "foreign"), ("revision", True), ("revision", -1), ("revision", 1.5),
                ("premium", 1), ("can_edit", False), ("can_disconnect", False),
                ("configuration_available", False), ("execution_available", True), ("current_bot", 1),
            ]):
                add(mode, "field-" + key + "-" + str(index),
                    lambda frame, key=key, value=value: frame["payload"].__setitem__(key, value))
            for key, value in (("permissions", True), ("permissions", 0), ("permissions", 2),
                               ("permissions", 0x8001), ("bot_id", "foreign"), ("recipients", None)):
                add(mode, "config-" + key + "-" + repr(value),
                    lambda frame, key=key, value=value: frame["payload"]["configuration"].__setitem__(key, value))
            for key, value in (("is_bot", False), ("supports_business", 1), ("own_result", 1),
                               ("id", "foreign"), ("username", None), ("name", "")):
                add(mode, "bot-" + key,
                    lambda frame, key=key, value=value: frame["payload"]["current_bot"].__setitem__(key, value))
            for key, value in (("all_except", 1), ("include_types", ["unknown"]),
                               ("include_users", ["u_bob", "u_bob"]), ("include_users", ["u_alice"])):
                add(mode, "recipients-" + key + "-" + repr(value),
                    lambda frame, key=key, value=value: frame["payload"]["configuration"]["recipients"].__setitem__(key, value))
            add(mode, "envelope-actor", lambda frame: frame.__setitem__("actor_user_id", "u_bob"))
            add(mode, "envelope-session", lambda frame: frame.__setitem__("session_id", "foreign"))
        add("update", "wrong-echo-policy", lambda frame: frame["payload"]["configuration"].__setitem__("permissions", 3))
        add("update", "revision-gap", lambda frame: frame["payload"].__setitem__("revision", 3))
        add("update", "old-revision", lambda frame: frame["payload"].__setitem__("revision", 0))
        add("update", "no-bound-bot", lambda frame: frame["payload"].__setitem__("current_bot", None))
        add("update", "unsupported-bound-bot", lambda frame: frame["payload"]["current_bot"].__setitem__("supports_business", False))
        for key in ("user_id", "query", "state", "bots"):
            add("lookup", "missing-" + key, lambda frame, key=key: frame["payload"].pop(key))
        for key, value in (("query", "other"), ("user_id", "foreign"), ("state", "empty"),
                           ("state", "unsupported"), ("state", "unknown"), ("bots", None)):
            add("lookup", "field-" + key + "-" + repr(value),
                lambda frame, key=key, value=value: frame["payload"].__setitem__(key, value))
        add("lookup", "too-many", lambda frame: frame["payload"]["bots"].append(deepcopy(frame["payload"]["bots"][0])))
        add("lookup", "duplicate", lambda frame: frame["payload"]["bots"].__setitem__(1, deepcopy(frame["payload"]["bots"][0])))
        for key, value in (("is_bot", False), ("supports_business", False), ("own_result", 1),
                           ("id", "u_alice"), ("name", ""), ("username", None)):
            add("lookup", "bot-" + key,
                lambda frame, key=key, value=value: frame["payload"]["bots"][0].__setitem__(key, value))
        add("lookup", "envelope-actor", lambda frame: frame.__setitem__("actor_user_id", "u_bob"))
        add("lookup", "envelope-session", lambda frame: frame.__setitem__("session_id", "foreign"))
        names = [mode + ":" + name for mode, name, _, _ in variants]
        assert len(names) == len(set(names))
        for index, (mode, name, edit, template) in enumerate(variants):
            count = []
            operation = "business_bots_" + ("lookup" if mode == "lookup" else "get" if mode == "get" else "update") + "_request"

            def observe(message, **options):
                response = source_dispatch(message, **options)
                if message["type"] == operation:
                    assert response["type"] == template["type"] and response["payload"] == template["payload"], (mode, name, response)
                    count.append(True)
                    altered = deepcopy(response)
                    edit(altered)
                    return altered
                return response

            with patch.object(app, "dispatch", side_effect=observe):
                run(endpoint, "bad-" + mode, "malformed-" + str(index))
            assert count == [True], (mode, name, count)
            assert app.state.account_features == baseline, (mode, name)
            witnessed.append(mode + ":" + name)
        def observe_input(message, **options):
            if message["type"].startswith("business_bots_"):
                operations.append(message["type"])
            return source_dispatch(message, **options)
        with patch.object(app, "dispatch", side_effect=observe_input):
            run(endpoint, "invalid-input", "invalid-input")
        assert not operations and app.state.account_features == baseline
    proof = {"real_lifecycle": True, "healthy_controls": ["get", "lookup", "update"],
             "witnessed_bad_response_cases": witnessed, "unchanged_configuration_after_injections": True,
             "local_invalid_input_zero_domain_requests": True}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual SDK lifecycle,three healthy controls," + str(len(witnessed))
          + " witnessed strict malformed replies and local invalid-input guard")
    return proof



def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--sdk", type=Path)
    args = parser.parse_args()
    evidence = args.evidence_dir or Path(tempfile.mkdtemp(prefix="business-bots-"))
    evidence.mkdir(parents=True, exist_ok=True)
    verify_registry(evidence)
    results = [verify_store(label, evidence) for label in ("memory", "json", "sqlite")]
    sdk = check_sdk(args.sdk, evidence / "sdk") if args.sdk else None
    (evidence / "proof.json").write_text(json.dumps({"api": results, "sdk": sdk}, indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
