"""Real delegated bio writes, privacy, persistence and Qt-free SDK acceptance."""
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

from scripts.validate_business_bot_execution import connections, fixture, child_service, incoming
from scripts.validate_business_bot_chats import CHAT, connect, get, update
from scripts.validate_business_bot_name import name_state, sdk_run
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType, ServiceError

SET_BIO = MessageType.BUSINESS_BOT_SET_BIO_REQUEST
RESPONSE = "business_bot_set_bio_response"


def intent(connection: dict, bio: str = "Bot biography") -> dict:
    return {"owner_user_id": "u_alice", "connection_id": connection["connection_id"], "bio": bio}


def hints(peer: Peer) -> list:
    return [frame["payload"] for frame in peer.pending if frame["type"] == "peer_profile_bio_changed"]


def profile(peer: Peer) -> dict:
    return payload(peer.request(MessageType.PROFILE_GET_REQUEST, {}), "profile_response")


def check_sdk_ack(app, endpoint: tuple, directory: Path, binary: Path | None, connection: dict) -> int:
    if binary is None:
        return 0
    original = app.dispatch
    fields = [("bot_user_id", "u_bob"), ("owner_user_id", "u_bob"), ("connection_id", "stale"),
        ("configuration_revision", 0), ("configuration_revision", 2),
        ("execution_permissions", 1), ("execution_permissions", 64), ("execution_permissions", 33),
        ("execution_permissions", 129), ("bio", "Different"), ("bio", None),
        ("bio_limit", 139), ("bio_limit", True), ("changed", 1), ("email", "private")]
    cases = [("payload", key, value) for key, value in fields]
    cases += [("envelope", "actor_user_id", "u_bob"), ("envelope", "session_id", "foreign"),
        ("envelope", "type", "profile_response")]
    for index, (scope, key, value) in enumerate(cases):
        seen = []

        def corrupted(message, **kwargs):
            response = original(message, **kwargs)
            if message.get("type") == SET_BIO.value:
                assert response["type"] == RESPONSE and not response["payload"]["changed"]
                response = deepcopy(response)
                target = response["payload"] if scope == "payload" else response
                target[key] = value
                seen.append(True)
            return response

        before = name_state(app)
        with patch.object(app, "dispatch", corrupted):
            sdk_run(binary, endpoint, directory, {"mode": "set-bio", **intent(connection),
                "expected_error": "bad_response"}, "sdk-malformed-" + str(index))
        assert seen == [True] and name_state(app) == before
    return len(cases)


