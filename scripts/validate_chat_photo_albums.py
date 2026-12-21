"""Ordinary photo-album service checks over owned TCP, JSON and SQLite.

Faults, generated PNGs and previous-schema fixtures are explicit. Desktop/Core
outbox recovery and live PostgreSQL acceptance are separate work.
"""
from __future__ import annotations

import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing, nullcontext
from copy import deepcopy
from dataclasses import asdict
import hashlib
import json
import multiprocessing
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_attachment_send_once import send_upload_chunks
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_message_send_idempotency import process_service
from scripts.validate_template_photo_batch import PHOTOS
from server.server.app import ServerApplication
from server.server.message_sends import MessageSendReceipt, optional_media_group_id
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.repositories import POSTGRES_SCHEMA_VERSION, PostgresStateRepository
from server.server.services.group_policy import GroupPermission
from server.server.state import ConversationRecord

PEER = "conv_alice_bob"
INIT = MessageType.PHOTO_ALBUM_UPLOAD_INIT_REQUEST
COMPLETE = MessageType.PHOTO_ALBUM_UPLOAD_COMPLETE_REQUEST


def payload(key: str, photos: list = PHOTOS, **extra) -> dict:
    return {"conversation_id": PEER, "request_id": key, "files": [
        {"filename": name, "mime_type": "image/png", "size_bytes": len(body),
         "text": text, "formatting": formatting}
        for name, body, text, formatting in photos
    ], **extra}


def prepare(peer: Peer, key: str, photos: list = PHOTOS, **extra) -> str:
    response = peer.request(INIT, payload(key, photos, **extra))
    assert response["type"] == "attachment_upload_init_response", response
    assert response["payload"]["request_id"] == key
    identifier = response["payload"]["upload_id"]
    send_upload_chunks(peer, identifier, key, b"".join(item[1] for item in photos), 31)
    return identifier


def complete(peer: Peer, identifier: str, key: str) -> dict:
    return peer.request(COMPLETE, {"upload_id": identifier, "request_id": key})


def send(peer: Peer, key: str, photos: list = PHOTOS, **extra) -> dict:
    response = complete(peer, prepare(peer, key, photos, **extra), key)
    assert response["type"] == "photo_album_send_response", response
    return response["payload"]


def rejection(response: dict, code: ErrorCode = ErrorCode.INVALID_ATTACHMENT_PAYLOAD) -> None:
    assert response["type"] == "error" and response["payload"]["code"] == code.value, response


def round_trip(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        app.drafts_service.save("u_alice", PEER, "Keep this draft")
        before_draft = app.drafts_service.get("u_alice", PEER)
        before_features = deepcopy(app.state.account_features)
        for count in (2, 10):
            photos = [PHOTOS[index % 2] for index in range(count)]
            options = {"silent": True, "reply_to_message_id": "msg_1", "clear_draft": False}
            key = f"ordinary-album-{count}"
            result = send(alice, key, photos, options=options)
            assert not result["replayed"] and len(result["messages"]) == count
            identifiers = result["message_ids"]
            assert identifiers == [message["message_id"] for message in result["messages"]]
            assert len(set(identifiers)) == count
            groups = {message["grouped_id"] for message in result["messages"]}
            assert len(groups) == 1 and optional_media_group_id(next(iter(groups)))
            for message, photo in zip(result["messages"], photos):
                expected_format = photo[3] if photo[3]["spans"] or photo[3]["blocks"] else None
                assert message["text"] == photo[2] and message["formatting"] == expected_format
                assert message["silent"] and message["reply_to_message_id"] == "msg_1"
                actual = bob.expect_delivery(message["message_id"])
                assert actual == message
                fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                      {"attachment_id": message["attachment_id"]})
                assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == photo[1]
            snapshot = deepcopy(app.state._runtime_payload())
            replay = send(alice, key, photos, options=options)
            assert replay["replayed"] and replay["messages"] == result["messages"]
            assert replay["message_ids"] == identifiers and app.state._runtime_payload() == snapshot
            receipt = app.state.message_send_receipts[("u_alice", key)]
            assert receipt.message_ids == tuple(identifiers)
            synced = bob.request(MessageType.CONVERSATION_SYNC, {"conversation_ids": [PEER]})
            assert synced["type"] == "conversation_sync", synced
            room = next(item for item in synced["payload"]["conversations"] if item["conversation_id"] == PEER)
            members = [item for item in room["messages"] if item["message_id"] in identifiers]
            assert [item["message_id"] for item in members] == identifiers
            assert {item["grouped_id"] for item in members} == groups
            restored = ServerApplication(**storage)
            assert restored.state.message_send_receipts[("u_alice", key)] == receipt
        assert app.drafts_service.get("u_alice", PEER) == before_draft
        assert app.state.account_features == before_features
        assert not app.attachment_uploads.sessions
    return {"counts": [2, 10], "ordered_bytes_caption_format_reply_silent": True,
            "recipient_and_durable_receipts": True, "draft_and_private_features_preserved": True}


