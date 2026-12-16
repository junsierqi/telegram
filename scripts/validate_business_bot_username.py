"""Real delegated usernames through canonical Auth, durable state and Qt-free SDK."""
from __future__ import annotations

import argparse
from copy import deepcopy
import hashlib
import json
import multiprocessing
from pathlib import Path
import sys
import threading
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_chats import connect, get, update
from scripts.validate_business_bot_execution import child_service, connections, fixture, incoming
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_business_bot_photo import photo_state
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType

SET_USERNAME = MessageType.BUSINESS_BOT_SET_USERNAME_REQUEST
RESPONSE = "business_bot_set_username_response"
ACK_FIELDS = {"bot_user_id", "owner_user_id", "connection_id", "configuration_revision",
              "execution_permissions", "changed"}


def intent(connection: dict, username: str = "owned_username") -> dict:
    return {"owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "username": username}


def sdk(endpoint: tuple, binary: Path | None, directory: Path, connection: dict,
        name: str, username: str, **extra) -> None:
    # The established scenario 'username' names the authenticating fixture account.
    sdk_run(binary, endpoint, directory, {"mode": "set-username", "owner_user_id": "u_alice",
        "connection_id": connection["connection_id"], "public_username": username, **extra}, name)


def unchanged_except_username(before: dict, after: dict) -> None:
    expected = deepcopy(before)
    expected["users"]["u_alice"]["profile_username"] = after["users"]["u_alice"]["profile_username"]
    assert after == expected


def check_sdk_ack(app, endpoint: tuple, directory: Path, binary: Path | None,
                  connection: dict, username: str) -> int:
    if binary is None:
        return 0
    original = app.dispatch
    cases = [("payload", key, value) for key, value in (
        ("bot_user_id", "u_bob"), ("owner_user_id", "u_bob"), ("connection_id", "stale"),
        ("configuration_revision", 0), ("configuration_revision", 2), ("configuration_revision", True),
        ("execution_permissions", 1), ("execution_permissions", 256), ("execution_permissions", 769),
        ("changed", 1), ("username", "private_login"), ("email", "private_email"))]
    cases += [("envelope", "actor_user_id", "u_bob"), ("envelope", "session_id", "foreign"),
              ("envelope", "type", "business_bot_set_name_response")]
    cases += [("missing", key, None) for key in sorted(ACK_FIELDS)]
    for index, (scope, key, value) in enumerate(cases):
        witnessed = []

        def corrupted(message, **kwargs):
            response = original(message, **kwargs)
            if message.get("type") == SET_USERNAME.value:
                assert response["type"] == RESPONSE and not response["payload"]["changed"]
                response = deepcopy(response)
                if scope == "missing":
                    del response["payload"][key]
                else:
                    (response["payload"] if scope == "payload" else response)[key] = value
                witnessed.append(True)
            return response

        before = photo_state(app)
        with patch.object(app, "dispatch", corrupted):
            sdk(endpoint, binary, directory, connection, "malformed-" + str(index), username,
                expected_error="bad_response")
        assert witnessed == [True] and photo_state(app) == before
    return len(cases)


def check_peer_sdk(app, endpoint: tuple, directory: Path, binary: Path | None, username: str) -> int:
    if binary is None:
        return 0
    scenario = {"mode": "peer-username", "username": "bob", "conversation_id": "conv_alice_bob",
                "expected_username": username}
    sdk_run(binary, endpoint, directory, scenario, "peer-username")
    original = app.dispatch
    invalid = (None, True, 7, [], "x" * 33, "has space", "@prefixed", "中文")
    for index, value in enumerate(invalid):
        seen = []

        def corrupted(message, **kwargs):
            response = original(message, **kwargs)
            if message.get("type") == MessageType.PEER_PROFILE_DETAILS_REQUEST.value:
                assert response["type"] == "peer_profile_details_response"
                response = deepcopy(response)
                response["payload"]["username"] = value
                seen.append(True)
            return response

        before = photo_state(app)
        with patch.object(app, "dispatch", corrupted):
            sdk_run(binary, endpoint, directory, {**scenario, "expected_error": "bad_response"},
                    "peer-username-malformed-" + str(index))
        assert seen == [True] and photo_state(app) == before

    def old_shape(message, **kwargs):
        response = original(message, **kwargs)
        if message.get("type") == MessageType.PEER_PROFILE_DETAILS_REQUEST.value:
            response = deepcopy(response)
            del response["payload"]["username"]
        return response

    with patch.object(app, "dispatch", old_shape):
        sdk_run(binary, endpoint, directory, {**scenario, "expected_has_username": 0}, "peer-username-old-shape")
    return len(invalid)


def restart(options: dict, registrations: tuple, connection: dict, expected: str,
            binary: Path | None, directory: Path) -> None:
    context = multiprocessing.get_context("spawn")
    ready, release = context.Queue(), context.Event()
    process = context.Process(target=child_service, args=(options, registrations, ready, release))
    process.start()
    try:
        started = ready.get(timeout=15)
        with Peer(started["endpoint"]) as owner, Peer(started["endpoint"]) as bot:
            owner.login("alice")
            bot.login("studio")
            restored = payload(owner.request(MessageType.PROFILE_GET_REQUEST, {}), "profile_response")
            assert restored["username"] == expected
            if binary:
                sdk(started["endpoint"], binary, directory, connection, "child-set", "child_username")
            else:
                assert payload(bot.request(SET_USERNAME, intent(connection, "child_username")), RESPONSE)["changed"]
    finally:
        release.set()
        process.join(15)
    assert process.exitcode == 0
    restored = ServerApplication(**options, business_bot_registrations=registrations,
                                 business_bot_execution_enabled=True)
    assert restored.state.users["u_alice"].public_username == "child_username"
    assert restored.state.users["u_alice"].login_username == "alice"


def check_store(label: str, directory: Path, binary: Path | None) -> dict:
    directory.mkdir()
    options = {} if label == "memory" else {
        "state_file" if label == "json" else "db_file": str(
            directory / ("state.json" if label == "json" else "state.sqlite3"))}
    app, registrations, identities = fixture(options)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        assert connect(owner, identities["studio"], permissions=257)["execution_permissions"] == 257
        connection = connections(bot)["connections"][0]
        before = photo_state(app)
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
            result = payload(bot.request(SET_USERNAME, intent(connection, "@Owner_New")), RESPONSE)
            assert save.call_count == 1
        assert set(result) == ACK_FIELDS and result["changed"] and result["execution_permissions"] == 257
        assert result["bot_user_id"] == bot.actor and result["owner_user_id"] == owner.actor
        assert app.state.users["u_alice"].public_username == "owner_new"
        unchanged_except_username(before, photo_state(app))
        for peer in (owner, bob):
            payload(peer.request(MessageType.PROFILE_GET_REQUEST, {}), "profile_response")
            hints = [event for event in peer.pending if event["type"] == "peer_profile_username_changed"]
            assert hints and all(event["payload"] == {"user_id": owner.actor} for event in hints)
            peer.pending.clear()
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
            assert not payload(bot.request(SET_USERNAME, intent(connection, "OWNER_NEW")), RESPONSE)["changed"]
            assert save.call_count == 0
        malformed = check_sdk_ack(app, endpoint, directory, binary, connection, "owner_new")
        payload(bob.request(MessageType.PROFILE_USERNAME_UPDATE_REQUEST, {"username": "reserved_name"}),
                "profile_response")
        before = photo_state(app)
        error(bot.request(SET_USERNAME, intent(connection, "RESERVED_NAME")), "username_taken")
        # Authorization precedes availability, including a known occupied username.
        error(bob.request(SET_USERNAME, intent(connection, "reserved_name")), "conversation_permission_denied")
        error(bot.request(SET_USERNAME, {**intent(connection), "owner_user_id": "u_bob"}),
              "conversation_permission_denied")
        error(bot.request(SET_USERNAME, {**intent(connection), "connection_id": "business:u_alice:999"}),
              "conversation_permission_denied")
        invalid = [None, True, 7, [], "four", "x" * 33, "1invalid", "has-dash", "has space", "中文用户", "@"]
        for value in invalid:
            error(bot.request(SET_USERNAME, intent(connection, value)), "invalid_profile_username")
        for value in ({**intent(connection), "extra": True}, {"owner_user_id": "u_alice"}, []):
            error(bot.request(SET_USERNAME, value))
        assert photo_state(app) == before
        with patch.object(app.state, "save_runtime_state", side_effect=RuntimeError("owned username save failure")):
            error(bot.request(SET_USERNAME, intent(connection, "after_fault")), "unknown")
        assert photo_state(app) == before
        app.state.account_features["u_alice"]["premium"] = False
        denied = photo_state(app)
        error(bot.request(SET_USERNAME, intent(connection)), "conversation_permission_denied")
        assert photo_state(app) == denied
        app.state.account_features["u_alice"]["premium"] = True
        with patch.dict(app.business_bots._registrations, {}, clear=True):
            before = photo_state(app)
            error(bot.request(SET_USERNAME, intent(connection)), "conversation_permission_denied")
            assert photo_state(app) == before
        with Peer(endpoint) as other_bot:
            other_bot.login("studio_global")
            before = photo_state(app)
            error(other_bot.request(SET_USERNAME, intent(connection)), "conversation_permission_denied")
            assert photo_state(app) == before
        # Canonical ordinary owner writes use the same authority-preserving data path.
        original_login = app.state.users["u_alice"].login_username
        canonical = payload(owner.request(MessageType.PROFILE_USERNAME_UPDATE_REQUEST,
            {"username": " ordinary_owner "}), "profile_response")
        assert canonical["username"] == "ordinary_owner"
        assert app.state.users["u_alice"].login_username == original_login
        before = photo_state(app)
        maximum = "a" + "z" * 31
        if binary:
            sdk(endpoint, binary, directory, connection, "maximum", maximum)
        else:
            assert payload(bot.request(SET_USERNAME, intent(connection, maximum)), RESPONSE)["changed"]
        assert app.state.users["u_alice"].public_username == maximum
        unchanged_except_username(before, photo_state(app))
        details = payload(bob.request(MessageType.PEER_PROFILE_DETAILS_REQUEST,
            {"conversation_id": "conv_alice_bob"}), "peer_profile_details_response")
        assert details["username"] == maximum and "login_username" not in details and "email" not in details
        peer_malformed = check_peer_sdk(app, endpoint, directory, binary, maximum)
        removed = payload(bot.request(SET_USERNAME, intent(connection, "")), RESPONSE)
        assert removed["changed"] and app.state.users["u_alice"].public_username == ""
        assert app.state.users["u_alice"].login_username == original_login
        details = payload(bob.request(MessageType.PEER_PROFILE_DETAILS_REQUEST,
            {"conversation_id": "conv_alice_bob"}), "peer_profile_details_response")
        assert details["username"] == ""
        with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
            assert not payload(bot.request(SET_USERNAME, intent(connection, "")), RESPONSE)["changed"]
            assert save.call_count == 0
        if binary:
            requests = []
            original = app.dispatch

            def counted(message, **kwargs):
                if message.get("type") == SET_USERNAME.value:
                    requests.append(deepcopy(message["payload"]))
                return original(message, **kwargs)

            dropped = []

            def configure(server):
                dropped.append(drop_first_reply(server,
                    lambda response: response.get("type") == RESPONSE, "connection_id"))

            with patch.object(app, "dispatch", counted), local_server(app, configure) as lossy:
                sdk(lossy, binary, directory, connection, "lost-ack", "persist_username",
                    expected_error="transport_error")
            assert dropped == [[connection["connection_id"]]] and len(requests) == 1
            assert app.state.users["u_alice"].public_username == "persist_username"
        else:
            payload(bot.request(SET_USERNAME, intent(connection, "persist_username")), RESPONSE)
        assert app.state.users["u_alice"].login_username == original_login
        old_connection = connection
        connect(owner, identities["studio"], permissions=1)
        before = photo_state(app)
        error(bot.request(SET_USERNAME, intent(old_connection)), "conversation_permission_denied")
        assert photo_state(app) == before
        connect(owner, identities["studio"], permissions=257)
        connection = connections(bot)["connections"][0]
    if options:
        restart(options, registrations, connection, "persist_username", binary, directory)
    return {"store": label, "minimal257": True, "exact_ack_fields": 6,
        "canonical_normalization_collision_remove_noop": True, "invalid_values": len(invalid),
        "login_and_unrelated_data_preserved": True, "one_save_rollback": True,
        "user_id_only_owner_peer_hints": True, "authority_before_availability": True,
        "new_process": bool(options), "sdk": bool(binary), "malformed_acks": malformed,
        "peer_username_malformed": peer_malformed, "peer_username_not_private_login": True,
        "lost_ack_single_request": bool(binary)}


def check_legacy(directory: Path, binary: Path | None) -> dict:
    directory.mkdir()
    app, _, identities = fixture({"db_file": str(directory / "legacy.sqlite3")})
    ceilings = (3, 7, 15, 31, 63, 127, 255)
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        incoming(bob, "Actual recent peer message for legacy username policy")
        for ceiling in ceilings:
            connect(owner, identities["studio"], permissions=511)
            app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] = ceiling
            app.state.save_runtime_state()
            before = photo_state(app)
            status = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
            assert status["execution_permissions"] == ceiling
            assert status["pending_execution_permissions"] == 511 & ~ceiling
            chat = get(owner)
            assert chat["execution_permissions"] == ceiling & 31
            assert chat["pending_execution_permissions"] == 31 & ~ceiling
            connection = connections(bot)["connections"][0]
            error(bot.request(SET_USERNAME, intent(connection)), "conversation_permission_denied")
            connect(owner, identities["studio"], permissions=511)
            assert photo_state(app) == before
            sdk_run(binary, endpoint, directory, {"mode": "owner-policy", "username": "alice",
                "conversation_id": "conv_alice_bob", "expected_mask": ceiling,
                "expected_chat_mask": ceiling & 31, "expected_pending_mask": 511 & ~ceiling,
                "expected_chat_pending_mask": 31 & ~ceiling}, "legacy-" + str(ceiling))
            payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
            runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
            assert runtime["activation_permissions"] == ceiling
            current = connections(bot)["connections"][0]
            before_denied = photo_state(app)
            error(bot.request(SET_USERNAME, intent(current)), "conversation_permission_denied")
            assert photo_state(app) == before_denied
            connect(owner, identities["studio"], permissions=257)
            assert app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] == 511
            assert app.business_bots.get("u_alice")["execution_permissions"] == 257
        assert payload(bot.request(SET_USERNAME, intent(connections(bot)["connections"][0])), RESPONSE)["changed"]
    return {"ceilings": list(ceilings), "get_noop_internal_cleanup_preserve": True, "genuine_change511": True,
            "chat_permissions_remain31": True}


