"""Actual own-session Bot sent deletion, durable canonical transaction and strict SDK."""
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
from scripts.validate_business_bot_execution import fixture, connections, incoming, reply_intent
from scripts.validate_business_bots import payload, error
from scripts.validate_connection_resume import Peer, local_server, drop_first_reply
from server.server.app import ServerApplication
from server.server.business_bot_runtime import MAX_BOT_DELETION_RECEIPTS, retained_bot_message_ids
from server.server.protocol import MessageType
from server.server.services.message_deletion_receipts import MessageDeletionReceipts

DELETE = MessageType.BUSINESS_BOT_DELETE_MESSAGES_REQUEST
RESPONSE = "business_bot_delete_messages_response"


def delete_intent(connection: dict, message_ids: list[str], request_id: str = "a" * 32, **extra) -> dict:
    return {"owner_user_id": connection["owner_user_id"], "connection_id": connection["connection_id"],
        "pause_revision": connection["pause_revision"], "conversation_id": CHAT,
        "message_ids": list(message_ids), "request_id": request_id, **extra}


def sent(bot: Peer, connection: dict, key: str, text: str = "Actual Bot sent deletion target") -> dict:
    return payload(bot.request(MessageType.BUSINESS_BOT_REPLY_REQUEST,
        reply_intent(connection, request_id=key, text=text)), "business_bot_reply_response")


def snapshot(app: ServerApplication) -> tuple:
    return deepcopy((app.state.conversations, app.state.account_features,
                     app.state.history_views, app.state.attachments))


def restarted(options: dict, registrations: tuple, request: dict, ready, release) -> None:
    app = ServerApplication(**options, business_bot_registrations=registrations,
                            business_bot_execution_enabled=True)
    with local_server(app) as endpoint, Peer(endpoint) as bot:
        bot.login("studio")
        before = snapshot(app)
        result = payload(bot.request(DELETE, request), RESPONSE)
        assert result["replayed"] and result["deleted_message_ids"] == request["message_ids"]
        assert snapshot(app) == before
        ready.put({"pid": os.getpid(), "parent": os.getppid(), "replay_without_mutation": True})
        assert release.wait(25)