def invalid_and_binding(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        bad = []
        for count in (0, 1, 11):
            bad.append(payload("invalid-count", [PHOTOS[0]] * count))
        for field, value in (("filename", "../a.png"), ("mime_type", "image/jpeg"),
                             ("size_bytes", True), ("size_bytes", 0), ("text", 42),
                             ("formatting", {"spans": [{"offset": 500, "length": 3, "tags": "**"}]})):
            request = payload("invalid-part")
            request["files"][1][field] = value
            bad.append(request)
        for options in ({"clear_draft": True}, {"silent": 1}, {"scheduled_at_ms": True},
                        {"document_media": {}}, {"reply_to_message_id": 1}):
            bad.append(payload("invalid-options", options=options))
        bad.extend([payload("bad-extra", grouped_id="client_group"),
                    payload("bad-key space"), payload("", files=[])])
        for request in bad:
            response = alice.request(INIT, request)
            assert response["type"] == "error", response
            assert not app.attachment_uploads.sessions
        for text in ("nul\0caption", "\U0001f600" * 2049):
            request = payload("invalid-unformatted-caption")
            request["files"][0].update(text=text, formatting=None)
            assert alice.request(INIT, request)["type"] == "error"
            assert not app.attachment_uploads.sessions
        identifier = prepare(alice, "bound-album")
        before = deepcopy(app.state._runtime_payload())
        rejection(complete(bob, identifier, "bound-album"), ErrorCode.UNKNOWN_UPLOAD)
        rejection(complete(alice, identifier, "other-key"), ErrorCode.UNKNOWN_UPLOAD)
        rejection(alice.request(MessageType.ATTACHMENT_UPLOAD_COMPLETE_ONCE_REQUEST,
                                {"upload_id": identifier, "request_id": "bound-album"}),
                  ErrorCode.UNKNOWN_UPLOAD)
        rejection(alice.request(MessageType.QUICK_REPLY_PHOTO_ALBUM_UPLOAD_COMPLETE_REQUEST,
                                {"upload_id": identifier, "request_id": "bound-album"}),
                  ErrorCode.UNKNOWN_UPLOAD)
        assert app.state._runtime_payload() == before and identifier in app.attachment_uploads.sessions
        assert complete(alice, identifier, "bound-album")["type"] == "photo_album_send_response"
        # Different bytes, order and options cannot reuse a committed key.
        for photos, extra in ((PHOTOS[::-1], {}), (PHOTOS, {"options": {"silent": True}})):
            rejection(complete(alice, prepare(alice, "bound-album", photos, **extra), "bound-album"),
                      ErrorCode.INVALID_INPUT_PAYLOAD)
        scalar = alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": PEER, "text": "scalar collision", "request_id": "scalar-key",
        })
        assert scalar["type"] == "message_deliver", scalar
        rejection(complete(alice, prepare(alice, "scalar-key"), "scalar-key"), ErrorCode.INVALID_INPUT_PAYLOAD)
        corrupt = [(name, b"x" * len(body), text, formatting) for name, body, text, formatting in PHOTOS]
        prior = deepcopy(app.state._runtime_payload())
        rejection(complete(alice, prepare(alice, "bad-png", corrupt), "bad-png"))
        assert app.state._runtime_payload() == prior
        pending = []
        for index in range(8):
            response = alice.request(INIT, payload(f"quota-album-{index}"))
            assert response["type"] == "attachment_upload_init_response", response
            pending.append(response["payload"]["upload_id"])
        rejection(alice.request(INIT, payload("quota-album-extra")), ErrorCode.UPLOAD_LIMIT_REACHED)
        rejection(alice.request(MessageType.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST, {
            "conversation_id": PEER, "request_id": "quota-scalar-extra", "filename": "file.bin",
            "mime_type": "application/octet-stream", "total_size_bytes": 1,
        }), ErrorCode.UPLOAD_LIMIT_REACHED)
        for index, upload_id in enumerate(pending):
            rejection(complete(alice, upload_id, f"quota-album-{index}"), ErrorCode.UPLOAD_SIZE_MISMATCH)
        assert not app.attachment_uploads.sessions
    return {"invalid_requests": len(bad), "foreign_actor_key_and_scalar_route": True,
            "changed_order_options_and_cross_kind_conflicts": True, "invalid_body_no_publication": True}