def check_authority_race() -> dict:
    app, _, identities = fixture({})
    entered, release, revoker_entered, revoked = (threading.Event() for _ in range(4))
    original = app.state.save_runtime_state
    results, errors = {}, []

    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        connect(owner, identities["studio"], permissions=257)
        connection = connections(bot)["connections"][0]

        def write():
            try:
                # Server worker names differ; mark the write by its canonical value instead.
                results["write"] = bot.request(SET_USERNAME, intent(connection, "race_username"))
            except BaseException as exc:
                errors.append(exc)

        def revoke():
            try:
                revoker_entered.set()
                results["revoke"] = connect(owner, identities["studio"], permissions=1)
                revoked.set()
            except BaseException as exc:
                errors.append(exc)

        def held_canonical_save():
            if app.state.users["u_alice"].public_username == "race_username" and not entered.is_set():
                entered.set()
                assert release.wait(8), "Username save barrier was not released"
            original()

        with patch.object(app.state, "save_runtime_state", held_canonical_save):
            writer = threading.Thread(target=write, name="owned-username-write")
            writer.start()
            assert entered.wait(5), "Canonical username save was not reached"
            revoker = threading.Thread(target=revoke)
            revoker.start()
            try:
                assert revoker_entered.wait(3) and not revoked.wait(0.15)
            finally:
                release.set()
                writer.join(10)
                revoker.join(10)
        assert not writer.is_alive() and not revoker.is_alive() and not errors, errors
        assert payload(results["write"], RESPONSE)["changed"]
        assert results["revoke"]["execution_permissions"] == 1
        before = photo_state(app)
        error(bot.request(SET_USERNAME, intent(connection)), "conversation_permission_denied")
        assert photo_state(app) == before
    return {"held_save_serializes_revoke": True, "old_cid_denied_unchanged": True}