def verify_store(label: str, directory: Path, sdk_binary: Path | None) -> dict:
    directory.mkdir()
    options = {"attachment_dir": str(directory / "blobs")}
    if label != "memory":
        options["state_file" if label == "json" else "db_file"] = str(
            directory / ("state.json" if label == "json" else "state.sqlite3"))
    app, registrations, identities = fixture(options)
    sdk_runs, malformed_witnesses = [], []

    def sdk(endpoint: tuple, scenario: dict, name: str) -> None:
        if sdk_binary is None:
            return
        source = directory / (name + ".json")
        source.write_text(json.dumps(scenario), encoding="utf-8")
        result = subprocess.run([str(sdk_binary.resolve()), str(endpoint[1]), str(source)],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
        (directory / (name + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (name, result.stderr[-1800:])
        sdk_runs.append(name)

    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        assert connect(owner, identities["studio"], permissions=15)["execution_permissions"] == 15
        connection = connections(bot)["connections"][0]
        received = incoming(bob, "Received is not DeleteSent")
        first = sent(bot, connection, "a" * 32)
        second = sent(bot, connection, "second-owned")
        own = payload(owner.request(MessageType.MESSAGE_SEND,
            {"conversation_id": CHAT, "text": "Owner output is not Bot output"}), "message_deliver")
        payload(owner.request(MessageType.DRAFT_SAVE_REQUEST, {"conversation_id": CHAT,
            "text": "Unfinished owner text", "reply_to_message_id": first["message_id"]}), "draft_save_response")
        draft = deepcopy(app.drafts_service.get("u_alice", CHAT))
        request = delete_intent(connection, [first["message_id"], second["message_id"]])
        before = snapshot(app)
        for actor in (owner, bob):
            error(actor.request(DELETE, request), "conversation_permission_denied")
        for extra in ({"owner_user_id": "u_bob"}, {"connection_id": "business:u_alice:0"},
                      {"conversation_id": "conv_missing"},
                      {"message_ids": [first["message_id"], own["message_id"]]},
                      {"message_ids": [first["message_id"], received["message_id"]]}):
            assert bot.request(DELETE, {**request, **extra})["type"] == "error"
            assert snapshot(app) == before
        malformed = ({"owner_user_id": []}, {"message_ids": []}, {"message_ids": [True]},
            {"message_ids": [first["message_id"]] * 2}, {"message_ids": ["m" + str(i) for i in range(101)]},
            {"request_id": "A" * 32}, {"request_id": True}, {"pause_revision": True},
            {"pause_revision": -1}, {"for_everyone": False}, {"business_bot": identities["studio"]})
        for extra in malformed:
            assert bot.request(DELETE, {**request, **extra})["type"] == "error"
            assert snapshot(app) == before
        row = next(m for m in app.state.conversations[CHAT].messages if m["message_id"] == first["message_id"])
        original_row = deepcopy(row)
        for field, value in (("deleted", True), ("scheduled", True),
                             ("business_bot", {"id": identities["studio_global"], "name": "Other", "username": "other"})):
            row[field] = value
            unchanged = snapshot(app)
            error(bot.request(DELETE, request), "conversation_permission_denied")
            assert snapshot(app) == unchanged
            row.clear()
            row.update(original_row)
        with patch.object(app.chat_service, "hidden_message_ids", return_value={first["message_id"]}):
            error(bot.request(DELETE, request), "conversation_permission_denied")
        assert snapshot(app) == before
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned deletion commit failure")):
            error(bot.request(DELETE, request), "unknown")
        assert snapshot(app) == before
        # Identical caller key belongs to three separate namespaces.
        payload(owner.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST,
            {"conversation_id": CHAT, "message_ids": [own["message_id"]],
             "for_everyone": True, "request_id": "a" * 32}), "message_delete_batch_response")
        result = payload(bot.request(DELETE, request), RESPONSE)
        assert not result["replayed"] and result["for_everyone"]
        assert result["deleted_message_ids"] == request["message_ids"]
        assert app.drafts_service.get("u_alice", CHAT) == draft
        runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
        assert "a" * 32 in runtime["receipts"] and "a" * 32 in runtime["deletions"]
        assert "a" * 32 in app.state.account_features["u_alice"]["message_deletions"]
        before = snapshot(app)
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Replay saved again")):
            replay = payload(bot.request(DELETE, {**request, "message_ids": list(reversed(request["message_ids"]))}), RESPONSE)
            assert replay["replayed"]
        assert snapshot(app) == before
        error(bot.request(DELETE, {**request, "message_ids": [received["message_id"]]}), "business_bots_conflict")
        assert snapshot(app) == before
        for peer in (owner, bob):
            peer.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {})
            events = [event for event in peer.pending if event.get("type") == "message_deleted"
                      and event["payload"]["message_id"] in request["message_ids"]]
            assert len(events) == 2 and all(e["actor_user_id"] == "u_alice" for e in events)
            assert all(e["unread_state"]["user_id"] == peer.actor for e in events)
        assert identities["studio"] not in app.state.conversations[CHAT].participant_user_ids
        assert all("unread_state" not in event and "preferences_state" not in event for event in bot.pending)
        sdk(endpoint, {"mode": "delete", **request, "expected_replayed": 1}, "sdk-healthy-replay")
        sdk(endpoint, {"mode": "local", "owner_user_id": "u_alice", "connection_id": connection["connection_id"]},
            "sdk-local-invalid")
        if sdk_binary is not None:
            original_dispatch = app.dispatch
            mutations = [
                lambda r: r.__setitem__("type", "business_bot_mark_read_response"),
                lambda r: r.__setitem__("session_id", "wrong-owned-session"),
                lambda r: r["payload"].__setitem__("bot_user_id", "u_bob"),
                lambda r: r["payload"].__setitem__("owner_user_id", "u_bob"),
                lambda r: r["payload"].__setitem__("connection_id", "business:u_alice:0"),
                lambda r: r["payload"].__setitem__("pause_revision", True),
                lambda r: r["payload"].__setitem__("execution_permissions", 7),
                lambda r: r["payload"].__setitem__("request_id", "b" * 32),
                lambda r: r["payload"].__setitem__("deleted_message_ids", []),
                lambda r: r["payload"].__setitem__("deleted_message_ids", [first["message_id"]] * 2),
                lambda r: r["payload"].__setitem__("peer_user_id", "u_alice"),
                lambda r: r["payload"].__setitem__("for_everyone", False),
                lambda r: r["payload"].__setitem__("replayed", 1),
            ]
            for index, mutation in enumerate(mutations):
                witnessed = []
                def corrupt(message, **kwargs):
                    response = original_dispatch(message, **kwargs)
                    if response.get("type") == RESPONSE:
                        response = deepcopy(response)
                        mutation(response)
                        witnessed.append(message["type"])
                    return response
                unchanged = snapshot(app)
                with patch.object(app, "dispatch", side_effect=corrupt):
                    sdk(endpoint, {"mode": "delete", **request, "expected_error": "bad_response"},
                        f"sdk-malformed-{index:02d}")
                assert witnessed == [DELETE.value] and snapshot(app) == unchanged
                malformed_witnesses.append(index)
            sdk(endpoint, {"mode": "delete", **request, "expected_replayed": 1}, "sdk-final-healthy-replay")
            committed = sent(bot, connection, "fresh-malformed-ack")
            committed_request = delete_intent(connection, [committed["message_id"]], "9" * 32)
            witnessed = []
            def corrupt_committed(message, **kwargs):
                response = original_dispatch(message, **kwargs)
                if response.get("type") == RESPONSE:
                    assert not response["payload"]["replayed"]
                    response = deepcopy(response)
                    response["payload"]["for_everyone"] = False
                    witnessed.append(message["type"])
                return response
            with patch.object(app, "dispatch", side_effect=corrupt_committed):
                sdk(endpoint, {"mode": "delete", **committed_request, "expected_error": "bad_response"},
                    "sdk-committed-malformed")
            assert witnessed == [DELETE.value]
            unchanged = snapshot(app)
            sdk(endpoint, {"mode": "delete", **committed_request, "expected_replayed": 1},
                "sdk-committed-malformed-retry")
            assert snapshot(app) == unchanged
        paused = payload(update(owner, get(owner), "pause"), "business_bot_chat_response")
        error(bot.request(DELETE, request), "business_bots_conflict")
        error(bot.request(DELETE, {**request, "pause_revision": paused["pause_revision"]}), "conversation_permission_denied")
        resumed = payload(update(owner, paused, "resume"), "business_bot_chat_response")
        connection["pause_revision"] = resumed["pause_revision"]
        request = delete_intent(connection, request["message_ids"])
        features = app.state.account_features["u_alice"]
        features["premium"] = False
        error(bot.request(DELETE, request), "conversation_permission_denied")
        features["premium"] = True
        with patch.dict(app.business_bots._registrations, {}, clear=True):
            error(bot.request(DELETE, request), "conversation_permission_denied")
        assert payload(bot.request(DELETE, request), RESPONSE)["replayed"]
        # A current explicit9 grant can delete same-Bot output from the prior connection.
        prior = sent(bot, connection, "prior-incarnation")
        connect(owner, identities["studio"], permissions=9)
        current = connections(bot)["connections"][0]
        error(bot.request(DELETE, request), "conversation_permission_denied")
        current_request = delete_intent(current, [prior["message_id"]], "c" * 32)
        assert not get(owner)["can_pause"] and get(owner)["execution_permissions"] == 9
        now = app.chat_service._now_ms()
        with patch.object(app.chat_service, "_now_ms", return_value=now + 10 * 86400_000):
            assert payload(bot.request(DELETE, current_request), RESPONSE)["for_everyone"]
        assert payload(bot.request(DELETE, current_request), RESPONSE)["replayed"]
        # Restore Reply for new targets, then race independent authenticated sessions.
        connect(owner, identities["studio"], permissions=15)
        connection = connections(bot)["connections"][0]
        racing = sent(bot, connection, "racing-target")
        race_request = delete_intent(connection, [racing["message_id"]], "d" * 32)
        gate = threading.Barrier(2)
        replies, failures = [], []
        def contender():
            try:
                with Peer(endpoint) as device:
                    device.login("studio")
                    gate.wait(5)
                    replies.append(payload(device.request(DELETE, race_request), RESPONSE))
            except BaseException as exc:
                failures.append(repr(exc))
        workers = [threading.Thread(target=contender) for _ in range(2)]
        for worker in workers:
            worker.start()
        for worker in workers:
            worker.join(10)
        assert not failures and len(replies) == 2 and sum(not r["replayed"] for r in replies) == 1
        fresh = sent(bot, connection, "sdk-fresh-target")
        fresh_request = delete_intent(connection, [fresh["message_id"]], "e" * 32)
        if sdk_binary is not None:
            sdk(endpoint, {"mode": "delete", **fresh_request}, "sdk-fresh-delete")
        else:
            assert not payload(bot.request(DELETE, fresh_request), RESPONSE)["replayed"]
        assert payload(bot.request(DELETE, fresh_request), RESPONSE)["replayed"]
        for username in ("alice", "bob"):
            sdk(endpoint, {"mode": "owner-deleted", "username": username,
                "conversation_id": CHAT, "message_id": fresh["message_id"]},
                f"sdk-{username}-deleted-sync-history-delta-cache")
        assert fresh["message_id"] in retained_bot_message_ids(app.state.account_features["u_alice"])
        final_request = fresh_request
    process_proof = None
    if label != "memory":
        context = multiprocessing.get_context("spawn")
        ready, release = context.Queue(), context.Event()
        child = context.Process(target=restarted, args=(options, registrations, final_request, ready, release))
        child.start()
        try:
            process_proof = ready.get(timeout=20)
            assert process_proof["pid"] == child.pid != os.getpid()
        finally:
            release.set()
            child.join(10)
            assert not child.is_alive() and child.exitcode == 0
    return {"store": label, "actual_tcp": True, "canonical_atomic_rollback": True,
        "three_nonce_namespaces": True, "current_policy_replay": True, "prior_own_without_reply": True,
        "private_owner_peer_push": True, "concurrent_single_mutation": True,
        "restart": process_proof, "sdk_runs": sdk_runs, "witnessed_malformed": len(malformed_witnesses)}


def verify_lost_ack() -> dict:
    app, _, identities = fixture({})
    dropped = []
    def configure(server):
        dropped.append(drop_first_reply(server, lambda r: r.get("type") == RESPONSE, "request_id"))
    with local_server(app, configure) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bob:
        owner.login("alice")
        bob.login("bob")
        connect(owner, identities["studio"], permissions=15)
        incoming(bob, "Incoming before lost deletion ACK")
        with Peer(endpoint) as bot:
            bot.login("studio")
            connection = connections(bot)["connections"][0]
            target = sent(bot, connection, "lost-origin")
            request = delete_intent(connection, [target["message_id"]], "f" * 32)
            bot.socket.settimeout(.4)
            try:
                bot.request(DELETE, request)
            except TimeoutError:
                pass
            else:
                raise AssertionError("Actual deletion ACK was not lost")
        assert dropped[0] == ["f" * 32]
        unchanged = snapshot(app)
        with Peer(endpoint) as bot:
            bot.login("studio")
            assert payload(bot.request(DELETE, request), RESPONSE)["replayed"]
        assert snapshot(app) == unchanged
    return {"actual_lost_frame": dropped[0], "retry_no_second_mutation": True}


def verify_capacity_and_migration() -> dict:
    app, _, identities = fixture({})
    migration = []
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        connect(owner, identities["studio"], permissions=15)
        incoming(bob, "Actual incoming before migration targets")
        for ceiling in (3, 7):
            current = connections(bot)["connections"][0]
            target = sent(bot, current, f"migration-{ceiling}")
            runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
            runtime.pop("deletions")
            if ceiling == 3:
                runtime.pop("activation_permissions")
            else:
                runtime["activation_permissions"] = ceiling
            before = snapshot(app)
            status = get(owner)
            assert status["execution_permissions"] == ceiling
            assert status["pending_execution_permissions"] == 15 & ~ceiling
            assert snapshot(app) == before
            connect(owner, identities["studio"], permissions=15)
            assert snapshot(app) == before
            error(bot.request(DELETE, delete_intent(current, [target["message_id"]])),
                  "conversation_permission_denied")
            payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
            assert app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] == ceiling
            # A genuine owner policy change, rather than GET or internal removal, activates8.
            connect(owner, identities["studio"], permissions=9)
            activated = connections(bot)["connections"][0]
            assert activated["execution_permissions"] == 9
            assert payload(bot.request(DELETE, delete_intent(activated, [target["message_id"]])), RESPONSE)["for_everyone"]
            migration.append({"legacy_ceiling": ceiling, "get_and_noop_preserved": True,
                              "internal_remove_preserved": True, "explicit_change_activated": True})
            connect(owner, identities["studio"], permissions=15)
        current = connections(bot)["connections"][0]
        target = sent(bot, current, "capacity-last-slot")
        overflow = sent(bot, current, "capacity-overflow")
        # Trusted capacity fixture only: these entries do not claim actual message deletions.
        runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
        receipt = {"conversation_id": CHAT, "message_ids": [target["message_id"]],
                   "fingerprint": MessageDeletionReceipts.fingerprint(CHAT, [target["message_id"]], True),
                   "permissions": 8}
        runtime["deletions"] = {f"{index:032x}": deepcopy(receipt)
                                for index in range(MAX_BOT_DELETION_RECEIPTS - 1)}
        request = delete_intent(current, [target["message_id"]], "f" * 32)
        assert not payload(bot.request(DELETE, request), RESPONSE)["replayed"]
        assert len(app.state.account_features["u_alice"]["business_bot_runtime"]["deletions"]) == MAX_BOT_DELETION_RECEIPTS
        before = snapshot(app)
        assert payload(bot.request(DELETE, request), RESPONSE)["replayed"]
        error(bot.request(DELETE, delete_intent(current, [overflow["message_id"]], "e" * 32)), "rate_limited")
        assert snapshot(app) == before
        exported = payload(owner.request(MessageType.ACCOUNT_EXPORT_REQUEST, {}), "account_export_response")
        assert "f" * 32 in exported["profile"]["business_bot_runtime"]["deletions"]
        connect(owner, identities["studio"], permissions=9)
        assert not app.state.account_features["u_alice"]["business_bot_runtime"]["deletions"]
    return {"migration": migration, "trusted_capacity_fixture": MAX_BOT_DELETION_RECEIPTS - 1,
            "actual_last_slot_and_full_replay": True, "overflow_unchanged": True,
            "actual_export": True, "explicit_scope_rotation_clears": True}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    proof = {"stores": []}
    for label in ("memory", "json", "sqlite"):
        proof["stores"].append(verify_store(label, args.evidence_dir / label, args.sdk_binary))
        print("[ok] actual scoped Bot sent deletion", label, flush=True)
    proof["lost_ack"] = verify_lost_ack()
    proof["capacity_and_migration"] = verify_capacity_and_migration()
    proof["sdk_sha256"] = hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest() if args.sdk_binary else None
    (args.evidence_dir / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