def check_restart(options: dict, registrations: tuple, connection: dict, bio: str) -> None:
    context = multiprocessing.get_context("spawn")
    ready, release = context.Queue(), context.Event()
    process = context.Process(target=child_service, args=(options, registrations, ready, release))
    process.start()
    try:
        result = ready.get(timeout=15)
        with Peer(result["endpoint"]) as owner, Peer(result["endpoint"]) as bot:
            owner.login("alice")
            bot.login("studio")
            assert profile(owner)["bio"] == bio
            assert connections(bot)["connections"][0]["connection_id"] == connection["connection_id"]
            changed = payload(bot.request(SET_BIO, intent(connection, "Production restart bio")), RESPONSE)
            assert changed["changed"] and changed["bio"] == "Production restart bio"
    finally:
        release.set()
        process.join(15)
    assert process.exitcode == 0
    restored = ServerApplication(**options, business_bot_registrations=registrations,
                                 business_bot_execution_enabled=True)
    assert restored.state.users["u_alice"].bio == "Production restart bio"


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

    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, \
            Peer(endpoint) as bob, Peer(endpoint) as companion:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        companion.login("alice")
        status = connect(owner, identities["studio"], permissions=65)
        assert status["execution_permissions"] == 65 and not status["pending_execution_permissions"]
        connection = connections(bot)["connections"][0]
        assert get(owner)["execution_permissions"] == 1
        with patch.object(app.state, "save_runtime_state", saving):
            start = len(writes)
            result = payload(bot.request(SET_BIO, intent(connection)), RESPONSE)
            assert set(result) == {"bot_user_id", "owner_user_id", "connection_id",
                "configuration_revision", "execution_permissions", "bio", "bio_limit", "changed"}
            assert result["changed"] and result["bio"] == "Bot biography" and result["bio_limit"] == 140
            assert len(writes) == start + 1
            assert profile(companion)["bio"] == "Bot biography" and hints(companion) == [{"user_id": "u_alice"}]
            assert not payload(bob.request(MessageType.PEER_PROFILE_DETAILS_REQUEST,
                {"conversation_id": CHAT}), "peer_profile_details_response")["bio"]
            assert not hints(bob)
            companion.pending.clear()
            assert not payload(bot.request(SET_BIO, intent(connection)), RESPONSE)["changed"]
            profile(companion)
            assert len(writes) == start + 1 and not hints(companion)
            for raw, canonical in [("\r\n  Multi\r\nline\rBio\n  ", "Multi line Bio"),
                    (chr(0x1f600) * 140, chr(0x1f600) * 140), ("Middle\tTab", "Middle\tTab"),
                    ("\u2000Edge\u3000", "Edge"), ("", "")]:
                updated = payload(bot.request(SET_BIO, intent(connection, raw)), RESPONSE)
                assert updated["bio"] == canonical and profile(owner)["bio"] == canonical
                assert result["bio"] == "Bot biography", "Earlier response changed after later write"
            before = name_state(app)
            for extra in [{"bio": "A" * 141}, {"bio": chr(0x1f600) * 141}, {"bio": "N\x00L"},
                    {"bio": None}, {"bio": True}, {"bio": []}, {"email": "extra"},
                    {"owner_user_id": []}, {"connection_id": "stale"}]:
                response = bot.request(SET_BIO, {**intent(connection), **extra})
                assert response["type"] == "error", response
                assert name_state(app) == before
            count = len(writes)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned-save-failure")):
                error(bot.request(SET_BIO, intent(connection)), "unknown")
            assert name_state(app) == before and len(writes) == count
        # Existing self API's lower entitlement limit remains70; no Bot grant bypasses Premium.
        app.state.account_features["u_alice"]["premium"] = False
        assert app.auth_service.update_profile_bio("u_alice", chr(0x1f600) * 70).bio == chr(0x1f600) * 70
        try:
            app.auth_service.update_profile_bio("u_alice", "A" * 71)
            raise AssertionError("Self non-Premium limit bypassed")
        except ServiceError as exc:
            assert exc.code.value == "invalid_profile_bio"
        error(bot.request(SET_BIO, intent(connection)), "conversation_permission_denied")
        app.state.account_features["u_alice"]["premium"] = True
        # The same privacy publication path handles set and clear without sending private fields.
        rule = payload(owner.request(MessageType.PROFILE_BIO_PRIVACY_GET_REQUEST, {}), "profile_bio_privacy_response")
        payload(owner.request(MessageType.PROFILE_BIO_PRIVACY_UPDATE_REQUEST,
            {"revision": rule["revision"], "audience": "everybody"}), "profile_bio_privacy_response")
        # Drain the earlier privacy-rule publication before measuring the next data change.
        bob.request(MessageType.PEER_PROFILE_DETAILS_REQUEST, {"conversation_id": CHAT})
        bob.pending.clear()
        payload(bot.request(SET_BIO, intent(connection)), RESPONSE)
        details = payload(bob.request(MessageType.PEER_PROFILE_DETAILS_REQUEST,
            {"conversation_id": CHAT}), "peer_profile_details_response")
        assert details["bio"] == "Bot biography" and "email" not in details
        assert hints(bob) == [{"user_id": "u_alice"}]
        before = name_state(app)
        for context in (patch.object(app.business_bots, "execution_enabled", False),
                        patch.dict(app.state.account_features["u_alice"], {"premium": False}),
                        patch.dict(app.business_bots._registrations, {}, clear=True)):
            with context:
                error(bot.request(SET_BIO, intent(connection)), "conversation_permission_denied")
            assert name_state(app) == before
        gate = threading.Barrier(3)
        results, failures = [], []

        def competing(value: str) -> None:
            try:
                with Peer(endpoint) as writer:
                    writer.login("studio")
                    gate.wait(5)
                    results.append((value, payload(writer.request(SET_BIO, intent(connection, value)), RESPONSE)))
            except BaseException as exc:
                failures.append(repr(exc))

        workers = [threading.Thread(target=competing, args=(value,)) for value in ("First concurrent bio", "Second concurrent bio")]
        for worker in workers:
            worker.start()
        gate.wait(5)
        for worker in workers:
            worker.join(15)
            assert not worker.is_alive()
        assert not failures and len(results) == 2, failures
        assert all(result["bio"] == value for value, result in results)
        payload(bot.request(SET_BIO, intent(connection)), RESPONSE)
        malformed = check_sdk_ack(app, endpoint, directory, binary, connection)
        sdk_run(binary, endpoint, directory, {"mode": "set-bio", **intent(connection, "\r\n SDK\nBio "),
            "expected_bio": "SDK Bio"}, "sdk-normalized")
        sdk_run(binary, endpoint, directory, {"mode": "set-bio", **intent(connection, chr(0x1f600) * 140),
            "expected_bio": chr(0x1f600) * 140}, "sdk-140-supplementary")
        payload(bot.request(SET_BIO, intent(connection)), RESPONSE)
        bob.request(MessageType.PEER_PROFILE_DETAILS_REQUEST, {"conversation_id": CHAT})
        bob.pending.clear()
        payload(bot.request(SET_BIO, intent(connection, "")), RESPONSE)
        assert not payload(bob.request(MessageType.PEER_PROFILE_DETAILS_REQUEST,
            {"conversation_id": CHAT}), "peer_profile_details_response")["bio"]
        assert hints(bob) == [{"user_id": "u_alice"}]
        # Pausing a message-capable connection remains independent of global bio consent.
        connect(owner, identities["studio"], permissions=67)
        connection = connections(bot)["connections"][0]
        payload(update(owner, get(owner), "pause"), "business_bot_chat_response")
        payload(bot.request(SET_BIO, intent(connection)), RESPONSE)
        status = connect(owner, identities["studio"], permissions=65,
            recipients={"all_except": True, "include_types": [], "include_users": [],
                        "exclude_types": [], "exclude_users": ["u_bob"]})
        connection = connections(bot)["connections"][0]
        payload(bot.request(SET_BIO, intent(connection, "Outside chat scope")), RESPONSE)
        # Restore through actual configuration helper's canonical recipient policy.
        connect(owner, identities["studio"], permissions=65)
        connection = connections(bot)["connections"][0]
        payload(bot.request(SET_BIO, intent(connection)), RESPONSE)
        prior = deepcopy(connection)
        connect(owner, identities["studio"], permissions=1)
        before = name_state(app)
        error(bot.request(SET_BIO, intent(prior)), "conversation_permission_denied")
        current = connections(bot)["connections"][0]
        error(bot.request(SET_BIO, intent(current)), "conversation_permission_denied")
        assert name_state(app) == before
        connect(owner, identities["studio"], permissions=65)
        connection = connections(bot)["connections"][0]
        payload(bot.request(SET_BIO, intent(connection)), RESPONSE)
    if label != "memory":
        check_restart(options, registrations, connection, "Bot biography")
    return {"store": label, "canonical_limits_noop_rollback": True, "privacy_owner_hints": True,
        "minimal65_chat_independent": True, "revoked_old_and_current_denied": True,
        "malformed_sdk_acks": malformed, "durable_new_process": label != "memory"}