def check_global_scope_and_hints() -> dict:
    app, _, identities = fixture({})
    with (
        local_server(app) as endpoint,
        Peer(endpoint) as owner,
        Peer(endpoint) as bot,
        Peer(endpoint) as bob,
        Peer(endpoint) as unrelated,
    ):
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        unrelated.login("humanbot")
        # Reply2 is required to expose the existing per-chat pause control.
        # Username's independent minimum257 is exercised separately in every store.
        connect(owner, identities["studio"], permissions=259)
        incoming(bob, "Actual recent peer message for username consent scope")
        payload(update(owner, get(owner), "pause"), "business_bot_chat_response")
        connection = connections(bot)["connections"][0]
        assert payload(bot.request(SET_USERNAME, intent(connection, "global_pause")), RESPONSE)["changed"]
        payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
        connection = connections(bot)["connections"][0]
        assert payload(bot.request(SET_USERNAME, intent(connection, "global_exclude")), RESPONSE)["changed"]
        for index, (blocker, target) in enumerate(((owner, bob), (bob, owner))):
            blocked = blocker.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": target.actor})
            assert blocked["type"] != "error" and app.presence_service.privacy.blocked_pair(owner.actor, bob.actor)
            for peer in (bob, unrelated):
                payload(peer.request(MessageType.PROFILE_GET_REQUEST, {}), "profile_response")
                peer.pending.clear()
            assert payload(bot.request(SET_USERNAME, intent(connection, "blocked_username" + str(index))), RESPONSE)["changed"]
            for peer in (bob, unrelated):
                payload(peer.request(MessageType.PROFILE_GET_REQUEST, {}), "profile_response")
                assert not any(event["type"] == "peer_profile_username_changed"
                    and event["payload"].get("user_id") == owner.actor for event in peer.pending)
            assert blocker.request(MessageType.UNBLOCK_USER_REQUEST,
                {"target_user_id": target.actor})["type"] != "error"
    return {"chat_pause_exclusion_independent": True, "both_block_directions_suppress_hint": True,
            "no_unrelated_broadcast": True}


