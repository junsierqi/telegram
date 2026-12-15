"""Actual scoped received deletion over durable TCP services and optional Qt-free SDK."""
from __future__ import annotations

import argparse
import base64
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
from scripts.validate_business_bot_deletion import delete_intent, snapshot, sent
from scripts.validate_business_bot_execution import fixture, connections, incoming
from scripts.validate_business_bots import payload, error
from scripts.validate_connection_resume import Peer, local_server, drop_first_reply
from server.server.app import ServerApplication
from server.server.business_bot_runtime import MAX_BOT_DELETION_RECEIPTS, retained_bot_message_ids
from server.server.protocol import MessageType
from server.server.services.message_deletion_receipts import MessageDeletionReceipts
from server.server.state import ConversationRecord

DELETE = MessageType.BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_REQUEST
RESPONSE = "business_bot_delete_received_messages_response"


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
        assert connect(owner, identities["studio"], permissions=31)["execution_permissions"] == 31
        connection = connections(bot)["connections"][0]
        incoming(bob, "Actual incoming activity before scoped targets")
        ordinary = payload(owner.request(MessageType.MESSAGE_SEND,
            {"conversation_id": CHAT, "text": "Owner output is not received output"}), "message_deliver")
        attributed = sent(bot, connection, "actual-own-bot-target")
        first = incoming(bob, "First actual received target")
        second = incoming(bob, "Second actual received target")
        payload(owner.request(MessageType.DRAFT_SAVE_REQUEST, {"conversation_id": CHAT,
            "text": "Unfinished received owner draft", "reply_to_message_id": first["message_id"]}), "draft_save_response")
        draft = deepcopy(app.drafts_service.get("u_alice", CHAT))
        request = delete_intent(connection, [first["message_id"], second["message_id"]])
        before = snapshot(app)
        for actor in (owner, bob):
            error(actor.request(DELETE, request), "conversation_permission_denied")
        for extra in ({"owner_user_id": "u_bob"}, {"connection_id": "business:u_alice:0"},
                      {"conversation_id": "conv_missing"},
                      {"message_ids": [first["message_id"], ordinary["message_id"]]},
                      {"message_ids": [first["message_id"], attributed["message_id"]]}):
            assert bot.request(DELETE, {**request, **extra})["type"] == "error"
            assert snapshot(app) == before
        malformed = ({"owner_user_id": []}, {"message_ids": []}, {"message_ids": [True]},
            {"message_ids": [first["message_id"]] * 2}, {"message_ids": ["m" + str(i) for i in range(101)]},
            {"request_id": "A" * 32}, {"request_id": True}, {"pause_revision": True},
            {"pause_revision": -1}, {"for_everyone": False}, {"_received_sender_user_id": "u_bob"})
        for extra in malformed:
            error(bot.request(DELETE, {**request, **extra}),
                  "conversation_permission_denied" if "owner_user_id" in extra else "invalid_input_payload")
            assert snapshot(app) == before
        row = next(m for m in app.state.conversations[CHAT].messages if m["message_id"] == first["message_id"])
        original_row = deepcopy(row)
        for field, value in (("deleted", True), ("scheduled", True), ("sender_user_id", "u_alice"),
                             ("call_action", {}), ("pin_action", {})):
            row[field] = value
            unchanged = snapshot(app)
            error(bot.request(DELETE, request), "conversation_permission_denied")
            assert snapshot(app) == unchanged
            row.clear()
            row.update(original_row)
        with patch.object(app.chat_service, "hidden_message_ids", return_value={first["message_id"]}):
            error(bot.request(DELETE, request), "conversation_permission_denied")
        app.state.conversations["owned-received-group"] = ConversationRecord(
            "owned-received-group", ["u_alice", "u_bob"], peer_kind="group")
        group_snapshot = snapshot(app)
        error(bot.request(DELETE, {**request, "conversation_id": "owned-received-group"}), "conversation_permission_denied")
        assert snapshot(app) == group_snapshot
        app.state.conversations.pop("owned-received-group")
        error(owner.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {"conversation_id": CHAT,
            "message_ids": [first["message_id"]], "for_everyone": True, "request_id": "b" * 32,
            "_received_sender_user_id": "u_bob"}), "message_delete_denied")
        assert snapshot(app) == before
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned received deletion commit failure")):
            error(bot.request(DELETE, request), "unknown")
        assert snapshot(app) == before
        unread = app.chat_service.conversation_unread_state(CHAT, "u_alice").unread_count
        markers = deepcopy(app.state.conversations[CHAT].read_markers)
        result = payload(bot.request(DELETE, request), RESPONSE)
        assert not result["replayed"] and result["for_everyone"]
        assert result["deleted_message_ids"] == request["message_ids"]
        assert app.chat_service.conversation_unread_state(CHAT, "u_alice").unread_count == unread - 2
        assert app.state.conversations[CHAT].read_markers == markers
        assert app.drafts_service.get("u_alice", CHAT) == draft
        before = snapshot(app)
        with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Replay saved again")):
            assert payload(bot.request(DELETE, {**request, "message_ids": list(reversed(request["message_ids"]))}), RESPONSE)["replayed"]
        assert snapshot(app) == before
        # Keep the target and key identical so this isolates the action discriminator.
        error(bot.request(MessageType.BUSINESS_BOT_DELETE_MESSAGES_REQUEST, request), "business_bots_conflict")
        assert snapshot(app) == before
        error(bot.request(MessageType.BUSINESS_BOT_DELETE_MESSAGES_REQUEST,
            delete_intent(connection, [attributed["message_id"]])), "business_bots_conflict")
        assert snapshot(app) == before
        # The same key is still separate from normal owner and Bot-send ledgers.
        payload(owner.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {"conversation_id": CHAT,
            "message_ids": [ordinary["message_id"]], "for_everyone": True, "request_id": "a" * 32}), "message_delete_batch_response")
        sent(bot, connection, "a" * 32)
        runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
        assert runtime["deletions"]["a" * 32]["permissions"] == 16
        assert "a" * 32 in runtime["receipts"] and "a" * 32 in app.state.account_features["u_alice"]["message_deletions"]
        for peer in (owner, bob):
            peer.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {})
            events = [event for event in peer.pending if event.get("type") == "message_deleted"
                      and event["payload"]["message_id"] in request["message_ids"]]
            assert len(events) == 2 and all(event["actor_user_id"] == "u_alice" for event in events)
            assert all(event["unread_state"]["user_id"] == peer.actor for event in events)
        assert identities["studio"] not in app.state.conversations[CHAT].participant_user_ids
        assert all("unread_state" not in event and "preferences_state" not in event for event in bot.pending)
        sdk(endpoint, {"mode": "delete-received", **request, "expected_replayed": 1}, "sdk-healthy-replay")
        sdk(endpoint, {"mode": "owner-policy", "username": "alice", "conversation_id": CHAT,
            "expected_mask": 31, "expected_chat_mask": 31}, "sdk-current-owner-policy31")
        sdk(endpoint, {"mode": "local", "owner_user_id": "u_alice", "connection_id": connection["connection_id"]},
            "sdk-local-invalid")
        if sdk_binary is not None:
            original_dispatch = app.dispatch
            mutations = [
                lambda r: r.__setitem__("type", "business_bot_delete_messages_response"),
                lambda r: r.__setitem__("session_id", "wrong-owned-session"),
                lambda r: r["payload"].__setitem__("bot_user_id", "u_bob"),
                lambda r: r["payload"].__setitem__("owner_user_id", "u_bob"),
                lambda r: r["payload"].__setitem__("connection_id", "business:u_alice:0"),
                lambda r: r["payload"].__setitem__("pause_revision", True),
                lambda r: r["payload"].__setitem__("execution_permissions", 15),
                lambda r: r["payload"].__setitem__("execution_permissions", 16),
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
                    sdk(endpoint, {"mode": "delete-received", **request, "expected_error": "bad_response"},
                        f"sdk-malformed-{index:02d}")
                assert witnessed == [DELETE.value] and snapshot(app) == unchanged
                malformed_witnesses.append(index)
            committed = incoming(bob, "Actual deletion before malformed ACK")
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
                sdk(endpoint, {"mode": "delete-received", **committed_request, "expected_error": "bad_response"},
                    "sdk-committed-malformed")
            assert witnessed == [DELETE.value]
            unchanged = snapshot(app)
            sdk(endpoint, {"mode": "delete-received", **committed_request, "expected_replayed": 1},
                "sdk-committed-malformed-retry")
            assert snapshot(app) == unchanged
        paused = payload(update(owner, get(owner), "pause"), "business_bot_chat_response")
        error(bot.request(DELETE, request), "business_bots_conflict")
        error(bot.request(DELETE, {**request, "pause_revision": paused["pause_revision"]}), "conversation_permission_denied")
        resumed = payload(update(owner, paused, "resume"), "business_bot_chat_response")
        connection["pause_revision"] = resumed["pause_revision"]
        request["pause_revision"] = resumed["pause_revision"]
        features = app.state.account_features["u_alice"]
        features["premium"] = False
        error(bot.request(DELETE, request), "conversation_permission_denied")
        features["premium"] = True
        with patch.dict(app.business_bots._registrations, {}, clear=True):
            error(bot.request(DELETE, request), "conversation_permission_denied")
        assert payload(bot.request(DELETE, request), RESPONSE)["replayed"]
        # Only17 can delete a peer-sent prior-incarnation ID without Reply/Read recency.
        prior = incoming(bob, "Prior-incarnation received target")
        connect(owner, identities["studio"], permissions=17)
        current = connections(bot)["connections"][0]
        error(bot.request(DELETE, request), "conversation_permission_denied")
        prior_request = delete_intent(current, [prior["message_id"]], "c" * 32)
        assert get(owner)["execution_permissions"] == 17 and not get(owner)["can_pause"]
        error(bot.request(MessageType.BUSINESS_BOT_DELETE_MESSAGES_REQUEST,
            delete_intent(current, [attributed["message_id"]])), "conversation_permission_denied")
        now = app.chat_service._now_ms()
        with patch.object(app.chat_service, "_now_ms", return_value=now + 10 * 86400_000):
            assert payload(bot.request(DELETE, prior_request), RESPONSE)["for_everyone"]
        connection = current
        racing = incoming(bob, "Actual concurrent received target")
        racing_request = delete_intent(connection, [racing["message_id"]], "d" * 32)
        gate = threading.Barrier(2)
        results, failures = [], []
        def contender():
            try:
                with Peer(endpoint) as device:
                    device.login("studio")
                    gate.wait(5)
                    results.append(payload(device.request(DELETE, racing_request), RESPONSE))
            except BaseException as exc:
                failures.append(repr(exc))
        workers = [threading.Thread(target=contender) for _ in range(2)]
        for worker in workers:
            worker.start()
        for worker in workers:
            worker.join(10)
        assert not failures and len(results) == 2 and sum(not result["replayed"] for result in results) == 1
        # Actual attachment reference and blob lifetime use the same canonical transaction.
        contents = b"actual received attachment bytes"
        attached = payload(bob.request(MessageType.MESSAGE_SEND_ATTACHMENT, {"conversation_id": CHAT,
            "caption": "Actual received attachment", "filename": "received.txt", "mime_type": "text/plain",
            "content_b64": base64.b64encode(contents).decode(), "size_bytes": len(contents)}), "message_deliver")
        forward = payload(owner.request(MessageType.MESSAGE_FORWARD, {"source_conversation_id": CHAT,
            "source_message_id": attached["message_id"], "target_conversation_id": CHAT}), "message_deliver")
        blob = Path(options["attachment_dir"]) / app.state.attachments[attached["attachment_id"]].storage_key
        assert blob.read_bytes() == contents
        attachment_request = delete_intent(connection, [attached["message_id"]], "5" * 32)
        unchanged = snapshot(app)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned received attachment rollback")):
            error(bot.request(DELETE, attachment_request), "unknown")
        assert snapshot(app) == unchanged and blob.read_bytes() == contents
        assert payload(bot.request(DELETE, attachment_request), RESPONSE)["for_everyone"]
        assert attached["attachment_id"] in app.state.attachments and blob.read_bytes() == contents
        error(bot.request(DELETE, delete_intent(connection, [forward["message_id"]], "6" * 32)),
              "conversation_permission_denied")
        error(bot.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": attached["attachment_id"]}),
              "attachment_access_denied")
        payload(owner.request(MessageType.MESSAGE_DELETE_BATCH_REQUEST, {"conversation_id": CHAT,
            "message_ids": [forward["message_id"]], "for_everyone": True, "request_id": "6" * 32}), "message_delete_batch_response")
        assert attached["attachment_id"] not in app.state.attachments and not blob.exists()
        final = incoming(bob, "Actual fresh received SDK deletion target")
        final_request = delete_intent(connection, [final["message_id"]], "e" * 32)
        if sdk_binary is not None:
            sdk(endpoint, {"mode": "delete-received", **final_request}, "sdk-fresh-received-delete")
        else:
            assert not payload(bot.request(DELETE, final_request), RESPONSE)["replayed"]
        assert payload(bot.request(DELETE, final_request), RESPONSE)["replayed"]
        for username in ("alice", "bob"):
            sdk(endpoint, {"mode": "owner-deleted", "username": username,
                "conversation_id": CHAT, "message_id": final["message_id"]},
                f"sdk-{username}-received-sync-history-delta-cache")
        assert final["message_id"] in retained_bot_message_ids(app.state.account_features["u_alice"])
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
        "public_owner_and_sent_contracts_preserved": True, "shared_action_key_conflict": True,
        "same_target_action_key_conflict": True,
        "normal_and_bot_send_namespaces_separate": True, "private_owner_peer_push_unread_without_read": True,
        "prior_received_only17_without_reply_read_recency": True, "concurrent_single_mutation": True,
        "actual_received_attachment_rollback_and_reference_cleanup": True,
        "restart": process_proof, "sdk_runs": sdk_runs, "witnessed_malformed": len(malformed_witnesses)}