def atomic_and_authority(storage: dict) -> dict:
    app = ServerApplication(**storage)
    app.state.conversations["album-group"] = ConversationRecord(
        "album-group", ["u_alice", "u_bob"], roles={"u_bob": "owner"}, peer_kind="group",
    )
    with local_server(app) as address, Peer(address) as alice:
        alice.login("alice")
        identifier = prepare(alice, "failed-album")
        before = deepcopy(app.state._runtime_payload())
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned album save fault")):
            rejection(complete(alice, identifier, "failed-album"), ErrorCode.UNKNOWN)
        assert app.state._runtime_payload() == before
        assert not list(Path(storage["attachment_dir"]).glob("*.bin"))
        assert ServerApplication(**storage).state._runtime_payload() == before
        original = app.chat_service._attachment_store.put
        calls = []

        def fail_second(identifier: str, contents: bytes) -> str:
            calls.append(identifier)
            if len(calls) == 2:
                raise OSError("Owned second blob fault")
            return original(identifier, contents)

        identifier = prepare(alice, "failed-blob")
        with patch.object(app.chat_service._attachment_store, "put", side_effect=fail_second):
            rejection(complete(alice, identifier, "failed-blob"), ErrorCode.UNKNOWN)
        assert len(calls) == 2 and app.state._runtime_payload() == before
        assert not list(Path(storage["attachment_dir"]).glob("*.bin"))
        assert not send(alice, "failed-album")["replayed"]
        identifier = prepare(alice, "postcommit-notification")
        files_before = set(Path(storage["attachment_dir"]).glob("*.bin"))
        with patch.object(app.chat_service, "_publish_history_reopened",
                          side_effect=ServiceError(ErrorCode.UNKNOWN, "Owned post-commit notification fault")):
            rejection(complete(alice, identifier, "postcommit-notification"), ErrorCode.UNKNOWN)
        assert ("u_alice", "postcommit-notification") in app.state.message_send_receipts
        committed_files = set(Path(storage["attachment_dir"]).glob("*.bin"))
        assert len(committed_files - files_before) == 2
        recovered = send(alice, "postcommit-notification")
        assert recovered["replayed"] and len(recovered["messages"]) == 2
        assert set(Path(storage["attachment_dir"]).glob("*.bin")) == committed_files

        def concurrent(_: int) -> dict:
            with Peer(address) as other:
                other.credential, other.actor = alice.credential, alice.actor
                return send(other, "racing-album")

        with ThreadPoolExecutor(max_workers=4) as executor:
            outcomes = list(executor.map(concurrent, range(4)))
        assert len({tuple(outcome["message_ids"]) for outcome in outcomes}) == 1
        assert sum(not outcome["replayed"] for outcome in outcomes) == 1

        identifier = prepare(alice, "late-photo-permission", conversation_id="album-group")
        policy = app.chat_service.group_policy("album-group", "u_bob", None, None, None)[0]
        app.chat_service.group_policy("album-group", "u_bob",
            policy.allowed & ~int(GroupPermission.PHOTO), 0, policy.revision)
        before = deepcopy(app.state._runtime_payload())
        files = set(Path(storage["attachment_dir"]).glob("*.bin"))
        rejection(complete(alice, identifier, "late-photo-permission"), ErrorCode.GROUP_SEND_FORBIDDEN)
        assert app.state._runtime_payload() == before
        assert set(Path(storage["attachment_dir"]).glob("*.bin")) == files
        identifier = prepare(alice, "late-membership", conversation_id="album-group")
        app.chat_service.leave_conversation(conversation_id="album-group", actor_user_id="u_alice", confirmed=True)
        rejection(complete(alice, identifier, "late-membership"), ErrorCode.CONVERSATION_ACCESS_DENIED)
        anchor = alice.request(MessageType.MESSAGE_SEND, {"conversation_id": PEER, "text": "reply anchor"})
        options = {"reply_to_message_id": anchor["payload"]["message_id"]}
        identifier = prepare(alice, "late-reply", options=options)
        app.chat_service.delete_message(conversation_id=PEER, actor_user_id="u_alice",
                                        message_id=options["reply_to_message_id"])
        rejection(complete(alice, identifier, "late-reply"), ErrorCode.UNKNOWN_MESSAGE)
        identifier = prepare(alice, "late-recipient-block")
        app.block_mute_service.block("u_bob", "u_alice")
        rejection(complete(alice, identifier, "late-recipient-block"), ErrorCode.BLOCKED_BY_RECIPIENT)
        app.block_mute_service.unblock("u_bob", "u_alice")
        app.state.conversations["album-private-new"] = ConversationRecord(
            "album-private-new", ["u_alice", "u_bob"], peer_kind="user",
        )
        identifier = prepare(alice, "late-private-policy", conversation_id="album-private-new")
        app.state.account_features.setdefault("u_bob", {})["premium"] = True
        app.chat_service.update_message_privacy("u_bob", {"audience": "contacts_or_premium", "revision": 0})
        before = deepcopy(app.state._runtime_payload())
        files = set(Path(storage["attachment_dir"]).glob("*.bin"))
        rejection(complete(alice, identifier, "late-private-policy"), ErrorCode.MESSAGES_RESTRICTED)
        assert app.state._runtime_payload() == before
        assert set(Path(storage["attachment_dir"]).glob("*.bin")) == files
        assert not app.attachment_uploads.sessions
    return {"atomic_save_and_second_blob_rollback": True, "four_racing_sessions_one_commit": True,
            "late_group_photo_permission_membership_reply_rechecked": True,
            "late_recipient_block_and_message_privacy_rechecked": True}