def check_competing_uniqueness() -> dict:
    app, _, identities = fixture({})
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        connect(owner, identities["studio"], permissions=257)
        connection = connections(bot)["connections"][0]
        for index in range(6):
            start = threading.Barrier(3)
            results, failures = [], []
            username = "competing_user" + str(index)

            def request(peer: Peer, kind: MessageType, value: dict) -> None:
                try:
                    start.wait(5)
                    results.append(peer.request(kind, value))
                except BaseException as exc:
                    failures.append(exc)

            threads = [threading.Thread(target=request, args=(bot, SET_USERNAME, intent(connection, username))),
                       threading.Thread(target=request, args=(bob, MessageType.PROFILE_USERNAME_UPDATE_REQUEST,
                                                             {"username": username}))]
            for thread in threads:
                thread.start()
            start.wait(5)
            for thread in threads:
                thread.join(10)
            assert not failures and all(not thread.is_alive() for thread in threads), failures
            assert len(results) == 2 and sum(result["type"] != "error" for result in results) == 1
            error(next(result for result in results if result["type"] == "error"), "username_taken")
            assert sum(user.public_username == username for user in app.state.users.values()) == 1
        assert app.state.users["u_alice"].login_username == "alice"
        assert app.state.users["u_bob"].login_username == "bob"
    return {"competing_bot_owner_rounds": 6, "one_unique_winner_each": True, "login_unchanged": True}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    proof = {"stores": []}
    for label in ("memory", "json", "sqlite"):
        proof["stores"].append(check_store(label, args.evidence_dir / label, args.sdk_binary))
        print("[ok] actual delegated username", label, flush=True)
    proof["legacy"] = check_legacy(args.evidence_dir / "legacy", args.sdk_binary)
    proof["authority_race"] = check_authority_race()
    proof["global_scope_and_hints"] = check_global_scope_and_hints()
    proof["competing_uniqueness"] = check_competing_uniqueness()
    proof["sdk_sha256"] = hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest() if args.sdk_binary else None
    (args.evidence_dir / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