def check_authority_race() -> dict:
    app, _, identities = fixture({})
    entered, release, revoker_entered, revoked = (threading.Event() for _ in range(4))
    save, dispatch = app.state.save_runtime_state, app.dispatch
    results, errors = {}, []

    def held_save():
        if not entered.is_set():
            entered.set()
            assert release.wait(10), "Owned bio transaction was not released"
        save()

    def traced(message, **kwargs):
        if message.get("type") == MessageType.BUSINESS_BOTS_UPDATE_REQUEST.value:
            revoker_entered.set()
        return dispatch(message, **kwargs)

    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
        owner.login("alice")
        bot.login("studio")
        connect(owner, identities["studio"], permissions=65)
        connection = connections(bot)["connections"][0]
        owner_configuration = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))

        def rename():
            try:
                results["name"] = payload(bot.request(SET_BIO, intent(connection)), RESPONSE)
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
            assert entered.wait(5), "Actual bio mutation did not reach durable save"
            revoker = threading.Thread(target=revoke)
            revoker.start()
            try:
                assert revoker_entered.wait(5), "Actual owner revocation did not enter dispatcher"
                assert not revoked.is_set(), "Revocation crossed an incomplete canonical bio transaction"
            finally:
                release.set()
            for thread in (writer, revoker):
                thread.join(15)
                assert not thread.is_alive(), "Actual bio/revocation lock order did not finish"
        assert not errors and results["name"]["bio"] == "Bot biography", errors
        assert results["revoke"]["execution_permissions"] == 1
        before = name_state(app)
        error(bot.request(SET_BIO, intent(connection)), "conversation_permission_denied")
        assert name_state(app) == before
    return {"real_tcp_bio_save_blocks_revocation": True, "retired_connection_denied": True}