def lost_ack(storage: dict) -> dict:
    app = ServerApplication(**storage)
    dropped = []

    def configure(server) -> None:
        nonlocal dropped
        dropped = drop_first_reply(server, lambda frame: frame.get("type") == "photo_album_send_response", "request_id")

    with local_server(app, configure) as address:
        with Peer(address) as alice:
            alice.login("alice")
            try:
                send(alice, "album-lost-ack")
            except TimeoutError:
                pass
            else:
                raise AssertionError("Owned album ACK was not dropped")
        assert dropped == ["album-lost-ack"]
        before = deepcopy(app.state._runtime_payload())
        with Peer(address) as resumed:
            resumed.login("alice")
            result = send(resumed, "album-lost-ack")
            assert result["replayed"] and len(result["message_ids"]) == 2
            saved = next(item for item in before["conversations"] if item["conversation_id"] == PEER)
            assert app.state.conversations[PEER].messages == saved["messages"]
    return {"actual_response_dropped_after_commit": True, "retry_no_duplicate": True}


def restart_and_deletion(storage: dict) -> dict:
    with process_service(storage) as (address, before_pid, _), Peer(address) as alice:
        alice.login("alice")
        credential, actor = alice.credential, alice.actor
        first = send(alice, "album-process", [PHOTOS[index % 2] for index in range(10)])
        for identifier in first["message_ids"]:
            response = alice.request(MessageType.MESSAGE_DELETE,
                                     {"conversation_id": PEER, "message_id": identifier})
            assert response["type"] == "message_deleted", response
    with process_service(storage) as (address, after_pid, _), Peer(address) as resumed:
        assert before_pid != after_pid
        resumed.credential, resumed.actor = credential, actor
        replay = send(resumed, "album-process", [PHOTOS[index % 2] for index in range(10)])
        assert replay["replayed"] and replay["message_ids"] == first["message_ids"] and not replay["messages"]
        fresh = send(resumed, "album-after-restart")
        assert not fresh["replayed"] and not set(fresh["message_ids"]).intersection(first["message_ids"])
    restored = ServerApplication(**storage)
    assert restored.state.message_send_receipts[(actor, "album-process")].message_ids == tuple(first["message_ids"])
    return {"before_pid": before_pid, "after_pid": after_pid,
            "deleted_batch_stable_ids_without_resurrection": True, "fresh_ids_disjoint": True}