def verify_lost_ack() -> dict:
    app, _, identities = fixture({})
    dropped = []
    def configure(server):
        dropped.append(drop_first_reply(server, lambda response: response.get("type") == RESPONSE, "request_id"))
    with local_server(app, configure) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bob:
        owner.login("alice")
        bob.login("bob")
        connect(owner, identities["studio"], permissions=17)
        target = incoming(bob, "Received deletion before actual lost ACK")
        with Peer(endpoint) as bot:
            bot.login("studio")
            connection = connections(bot)["connections"][0]
            request = delete_intent(connection, [target["message_id"]], "f" * 32)
            bot.socket.settimeout(.4)
            try:
                bot.request(DELETE, request)
            except TimeoutError:
                pass
            else:
                raise AssertionError("Actual received deletion ACK was not lost")
        assert dropped[0] == ["f" * 32]
        unchanged = snapshot(app)
        with Peer(endpoint) as bot:
            bot.login("studio")
            assert payload(bot.request(DELETE, request), RESPONSE)["replayed"]
        assert snapshot(app) == unchanged
    return {"actual_dropped_frame": dropped[0], "retry_no_second_mutation": True}


def verify_migration_capacity(directory: Path, sdk_binary: Path | None) -> dict:
    directory.mkdir()
    app, _, identities = fixture({})
    migrations, sdk_runs = [], []
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
        owner.login("alice")
        bot.login("studio")
        bob.login("bob")
        connect(owner, identities["studio"], permissions=31)
        for ceiling in (3, 7, 15):
            target = incoming(bob, f"Actual old-ceiling{ceiling} received target")
            connection = connections(bot)["connections"][0]
            own = sent(bot, connection, f"legacy-own-{ceiling}")
            runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
            runtime["activation_permissions"] = ceiling
            if ceiling <= 7:
                runtime.pop("deletions")
            if ceiling == 3:
                runtime.pop("activation_permissions")
            unchanged = snapshot(app)
            with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Legacy GET/no-op wrote")):
                status = get(owner)
                assert status["execution_permissions"] == ceiling
                assert status["pending_execution_permissions"] == 31 & ~ceiling
                connect(owner, identities["studio"], permissions=31)
            assert snapshot(app) == unchanged
            if sdk_binary is not None:
                source = directory / f"legacy-{ceiling}-owner-policy.json"
                source.write_text(json.dumps({"mode": "owner-policy", "username": "alice",
                    "conversation_id": CHAT, "expected_mask": ceiling, "expected_chat_mask": ceiling,
                    "expected_pending_mask": 31 & ~ceiling}), encoding="utf-8")
                result = subprocess.run([str(sdk_binary.resolve()), str(endpoint[1]), str(source)],
                    capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
                (directory / f"legacy-{ceiling}-owner-policy.log").write_text(result.stdout + result.stderr, encoding="utf-8")
                assert result.returncode == 0, result.stderr
                sdk_runs.append(ceiling)
                assert snapshot(app) == unchanged
            error(bot.request(DELETE, delete_intent(connection, [target["message_id"]])), "conversation_permission_denied")
            if ceiling == 15:
                result = payload(bot.request(MessageType.BUSINESS_BOT_DELETE_MESSAGES_REQUEST,
                    delete_intent(connection, [own["message_id"]], "7" * 32)), "business_bot_delete_messages_response")
                assert result["for_everyone"]
                assert app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] == 15
            payload(update(owner, get(owner), "remove"), "business_bot_chat_response")
            assert app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] == ceiling
            connect(owner, identities["studio"], permissions=17)
            current = connections(bot)["connections"][0]
            assert current["execution_permissions"] == 17
            assert payload(bot.request(DELETE, delete_intent(current, [target["message_id"]])), RESPONSE)["for_everyone"]
            migrations.append({"ceiling": ceiling, "get_noop_preserved": True,
                "internal_remove_preserved": True, "genuine_owner_change_activated31": True})
            connect(owner, identities["studio"], permissions=31)
        connection = connections(bot)["connections"][0]
        final = incoming(bob, "Actual capacity last-slot received target")
        overflow = incoming(bob, "Actual capacity overflow target")
        own = sent(bot, connection, "shared-quota-own-target")
        runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
        receipt = {"conversation_id": CHAT, "message_ids": [final["message_id"]],
            "fingerprint": MessageDeletionReceipts.fingerprint(CHAT, [final["message_id"]], True), "permissions": 16}
        # Trusted capacity fixture only; filler entries do not claim actual deletions.
        runtime["deletions"] = {f"{index:032x}": deepcopy(receipt)
                               for index in range(MAX_BOT_DELETION_RECEIPTS - 1)}
        request = delete_intent(connection, [final["message_id"]], "f" * 32)
        assert not payload(bot.request(DELETE, request), RESPONSE)["replayed"]
        assert len(app.state.account_features["u_alice"]["business_bot_runtime"]["deletions"]) == MAX_BOT_DELETION_RECEIPTS
        unchanged = snapshot(app)
        assert payload(bot.request(DELETE, request), RESPONSE)["replayed"]
        error(bot.request(DELETE, delete_intent(connection, [overflow["message_id"]], "e" * 32)), "rate_limited")
        error(bot.request(MessageType.BUSINESS_BOT_DELETE_MESSAGES_REQUEST,
            delete_intent(connection, [own["message_id"]], "d" * 32)), "rate_limited")
        assert snapshot(app) == unchanged
        exported = payload(owner.request(MessageType.ACCOUNT_EXPORT_REQUEST, {}), "account_export_response")
        assert exported["profile"]["business_bot_runtime"]["deletions"]["f" * 32]["permissions"] == 16
        unchanged = snapshot(app)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned received cleanup rollback")):
            error(bob.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "bob_pw"}), "unknown")
        assert snapshot(app) == unchanged
        payload(bob.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "bob_pw"}), "account_delete_response")
        runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
        assert not runtime["deletions"] and not runtime["events"] and not runtime["receipts"]
        assert "u_bob" not in runtime["existing_users"]
        payload(bot.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "studio_pw"}), "account_delete_response")
        assert "business_bot_runtime" not in app.state.account_features["u_alice"]
        assert not app.business_bots.get("u_alice")["configuration"]["bot_id"]
    return {"legacy_migrations": migrations, "legacy_policy_sdk_calls": sdk_runs,
        "old15_sent8_remains_usable": True, "trusted_capacity_filler": MAX_BOT_DELETION_RECEIPTS - 1,
        "actual_last_slot_and_full_replay": True, "shared_sent_received_overflow_unchanged": True,
        "actual_export": True, "account_cleanup_rollback_prune_and_bot_retirement": True}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    proof = {"stores": []}
    for label in ("memory", "json", "sqlite"):
        proof["stores"].append(verify_store(label, args.evidence_dir / label, args.sdk_binary))
        print("[ok] actual scoped Bot received deletion", label, flush=True)
    proof["lost_ack"] = verify_lost_ack()
    proof["migration_capacity_lifecycle"] = verify_migration_capacity(args.evidence_dir / "migration", args.sdk_binary)
    proof["sdk_sha256"] = hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest() if args.sdk_binary else None
    (args.evidence_dir / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