def check_legacy(directory: Path, binary: Path | None) -> dict:
    directory.mkdir()
    app, _, identities = fixture({"db_file": str(directory / "legacy.sqlite3")})
    ceilings = []
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        incoming(bob, "Actual recent peer message for legacy message-policy checks")
        for ceiling in (3, 7, 15, 31, 63):
            connect(owner, identities["studio"], permissions=127)
            runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
            runtime["activation_permissions"] = ceiling
            app.state.save_runtime_state()
            before = name_state(app)
            status = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
            assert status["execution_permissions"] == ceiling
            assert status["pending_execution_permissions"] == 127 & ~ceiling
            connection = connections(bot)["connections"][0]
            error(bot.request(SET_BIO, intent(connection)), "conversation_permission_denied")
            connect(owner, identities["studio"], permissions=127)
            assert name_state(app) == before
            sdk_run(binary, endpoint, directory, {"mode": "owner-policy", "username": "alice",
                "conversation_id": CHAT, "expected_mask": ceiling, "expected_chat_mask": ceiling & 31,
                "expected_pending_mask": 127 & ~ceiling, "expected_chat_pending_mask": 31 & ~ceiling},
                "sdk-ceiling-" + str(ceiling))
            # Restricting one peer retires the CID but cannot activate a new global bio right.
            payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
            runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
            assert runtime["activation_permissions"] == ceiling
            connect(owner, identities["studio"], permissions=65)
            assert app.business_bots.get("u_alice")["execution_permissions"] == 65
            assert app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] == 255
            ceilings.append(ceiling)
        connection = connections(bot)["connections"][0]
        payload(bot.request(SET_BIO, intent(connection)), RESPONSE)
    return {"historical_ceilings": ceilings, "genuine_owner_change255": True,
            "get_noop_internal_restriction_preserve": True}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    proof = {"stores": []}
    for label in ("memory", "json", "sqlite"):
        proof["stores"].append(check_store(label, args.evidence_dir / label, args.sdk_binary))
        print("[ok] actual global Bot bio", label, flush=True)
    proof["authority_race"] = check_authority_race()
    proof["legacy"] = check_legacy(args.evidence_dir / "legacy", args.sdk_binary)
    proof["sdk_sha256"] = hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest() if args.sdk_binary else None
    (args.evidence_dir / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