def receipt_migration(storage: dict) -> dict:
    app = ServerApplication(**storage)
    original = app.chat_service.send_message_once(
        conversation_id=PEER, sender_user_id="u_alice", text="Legacy scalar", request_id="old-scalar",
    )
    receipt = app.state.message_send_receipts[("u_alice", "old-scalar")]
    if "state_file" in storage:
        path = Path(storage["state_file"])
        saved = json.loads(path.read_text(encoding="utf-8"))
        for row in saved["message_send_receipts"]:
            row.pop("message_ids", None)
        path.write_text(json.dumps(saved), encoding="utf-8")
    else:
        with closing(sqlite3.connect(storage["db_file"])) as connection, connection:
            connection.execute("ALTER TABLE message_send_receipts DROP COLUMN message_ids_json")
    restored = ServerApplication(**storage)
    assert restored.state.message_send_receipts[("u_alice", "old-scalar")] == receipt
    replay = restored.chat_service.send_message_once(
        conversation_id=PEER, sender_user_id="u_alice", text="Legacy scalar", request_id="old-scalar",
    )
    assert replay[0].message_id == original[0].message_id and replay[1]
    values = asdict(receipt)
    for identifiers in ([receipt.message_id], ["other", "second"], [receipt.message_id] * 2,
                        [receipt.message_id, "x"] * 6, [receipt.message_id, None]):
        try:
            MessageSendReceipt(**{**values, "message_ids": identifiers})
        except ValueError:
            pass
        else:
            raise AssertionError("Malformed persisted batch IDs accepted")
    # The counter must retain every ID even if all batch rows were physically cleared.
    restored.state.message_send_receipts[("u_alice", "retained-batch")] = MessageSendReceipt(
        "u_alice", "retained-batch", PEER, "msg_900", "a" * 64, ("msg_900", "msg_909"),
    )
    restored.state.save_runtime_state()
    reopened = ServerApplication(**storage)
    assert reopened.chat_service._message_counter > 909
    return {"declared_old_schema_scalar_replay": True, "malformed_batch_ids_rejected": 5,
            "all_retained_ids_feed_counter": True}


