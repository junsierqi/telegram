"""Verify durable text-send operations against owned real service and storage.

The explicit reply-drop and rollback barriers are fixtures. This does not accept
shared C++ persistent intent, desktop Retry, attachments or multi-writer service.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing, contextmanager
from copy import deepcopy
from dataclasses import asdict
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import socket
import sqlite3
import sys
import tempfile
import threading
import uuid
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.call_transport_fixture import _drop_first_reply
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.repositories import POSTGRES_SCHEMA_VERSION
from server.server.state import ConversationRecord


CONVERSATION = "conv_alice_bob"
PROCESS_TEXT = "Owned reliable send: 中文 🙂"
SOURCES = (
    "server/server/protocol.py", "server/server/app.py", "server/server/state.py",
    "server/server/repositories.py", "server/server/services/chat.py",
    "server/server/services/account_lifecycle.py", "server/server/message_sends.py",
    "scripts/validate_message_send_idempotency.py", "docs/development/message-send.md",
)


def _serve(pipe, storage: dict, drop: bool) -> None:
    try:
        app = ServerApplication(**storage)
        with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
            dropped = _drop_first_reply(server, lambda frame: (
                frame.get("type") == "message_deliver"
                and not frame.get("correlation_id", "").startswith("push_")
                and frame.get("payload", {}).get("text") == PROCESS_TEXT
            ), "message_id") if drop else []
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            try:
                pipe.send(("ready", server.server_address[1], os.getpid()))
                reported = False
                while True:
                    if drop and dropped and not reported:
                        pipe.send(("committed", list(dropped)))
                        reported = True
                    if pipe.poll(.02):
                        assert pipe.recv() == "stop"
                        break
            finally:
                server.shutdown()
                worker.join(5)
                assert not worker.is_alive()
        pipe.send(("stopped", list(dropped)))
    finally:
        pipe.close()


@contextmanager
def process_service(storage: dict, *, drop: bool = False):
    context = multiprocessing.get_context("spawn")
    parent, child = context.Pipe()
    process = context.Process(target=_serve, args=(child, storage, drop))
    process.start()
    child.close()
    try:
        assert parent.poll(15), "Owned service did not start"
        kind, port, pid = parent.recv()
        assert kind == "ready" and pid == process.pid

        def await_commit() -> list[str]:
            assert parent.poll(10), "Committed dropped response was not observed"
            event, values = parent.recv()
            assert event == "committed" and len(values) == 1
            return values

        yield ("127.0.0.1", port), pid, await_commit
    finally:
        if process.is_alive():
            parent.send("stop")
        process.join(10)
        if process.is_alive():
            process.terminate()  # Only the owned child created above.
            process.join(5)
            raise AssertionError("Owned service process did not stop")
        assert process.exitcode == 0
        assert parent.poll(3)
        event, _ = parent.recv()
        assert event == "stopped"
        parent.close()


def matching(app: ServerApplication, text: str) -> list[dict]:
    return [message for room in app.state.conversations.values() for message in room.messages
            if message.get("text") == text and not message.get("deleted")]


def arguments(key: str, *, text: str = "Owned reliable text", user: str = "u_alice", **extra) -> dict:
    return dict(conversation_id=CONVERSATION, sender_user_id=user, text=text, request_id=key, **extra)


def expect_error(function, *codes: ErrorCode) -> None:
    try:
        function()
    except ServiceError as error:
        assert error.code in codes, f"Unexpected structured error: {error.code}"
    else:
        raise AssertionError("Expected operation rejection")


def process_restart(storage: dict, *, formatted: bool = False, clear_draft: bool = True) -> dict:
    payload = {"conversation_id": CONVERSATION, "text": PROCESS_TEXT,
               "request_id": "owned-process-operation", "reply_to_message_id": "msg_1", "silent": True}
    kind = MessageType.MESSAGE_SEND_FORMATTED if formatted else MessageType.MESSAGE_SEND
    if formatted:
        payload["formatting"] = {"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []}
    original_draft = None
    if not clear_draft:
        payload["clear_draft"] = False
        initial = ServerApplication(**storage)
        original_draft, cleared = initial.drafts_service.save(
            "u_alice", CONVERSATION, "Independent draft across process restart",
            reply_to_message_id="msg_1",
            formatting={"spans": [{"offset": 0, "length": 11, "tags": "**"}], "blocks": []},
        )
        assert not cleared
    with process_service(storage, drop=True) as (address, old_pid, committed):
        with Peer(address) as peer:
            peer.login("alice")
            credential, actor = peer.credential, peer.actor
            if not clear_draft:
                features = peer.request(MessageType.ACCOUNT_FEATURES_GET_REQUEST, {})
                assert features["payload"]["text_send_clear_draft_supported"] is True
            peer.socket.settimeout(.5)
            lost = False
            try:
                peer.request(kind, payload)
            except socket.timeout:
                lost = True
            first_ids = committed()
            assert lost
    first = ServerApplication(**storage)
    assert len(matching(first, PROCESS_TEXT)) == 1
    assert first_ids == [matching(first, PROCESS_TEXT)[0]["message_id"]]
    if original_draft is not None:
        assert first.drafts_service.get("u_alice", CONVERSATION) == original_draft
    with process_service(storage) as (address, new_pid, _):
        assert old_pid != new_pid
        with Peer(address) as peer:
            peer.credential, peer.actor = credential, actor
            assert peer.request(MessageType.SESSION_INFO_REQUEST, {})["type"] == "session_info_response"
            response = peer.request(kind, payload)
            assert response["type"] == "message_deliver"
            replay = response["payload"]
            assert replay["message_id"] == first_ids[0] and replay["request_id"] == payload["request_id"]
            assert replay["replayed"] and replay["silent"] and replay["reply_to_message_id"] == "msg_1"
            if formatted:
                assert replay["formatting"] == payload["formatting"]
    durable = ServerApplication(**storage)
    assert len(matching(durable, PROCESS_TEXT)) == 1 and len(durable.state.message_send_receipts) == 1
    if original_draft is not None:
        assert durable.drafts_service.get("u_alice", CONVERSATION) == original_draft
    return {"service_pids": [old_pid, new_pid], "committed_reply_dropped": True,
            "durable_matching_messages": 1, "credential_resumed_without_login": True,
            "formatted_text_route": formatted, "clear_draft": clear_draft,
            "independent_draft_preserved": original_draft is not None}


def formatted_process_restart(storage: dict) -> dict:
    return process_restart(storage, formatted=True)


def preserving_process_restart(storage: dict) -> dict:
    return process_restart(storage, formatted=True, clear_draft=False)


def clear_policy_retention(storage: dict) -> dict:
    app = ServerApplication(**storage)
    results = []
    with local_server(app) as address, Peer(address) as peer:
        peer.login("alice")
        features = peer.request(MessageType.ACCOUNT_FEATURES_GET_REQUEST, {})
        assert features["type"] == "account_features_response"
        assert features["payload"]["user_id"] == "u_alice"
        assert features["payload"]["text_send_clear_draft_supported"] is True
        with patch.object(app.drafts_service, "clear_if_current", wraps=app.drafts_service.clear_if_current) as cleared:
            for route in ("plain", "formatted", "scheduled"):
                saved = peer.request(MessageType.FORMATTED_DRAFT_SAVE_REQUEST, {
                    "conversation_id": CONVERSATION, "text": "Primary retained Reply input",
                    "reply_to_message_id": "msg_1",
                    "formatting": {"spans": [{"offset": 0, "length": 7, "tags": "**"}], "blocks": []},
                })
                assert saved["type"] == "draft_save_response" and not saved["payload"]["cleared"]
                original = ServerApplication(**storage).drafts_service.get("u_alice", CONVERSATION)
                assert original is not None
                request = {
                    "conversation_id": CONVERSATION, "text": "Independent " + route + " message",
                    "request_id": "clear-policy-" + route, "clear_draft": False,
                }
                kind = MessageType.MESSAGE_SEND
                if route == "formatted":
                    kind = MessageType.MESSAGE_SEND_FORMATTED
                    request["formatting"] = {
                        "spans": [{"offset": 0, "length": 11, "tags": "**"}], "blocks": [],
                    }
                if route == "scheduled":
                    request["scheduled_at_ms"] = app.chat_service._now_ms() + 3_600_000
                first = peer.request(kind, request)
                assert first["type"] == "message_deliver" and not first["payload"]["replayed"]
                replay = peer.request(kind, request)
                assert replay["type"] == "message_deliver" and replay["payload"]["replayed"]
                assert replay["payload"]["message_id"] == first["payload"]["message_id"]
                conflict = peer.request(kind, {**request, "clear_draft": True})
                assert conflict["type"] == "error" and conflict["payload"]["code"] == "invalid_input_payload"
                durable = ServerApplication(**storage)
                retained = durable.drafts_service.get("u_alice", CONVERSATION)
                assert retained == original and cleared.call_count == 0
                receipt = durable.state.message_send_receipts[("u_alice", request["request_id"])]
                assert receipt.message_id == first["payload"]["message_id"]
                assert first["payload"]["scheduled"] == (route == "scheduled")
                if route != "scheduled":
                    assert len(matching(durable, request["text"])) == 1
                results.append({"route": route, "draft": asdict(retained), "replay_same_message": True})
    assert len(ServerApplication(**storage).state.message_send_receipts) == 3
    return {"routes": results, "advertised_text_support": True, "draft_clear_calls": 0,
            "same_nonce_changed_policy_rejected": True, "fresh_storage_reload": True}


def clear_policy_compatibility_and_errors(storage: dict) -> dict:
    app = ServerApplication(**storage)
    app.state.conversations["clear-policy-bob-only"] = ConversationRecord(
        "clear-policy-bob-only", ["u_bob"], peer_kind="user")
    invalid_values = (None, 0, 1, "false", "true", [], {})
    with local_server(app) as address, Peer(address) as peer:
        peer.login("alice")
        app.drafts_service.save("u_alice", CONVERSATION, "Before default send")
        request = {"conversation_id": CONVERSATION, "text": "Legacy clear policy bytes",
                   "request_id": "clear-policy-legacy"}
        first = peer.request(MessageType.MESSAGE_SEND, request)
        assert first["type"] == "message_deliver" and not first["payload"]["replayed"]
        legacy_intent = {
            "conversation_id": CONVERSATION, "text": request["text"], "reply_to_message_id": "",
            "silent": False, "scheduled_at_ms": 0, "formatting": None,
        }
        legacy_hash = hashlib.sha256(json.dumps(
            legacy_intent, sort_keys=True, separators=(",", ":"), ensure_ascii=True
        ).encode("ascii")).hexdigest()
        durable = ServerApplication(**storage)
        assert durable.state.message_send_receipts[("u_alice", request["request_id"])].fingerprint == legacy_hash
        assert durable.drafts_service.get("u_alice", CONVERSATION) is None
        original, _ = app.drafts_service.save(
            "u_alice", CONVERSATION, "New input after default operation", reply_to_message_id="msg_1")
        replay = peer.request(MessageType.MESSAGE_SEND, {**request, "clear_draft": True})
        assert replay["type"] == "message_deliver" and replay["payload"]["replayed"]
        assert replay["payload"]["message_id"] == first["payload"]["message_id"]
        changed = peer.request(MessageType.MESSAGE_SEND, {**request, "clear_draft": False})
        assert changed["type"] == "error" and changed["payload"]["code"] == "invalid_input_payload"
        for index, value in enumerate(invalid_values):
            invalid = peer.request(MessageType.MESSAGE_SEND, {
                "conversation_id": CONVERSATION, "text": "Invalid policy must not send",
                "request_id": "clear-policy-invalid-" + str(index), "clear_draft": value,
            })
            assert invalid["type"] == "error" and invalid["payload"]["code"] == "invalid_input_payload"
            expect_error(lambda: app.chat_service.send_message_once(
                **arguments("clear-policy-direct-invalid"), clear_draft=value), ErrorCode.INVALID_INPUT_PAYLOAD)
        forged = peer.request(MessageType.MESSAGE_SEND, {
            "conversation_id": CONVERSATION, "text": "Foreign policy actor",
            "request_id": "clear-policy-foreign", "clear_draft": False,
        }, actor="u_bob")
        assert forged["type"] == "error" and forged["payload"]["code"] == "session_actor_mismatch"
        denied = peer.request(MessageType.MESSAGE_SEND, {
            "conversation_id": "clear-policy-bob-only", "text": "Forbidden policy peer",
            "request_id": "clear-policy-denied", "clear_draft": False,
        })
        assert denied["type"] == "error" and denied["payload"]["code"] == "conversation_access_denied"
        missing_reply = peer.request(MessageType.MESSAGE_SEND, {
            "conversation_id": CONVERSATION, "text": "Missing policy Reply",
            "request_id": "clear-policy-missing-reply", "clear_draft": False,
            "reply_to_message_id": "owned-missing-reply",
        })
        assert (missing_reply["type"] == "error"
                and missing_reply["payload"]["code"] == ErrorCode.UNKNOWN_MESSAGE.value), missing_reply
    durable = ServerApplication(**storage)
    assert durable.drafts_service.get("u_alice", CONVERSATION) == original
    assert len(durable.state.message_send_receipts) == 1 and len(matching(durable, request["text"])) == 1
    return {"missing_and_true_original_fingerprint": legacy_hash, "default_send_cleared": True,
            "replay_and_errors_preserved_new_draft": True, "invalid_bool_values": len(invalid_values),
            "actor_membership_reply_rejected": True, "fresh_storage_reload": True}


def legacy_and_identity(storage: dict) -> dict:
    app = ServerApplication(**storage)
    chat = app.chat_service
    legacy = [chat.send_message(conversation_id=CONVERSATION, sender_user_id="u_alice", text="Same text")
              for _ in range(2)]
    assert legacy[0].message_id != legacy[1].message_id and not app.state.message_send_receipts
    first, repeated = chat.send_message_once(**arguments("same-key", text="Same text"))
    assert not repeated
    again, repeated = chat.send_message_once(**arguments("same-key", text="Same text"))
    assert repeated and again.message_id == first.message_id
    second, _ = chat.send_message_once(**arguments("different-key", text="Same text"))
    other_actor, _ = chat.send_message_once(**arguments("same-key", text="Same text", user="u_bob"))
    assert len({first.message_id, second.message_id, other_actor.message_id}) == 3
    with local_server(app) as address, Peer(address) as peer:
        peer.login("alice")
        for metadata in ({}, {"request_id": ""}):
            response = peer.request(MessageType.MESSAGE_SEND, {
                "conversation_id": CONVERSATION, "text": "Legacy wire shape", **metadata})
            assert response["type"] == "message_deliver"
            assert "request_id" not in response["payload"] and "replayed" not in response["payload"]
    restored = ServerApplication(**storage)
    assert len(matching(restored, "Legacy wire shape")) == 2
    assert len(restored.state.message_send_receipts) == 3
    assert len(matching(restored, "Same text")) == 5
    return {"legacy_identical_new_messages": 2, "keyed_operations": 3, "owner_namespaces_distinct": True}


def invalid_and_conflicting(storage: dict) -> dict:
    app = ServerApplication(**storage)
    chat = app.chat_service
    request = arguments("intent-key")
    chat.send_message_once(**request)
    # Explicit second owned conversation fixture, not group-creation UI proof.
    app.state.conversations["second-owned-room"] = ConversationRecord(
        "second-owned-room", ["u_alice", "u_bob"], peer_kind="user")
    variants = ({"conversation_id": "second-owned-room"}, {"text": "Changed"},
                {"silent": True}, {"reply_to_message_id": "msg_1"},
                {"scheduled_at_ms": 1},
                {"formatting": {"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []}})
    for change in variants:
        expect_error(lambda: chat.send_message_once(**{**request, **change}), ErrorCode.INVALID_INPUT_PAYLOAD)
    before = len(app.state.conversations[CONVERSATION].messages)
    with local_server(app) as address, Peer(address) as peer:
        peer.login("alice")
        for key in (None, False, 1, [], {}, "bad key", "a" * 129, "\x00", "标识"):
            response = peer.request(MessageType.MESSAGE_SEND, {
                "conversation_id": CONVERSATION, "text": "Invalid key", "request_id": key})
            assert response["type"] == "error" and response["payload"]["code"] == "invalid_input_payload"
        forged = peer.request(MessageType.MESSAGE_SEND, {
            "conversation_id": CONVERSATION, "text": "Forged actor", "request_id": "intent-key"}, actor="u_bob")
        assert forged["type"] == "error" and forged["payload"]["code"] == "session_actor_mismatch"
    assert len(app.state.conversations[CONVERSATION].messages) == before
    return {"intent_conflicts": len(variants), "malformed_keys": 9, "forged_actor_rejected": True}


def replay_side_effects(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as sender, Peer(address) as recipient:
        sender.login("alice")
        recipient.login("bob")
        payload = {"conversation_id": CONVERSATION, "text": "Owned side effect text", "request_id": "side-effects"}
        with patch.object(app, "_publish_sent_message", wraps=app._publish_sent_message) as published, \
                patch.object(app.chat_service, "_business_responses", wraps=app.chat_service._business_responses) as automation:
            first = sender.request(MessageType.MESSAGE_SEND, payload)
            assert first["type"] == "message_deliver" and not first["payload"]["replayed"]
            recipient.expect_delivery(first["payload"]["message_id"])
            app.drafts_service.save("u_alice", CONVERSATION, "A new draft after the committed send")
            version = app.state.conversations[CONVERSATION].change_seq
            for _ in range(2):
                response = sender.request(MessageType.MESSAGE_SEND, payload)
                assert response["type"] == "message_deliver" and response["payload"]["replayed"]
            assert published.call_count == automation.call_count == 1
            assert app.state.conversations[CONVERSATION].change_seq == version
            assert app.drafts_service.get("u_alice", CONVERSATION).text == "A new draft after the committed send"
    restored = ServerApplication(**storage)
    assert len(matching(restored, "Owned side effect text")) == 1
    assert restored.drafts_service.get("u_alice", CONVERSATION).text == "A new draft after the committed send"
    return {"real_first_recipient_push": True, "publish_calls": 1, "automation_evaluations": 1,
            "replay_preserved_new_draft": True, "replay_did_not_advance_history": True}


def lifecycle_replay(storage: dict) -> dict:
    app = ServerApplication(**storage)
    chat = app.chat_service
    request = arguments("edited-operation")
    first, _ = chat.send_message_once(**request)
    chat.edit_message(conversation_id=CONVERSATION, actor_user_id="u_alice", message_id=first.message_id,
                      new_text="Current authoritative edit")
    replay, repeated = chat.send_message_once(**request)
    assert repeated and replay.message_id == first.message_id and replay.text == "Current authoritative edit"
    chat.delete_message(conversation_id=CONVERSATION, actor_user_id="u_alice", message_id=first.message_id)
    expect_error(lambda: chat.send_message_once(**request), ErrorCode.MESSAGE_ALREADY_DELETED)
    hidden_request = arguments("hidden-operation")
    chat.send_message_once(**hidden_request)
    chat.update_conversation_history(CONVERSATION, "u_alice", False, False)
    expect_error(lambda: chat.send_message_once(**hidden_request), ErrorCode.MESSAGE_ALREADY_DELETED)
    chat.update_conversation_history(CONVERSATION, "u_bob", False, True)
    restored = ServerApplication(**storage)
    highest = max(int(row.message_id.removeprefix("msg_")) for row in restored.state.message_send_receipts.values())
    new, _ = restored.chat_service.send_message_once(**arguments("after-clear-operation"))
    assert int(new.message_id.removeprefix("msg_")) > highest
    expect_error(lambda: restored.chat_service.send_message_once(**request), ErrorCode.MESSAGE_ALREADY_DELETED)
    return {"edited_result_authoritative": True, "deleted_hidden_cleared_not_recreated": True,
            "retained_receipt_reserved_numeric_ids_after_reload": True}


def scheduled_and_expired(storage: dict) -> dict:
    app = ServerApplication(**storage)
    chat = app.chat_service
    future = chat._now_ms() + 60_000
    request = arguments("scheduled-operation", scheduled_at_ms=future)
    first, _ = chat.send_message_once(**request)
    replay, repeated = chat.send_message_once(**request)
    assert first.scheduled and replay.scheduled and repeated and first.message_id == replay.message_id
    chat.release_due_scheduled(now_ms=future + 1)
    replay, repeated = chat.send_message_once(**request)
    assert repeated and replay.message_id == first.message_id and not replay.scheduled
    chat.update_auto_delete(CONVERSATION, "u_alice", 86400)
    expiry_request = arguments("expired-operation")
    expired, _ = chat.send_message_once(**expiry_request)
    chat.expire_messages(now_ms=expired.created_at_ms + 86_400_001)
    expect_error(lambda: chat.send_message_once(**expiry_request), ErrorCode.MESSAGE_ALREADY_DELETED)
    return {"original_schedule_intent_retained_after_release": True, "expired_not_recreated": True}


def access_and_lineage(storage: dict) -> dict:
    app = ServerApplication(**storage)
    app.state.conversations["owned-group"] = ConversationRecord(
        "owned-group", ["u_alice", "u_bob"], roles={"u_bob": "owner"}, peer_kind="group")
    request = {**arguments("lost-access"), "conversation_id": "owned-group"}
    app.chat_service.send_message_once(**request)
    app.chat_service.leave_conversation(conversation_id="owned-group", actor_user_id="u_alice", confirmed=True)
    expect_error(lambda: app.chat_service.send_message_once(**request), ErrorCode.CONVERSATION_ACCESS_DENIED)
    request = arguments("lineage-operation")
    delivery, _ = app.chat_service.send_message_once(**request)
    # Explicit corruption/ID-reuse fixture; never treat an unrelated row as ACK.
    row = next(m for m in app.state.conversations[CONVERSATION].messages if m["message_id"] == delivery.message_id)
    row["send_request_id"] = "a-different-operation"
    expect_error(lambda: app.chat_service.send_message_once(**request), ErrorCode.MESSAGE_ALREADY_DELETED)
    return {"current_participant_access_required": True, "unrelated_reused_id_rejected": True}


def failed_save_and_concurrency(storage: dict) -> dict:
    app = ServerApplication(**storage)
    app.state.save_runtime_state()
    before = deepcopy(app.state._runtime_payload())
    with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned failed save")):
        expect_error(lambda: app.chat_service.send_message_once(**arguments("failed-operation")), ErrorCode.UNKNOWN)
    assert app.state._runtime_payload() == before
    assert ServerApplication(**storage).state._runtime_payload() == before
    request = arguments("concurrent-operation")
    with ThreadPoolExecutor(max_workers=8) as pool:
        outcomes = list(pool.map(lambda _: app.chat_service.send_message_once(**request), range(8)))
    assert len({delivery.message_id for delivery, _ in outcomes}) == 1
    assert sum(not replayed for _, replayed in outcomes) == 1
    restored = ServerApplication(**storage)
    assert len(restored.state.message_send_receipts) == 1
    return {"failed_save_restored_memory_and_disk": True, "concurrent_submissions": 8,
            "committed_messages_for_operation": 1}


def rollback_snapshot_barrier(storage: dict) -> dict:
    app = ServerApplication(**storage)
    app.state.save_runtime_state()
    entered = threading.Event()
    release = threading.Event()
    attempted = threading.Event()
    snapshot_seen = threading.Event()
    original = app.state._save_runtime_state_locked

    class PausedRollback(list):
        def __delitem__(self, key):
            entered.set()
            assert release.wait(5), "Rollback fixture not released"
            super().__delitem__(key)

    app.state.conversations[CONVERSATION].messages = PausedRollback(app.state.conversations[CONVERSATION].messages)

    def save_locked():
        if threading.current_thread().name.startswith("send-fault"):
            raise OSError("Owned snapshot failure")
        snapshot_seen.set()
        assert not app.state.message_send_receipts
        assert not matching(app, "Owned reliable text")
        original()

    def send_failed():
        expect_error(lambda: app.chat_service.send_message_once(**arguments("rollback-barrier")), ErrorCode.UNKNOWN)

    def competing_snapshot():
        attempted.set()
        app.state.save_runtime_state()

    with patch.object(app.state, "_save_runtime_state_locked", side_effect=save_locked):
        with ThreadPoolExecutor(max_workers=1, thread_name_prefix="send-fault") as sends, \
                ThreadPoolExecutor(max_workers=1, thread_name_prefix="competing-snapshot") as snapshots:
            first = sends.submit(send_failed)
            try:
                assert entered.wait(5), "Failed save did not enter rollback"
                second = snapshots.submit(competing_snapshot)
                assert attempted.wait(5)
                assert not snapshot_seen.wait(.15), "Another snapshot published a staged operation"
            finally:
                release.set()
            first.result(5)
            second.result(5)
    assert snapshot_seen.is_set() and not ServerApplication(**storage).state.message_send_receipts
    return {"competing_snapshot_blocked_through_rollback": True, "durable_half_pair": False}


def owner_cleanup(storage: dict) -> dict:
    app = ServerApplication(**storage)
    app.chat_service.send_message_once(**arguments("alice-owned"))
    app.chat_service.send_message_once(**arguments("bob-owned", user="u_bob"))
    previous = dict(app.state.message_send_receipts)
    with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned account deletion failure")):
        expect_error(lambda: app.account_lifecycle_service.delete("u_alice", password="alice_pw"), ErrorCode.UNKNOWN)
    assert app.state.message_send_receipts == previous and "u_alice" in app.state.users
    app.account_lifecycle_service.delete("u_alice", password="alice_pw")
    restored = ServerApplication(**storage)
    assert len(restored.state.message_send_receipts) == 1
    assert all(owner == "u_bob" for owner, _ in restored.state.message_send_receipts)
    return {"failed_deletion_preserved_receipts": True, "deleted_owner_scrubbed": True,
            "other_owner_receipt_retained": True}


def migration_and_corruption(storage: dict) -> dict:
    app = ServerApplication(**storage)
    legacy = app.chat_service.send_message(
        conversation_id=CONVERSATION, sender_user_id="u_alice", text="Legacy message survives migration")
    # Declared previous-format fixtures, not output of an old executable.
    if "state_file" in storage:
        path = Path(storage["state_file"])
        payload = json.loads(path.read_text(encoding="utf-8"))
        payload.pop("message_send_receipts", None)
        path.write_text(json.dumps(payload) + "\n", encoding="utf-8")
    elif "db_file" in storage:
        with closing(sqlite3.connect(storage["db_file"])) as connection, connection:
            connection.execute("DROP TABLE message_send_receipts")
    else:
        import psycopg
        with psycopg.connect(storage["pg_dsn"]) as connection:
            connection.execute("DROP TABLE message_send_receipts")
            connection.execute("DELETE FROM schema_migrations WHERE version = 34")
            connection.execute("INSERT INTO schema_migrations(version, description) VALUES (33, %s) "
                               "ON CONFLICT DO NOTHING", ("Owned previous-schema fixture",))
    restored = ServerApplication(**storage)
    assert not restored.state.message_send_receipts
    assert matching(restored, "Legacy message survives migration")[0]["message_id"] == legacy.message_id
    restored.chat_service.send_message_once(**arguments("after-migration"))
    receipt = next(iter(ServerApplication(**storage).state.message_send_receipts.values()))
    if "state_file" in storage:
        path = Path(storage["state_file"])
        original = path.read_bytes()
        payload = json.loads(original)
        payload["message_send_receipts"][0]["fingerprint"] = "invalid"
        path.write_text(json.dumps(payload) + "\n", encoding="utf-8")
        damaged = path.read_bytes()
    else:
        if "db_file" in storage:
            with closing(sqlite3.connect(storage["db_file"])) as connection, connection:
                columns = {row[1] for row in connection.execute("PRAGMA table_info(message_send_receipts)")}
                assert columns == {"user_id", "request_id", "conversation_id", "message_id",
                                   "fingerprint", "message_ids_json"}
                connection.execute("UPDATE message_send_receipts SET fingerprint = 'invalid'")
        else:
            import psycopg
            with psycopg.connect(storage["pg_dsn"]) as connection:
                version = connection.execute("SELECT MAX(version) FROM schema_migrations").fetchone()[0]
                assert version == POSTGRES_SCHEMA_VERSION
                connection.execute("UPDATE message_send_receipts SET fingerprint = 'invalid'")
    try:
        ServerApplication(**storage)
    except ValueError:
        pass
    else:
        raise AssertionError("Corrupt durable receipt was silently accepted")
    if "state_file" in storage:
        assert path.read_bytes() == damaged
        path.write_bytes(original)
    elif "db_file" in storage:
        with closing(sqlite3.connect(storage["db_file"])) as connection, connection:
            assert connection.execute("SELECT fingerprint FROM message_send_receipts").fetchone()[0] == "invalid"
            connection.execute("UPDATE message_send_receipts SET fingerprint = ?", (receipt.fingerprint,))
    else:
        import psycopg
        with psycopg.connect(storage["pg_dsn"]) as connection:
            assert connection.execute("SELECT fingerprint FROM message_send_receipts").fetchone()[0] == "invalid"
            connection.execute("UPDATE message_send_receipts SET fingerprint = %s", (receipt.fingerprint,))
    assert len(ServerApplication(**storage).state.message_send_receipts) == 1
    return {"declared_legacy_fixture_migrated": True, "legacy_message_preserved": True,
            "corrupt_receipt_rejected_without_repair": True}


@contextmanager
def disposable_pg_schema(dsn: str):
    import psycopg
    from psycopg import sql
    from psycopg.conninfo import conninfo_to_dict, make_conninfo
    schema = "send_operation_" + uuid.uuid4().hex
    with psycopg.connect(dsn, autocommit=True) as connection:
        connection.execute(sql.SQL("CREATE SCHEMA {}").format(sql.Identifier(schema)))
    try:
        options = conninfo_to_dict(dsn).get("options", "") + " -c search_path=" + schema
        yield make_conninfo(dsn, options=options)
    finally:
        with psycopg.connect(dsn, autocommit=True) as connection:
            connection.execute(sql.SQL("DROP SCHEMA {} CASCADE").format(sql.Identifier(schema)))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--pg-dsn", help="Optional disposable PostgreSQL test connection; creates its own schema")
    args = parser.parse_args()
    args.evidence_dir.mkdir(parents=True, exist_ok=True)
    frozen = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    cases = (process_restart, formatted_process_restart, preserving_process_restart,
             clear_policy_retention, clear_policy_compatibility_and_errors,
             legacy_and_identity, invalid_and_conflicting, replay_side_effects,
             lifecycle_replay, scheduled_and_expired, access_and_lineage, failed_save_and_concurrency,
             rollback_snapshot_barrier, owner_cleanup, migration_and_corruption)
    records = []

    def run_backend(backend: str, pg_dsn: str | None = None) -> None:
        for function in cases:
            with tempfile.TemporaryDirectory(prefix="send-operation-acceptance-") as temporary:
                directory = Path(temporary).resolve()
                if backend == "json":
                    storage = {"state_file": str(directory / "state.json")}
                elif backend == "sqlite":
                    storage = {"db_file": str(directory / "state.sqlite3")}
                else:
                    storage = {"pg_dsn": pg_dsn}
                result = function(storage)
                record = {"backend": backend, "case": function.__name__, "result": result}
                records.append(record)
                (args.evidence_dir / "completed-cases.json").write_text(
                    json.dumps(records, indent=2) + "\n", encoding="utf-8")
                print("[ok]", backend, function.__name__, flush=True)

    run_backend("json")
    run_backend("sqlite")
    if args.pg_dsn:
        # Each case needs a fresh schema, as JSON/SQLite use a fresh store.
        for function in cases:
            with disposable_pg_schema(args.pg_dsn) as scoped_dsn:
                result = function({"pg_dsn": scoped_dsn})
                records.append({"backend": "postgres", "case": function.__name__, "result": result})
                print("[ok] postgres", function.__name__, flush=True)
    assert frozen == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    (args.evidence_dir / "verification.json").write_text(json.dumps({
        "validation_type": "real-product-path Python/TCP/process/JSON/SQLite; explicit fault/race fixtures",
        "source_sha256": frozen, "cases": records, "case_count": len(records),
        "postgres_runtime_accepted": bool(args.pg_dsn),
        "postgres_without_test_dsn": "source-only; not executed" if not args.pg_dsn else "executed in owned schemas",
        "cpp_sdk_accepted": False, "desktop_retry_accepted": False, "multi_writer_accepted": False,
        "whole_application_ui_accepted": False,
    }, indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    multiprocessing.freeze_support()
    raise SystemExit(main())