def postgres_adapter_fixture() -> dict:
    """Exercise real SQL/parameter/row mapping against an explicit cursor fixture."""
    receipt = MessageSendReceipt("u_alice", "pg-album", PEER, "msg_900", "a" * 64,
                                 ("msg_900", "msg_901"))

    class Cursor:
        def __init__(self):
            self.query = ""
            self.calls = []

        def execute(self, sql, params=None):
            self.query = " ".join(sql.split())
            self.calls.append((self.query, params))

        def executemany(self, sql, rows):
            self.calls.append((" ".join(sql.split()), list(rows)))

        def fetchone(self):
            if "MAX(version)" in self.query:
                return (POSTGRES_SCHEMA_VERSION - 1,)
            return ({},) if "FROM runtime_snapshots" in self.query else None

        def fetchall(self):
            if "FROM message_send_receipts" in self.query:
                return [(receipt.user_id, receipt.request_id, receipt.conversation_id,
                         receipt.message_id, receipt.fingerprint, list(receipt.message_ids))]
            return []

    cursor = Cursor()

    class Connection:
        def cursor(self):
            return nullcontext(cursor)

    repository = PostgresStateRepository("unused-owned-album-cursor-fixture")
    with patch.object(repository, "_connect", side_effect=lambda: nullcontext(Connection())):
        repository.save({"message_send_receipts": [asdict(receipt)]})
        inserts = [(sql, rows) for sql, rows in cursor.calls if sql.startswith("INSERT INTO message_send_receipts")]
        assert len(inserts) == 1 and "message_ids_json)s::jsonb" in inserts[0][0]
        assert json.loads(inserts[0][1][0]["message_ids_json"]) == list(receipt.message_ids)
        assert MessageSendReceipt(**repository.load()["message_send_receipts"][0]) == receipt
        repository.save({"message_send_receipts": [{key: value for key, value in asdict(receipt).items()
                                                  if key != "message_ids"}]})
        inserts = [rows for sql, rows in cursor.calls if sql.startswith("INSERT INTO message_send_receipts")]
        assert json.loads(inserts[-1][0]["message_ids_json"]) == []
    assert any("ALTER TABLE message_send_receipts ADD COLUMN IF NOT EXISTS message_ids JSONB" in sql
               for sql, _ in cursor.calls)
    assert any("INSERT INTO schema_migrations" in sql and params[0] == POSTGRES_SCHEMA_VERSION
               for sql, params in cursor.calls)
    return {"adapter_sql_parameter_row_mapping_only": True, "live_postgres_accepted": False}


def verify_sdk(binary: Path, directory: Path) -> dict:
    directory.mkdir(parents=True, exist_ok=False)
    fixtures = []
    for name, contents, _, _ in PHOTOS:
        path = directory / name
        path.write_bytes(contents)
        fixtures.append(str(path))
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()

    def run(address: tuple[str, int], mode: str, label: str | None = None) -> None:
        result = subprocess.run([str(binary), str(address[1]), mode, *fixtures],
                                capture_output=True, text=True, timeout=45)
        (directory / ((label or mode) + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (mode, result.stdout, result.stderr)

    bad_complete = ["key", "peer", "replay", "ids-count", "ids-duplicate", "ids-type", "local-id",
                    "missing-members", "member-order", "member-id", "member-actor", "size", "fractional-size",
                    "group", "split-group", "format", "missing-format", "kind", "schedule",
                    "envelope-actor", "envelope-session", "type", "forward-name",
                    "forward-conversation", "forward-sender"]
    bad_upload = ["init-key", "init-size", "chunk-key", "chunk-sequence", "chunk-size", "chunk-upload"]
    modes = ["normal", "ten", "freeze", "invalid-input", "rebind-user", "rebind-session", "drop",
             "cap-missing", "cap-false", "cap-malformed", "cap-foreign", "cap-no-media", "cap-no-draft"]
    modes += ["bad-" + name for name in bad_complete + bad_upload]
    rows = []
    for mode in modes:
        app = ServerApplication()
        before = {item["message_id"] for item in app.state.conversations[PEER].messages}
        calls = []
        witnessed = []
        dropped = []
        dispatch = app.dispatch

        def mutate(message: dict, **options) -> dict:
            result = dispatch(message, **options)
            kind = message.get("type")
            if kind == INIT.value:
                calls.append(deepcopy(message["payload"]))
            target = ("account_features_response" if mode.startswith("cap-") else
                      "attachment_upload_init_response" if mode.startswith("bad-init-") else
                      "attachment_upload_chunk_ack" if mode.startswith("bad-chunk-") else
                      "photo_album_send_response" if mode.startswith("bad-") else "")
            if not target or result.get("type") != target or witnessed:
                return result
            result = deepcopy(result)
            body = result["payload"]
            if mode == "cap-missing":
                body.pop("photo_album_send_supported")
            elif mode == "cap-false":
                body["photo_album_send_supported"] = False
            elif mode == "cap-malformed":
                body["photo_album_send_supported"] = "true"
            elif mode == "cap-foreign":
                body["user_id"] = "u_bob"
            elif mode == "cap-no-media":
                body["media_send_once_supported"] = False
            elif mode == "cap-no-draft":
                body["media_send_clear_draft_supported"] = False
            elif mode in ("bad-key", "bad-init-key", "bad-chunk-key"):
                body["request_id"] = "foreign-operation"
            elif mode == "bad-init-size":
                body["chunk_size"] = 0
            elif mode == "bad-chunk-sequence":
                body["sequence"] += 1
            elif mode == "bad-chunk-size":
                body["received_bytes"] += 1
            elif mode == "bad-chunk-upload":
                body["upload_id"] = "foreign-upload"
            elif mode == "bad-peer":
                body["conversation_id"] = "conv_saved_alice"
            elif mode == "bad-replay":
                body["replayed"] = "false"
            elif mode == "bad-ids-count":
                body["message_ids"].pop()
            elif mode == "bad-ids-duplicate":
                body["message_ids"][1] = body["message_ids"][0]
            elif mode == "bad-ids-type":
                body["message_ids"][0] = 42
            elif mode == "bad-local-id":
                body["message_ids"][0] = body["messages"][0]["message_id"] = "local_foreign"
            elif mode == "bad-missing-members":
                body["messages"].pop()
            elif mode == "bad-member-order":
                body["messages"].reverse()
            elif mode == "bad-member-id":
                body["messages"][0]["message_id"] = "msg_foreign"
            elif mode == "bad-member-actor":
                body["messages"][0]["sender_user_id"] = "u_bob"
            elif mode == "bad-size":
                body["messages"][0]["size_bytes"] += 1
            elif mode == "bad-fractional-size":
                body["messages"][0]["size_bytes"] = 1.5
            elif mode == "bad-group":
                body["messages"][0]["grouped_id"] = ""
            elif mode == "bad-split-group":
                body["messages"][1]["grouped_id"] = "media_group_" + "0" * 32
            elif mode == "bad-format":
                body["messages"][0]["formatting"] = {"spans": [{"offset": 0, "length": 0, "tags": "**"}], "blocks": []}
            elif mode == "bad-missing-format":
                body["messages"][0].pop("formatting")
            elif mode == "bad-kind":
                body["messages"][0]["contact_card"] = {}
            elif mode == "bad-schedule":
                body["messages"][0]["scheduled_at_ms"] = 1e100
            elif mode == "bad-envelope-actor":
                result["actor_user_id"] = "u_bob"
            elif mode == "bad-envelope-session":
                result["session_id"] = "foreign-session"
            elif mode == "bad-type":
                result["type"] = "message_deliver"
            elif mode == "bad-forward-name":
                body["messages"][0]["forwarded_from_name"] = "Owned malformed forward marker"
            elif mode == "bad-forward-conversation":
                body["messages"][0]["forwarded_from_conversation_id"] = "conv_saved_alice"
            elif mode == "bad-forward-sender":
                body["messages"][0]["forwarded_from_sender_user_id"] = "u_bob"
            else:
                raise AssertionError("Unimplemented owned wire fault: " + mode)
            witnessed.append(mode)
            return result

        def configure(server) -> None:
            nonlocal dropped
            if mode == "drop":
                dropped = drop_first_reply(server, lambda frame: frame.get("type") == "photo_album_send_response", "request_id")

        with patch.object(app, "dispatch", side_effect=mutate), local_server(app, configure) as address:
            run(address, mode)
        if mode.startswith(("cap-", "bad-")):
            assert witnessed == [mode], (mode, witnessed)
        if mode.startswith("cap-") or mode == "invalid-input":
            assert not calls and not app.state.message_send_receipts
        else:
            assert calls and all(call["conversation_id"] == PEER and call["request_id"] == "sdk.ordinary.album"
                                 and call["options"]["silent"] is True for call in calls)
        members = {item["message_id"] for item in app.state.conversations[PEER].messages} - before
        if mode in ("rebind-user", "rebind-session") or mode.startswith(("bad-init-", "bad-chunk-")):
            assert not members and not app.state.message_send_receipts
        elif not mode.startswith("cap-") and mode != "invalid-input":
            receipt = app.state.message_send_receipts[("u_alice", "sdk.ordinary.album")]
            assert len(receipt.message_ids) == (10 if mode == "ten" else 2)
            assert members <= set(receipt.message_ids) and len(app.state.message_send_receipts) == 1
        if mode == "drop":
            assert dropped == ["sdk.ordinary.album"] and len(calls) == 2
        rows.append({"mode": mode, "passed": True, "wire_fault_witnessed": witnessed,
                     "init_count": len(calls), "dropped_replies": len(dropped)})
        (directory / "completed.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
        print("[ok] ordinary album SDK", mode, flush=True)
    processes = []
    for backend in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="album-sdk-restart-") as temporary:
            root = Path(temporary)
            storage = ({"state_file": str(root / "state.json")} if backend == "json"
                       else {"db_file": str(root / "state.sqlite")})
            storage["attachment_dir"] = str(root / "blobs")
            with process_service(storage) as (address, first_pid, _):
                run(address, "process-create", backend + "-process-create")
            before = ServerApplication(**storage).state.message_send_receipts[("u_alice", "sdk.ordinary.album")]
            with process_service(storage) as (address, second_pid, _):
                run(address, "process-replay", backend + "-process-replay")
            after = ServerApplication(**storage).state.message_send_receipts[("u_alice", "sdk.ordinary.album")]
            assert first_pid != second_pid and after == before
            processes.append({"backend": backend, "first_pid": first_pid, "second_pid": second_pid,
                              "same_durable_receipt": True})
    assert hashlib.sha256(binary.read_bytes()).hexdigest() == binary_hash
    result = {"passed": True, "binary_sha256": binary_hash, "modes": rows, "process_restarts": processes,
              "boundary": "Compiled Qt-free SDK and actual TCP/JSON/SQLite; generated PNG/witnessed wire/ACK/callback fixtures. No desktop/Core persistent intent or livePG acceptance."}
    (directory / "proof.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--sdk-only", action="store_true")
    args = parser.parse_args()
    if args.sdk_only and not args.sdk_binary:
        parser.error("--sdk-only requires --sdk-binary")
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    rows = []
    for backend in (() if args.sdk_only else ("json", "sqlite")):
        for case in (round_trip, invalid_and_binding, atomic_and_authority,
                     lost_ack, restart_and_deletion, receipt_migration):
            with tempfile.TemporaryDirectory(prefix="chat-photo-album-") as temporary:
                root = Path(temporary)
                storage = ({"state_file": str(root / "state.json")} if backend == "json"
                           else {"db_file": str(root / "state.sqlite")})
                storage["attachment_dir"] = str(root / "blobs")
                result = case(storage)
            rows.append({"backend": backend, "case": case.__name__, "passed": True, "result": result})
            (args.evidence_dir / "completed.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
            print("[ok]", backend, case.__name__, flush=True)
    adapter = postgres_adapter_fixture()
    sdk = verify_sdk(args.sdk_binary.resolve(), args.evidence_dir / "sdk") if args.sdk_binary else None
    (args.evidence_dir / "proof.json").write_text(json.dumps({"passed": True, "cases": rows,
        "postgres_adapter_fixture": adapter,
        "sdk": sdk,
        "boundary": "Owned TCP/JSON/SQLite/process paths; generated PNG/schema/save/blob/ACK fixtures. No desktop/Core outbox or live PostgreSQL acceptance."}, indent=2), encoding="utf-8")


if __name__ == "__main__":
    multiprocessing.freeze_support()
    main()
