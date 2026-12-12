"""Owned preserving-media API/SDK checks; native durable-body Retry remains separate."""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import multiprocessing
import subprocess
import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from dataclasses import asdict
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_message_send_idempotency import process_service
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.contact_cards import ContactCardIntent
from server.server.message_sends import (
    forward_intent_fingerprint,
    send_intent_fingerprint,
)
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.services.chat import (
    MAX_ACTIVE_UPLOADS_PER_USER,
    UPLOAD_IDLE_TIMEOUT_SECONDS,
)
from server.server.services.group_policy import GroupPermission
from server.server.state import ConversationRecord

PEER = "conv_alice_bob"
BODY = b"Owned media\x00bytes"
CAPTION = "Owned reliable media"
FORMATTING = {"spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": []}
SOURCES = (
    "server/server/protocol.py", "server/server/app.py", "server/server/services/chat.py",
    "server/server/services/attachment_uploads.py", "server/server/services/quick_reply_uploads.py",
    "server/server/services/quick_replies.py", "server/server/services/quick_reply_media.py",
    "server/server/services/image_metadata.py",
    "server/server/message_sends.py", "server/server/contact_cards.py",
    "client/src/backend/backend_models.h", "client/src/backend/chat_backend.h",
    "client/src/backend/text_send_operation.h", "client/src/transport/control_plane_client.h",
    "client/src/transport/control_plane_client.cpp", "client/src/transport/json_value.h",
    "client/src/transport/json_value.cpp", "client/src/transport/message_mentions.cpp",
    "client/src/transport/conversation_unread_state.cpp",
    "client/src/transport/attachment_send_once_test.cpp", "client/core/CMakeLists.txt",
    "scripts/validate_connection_resume.py", "scripts/call_transport_fixture.py",
    "scripts/validation_media.py", "scripts/validate_attachment_send_once.py",
)


def legacy_fingerprints() -> dict:
    # Expected values are from committed ede4b10 before the shared encoder.
    for clear, expected in (
        (True, "88e24f3adf6a417eb0bdd33746936bab422335456dceef96160f6305ae8a42d9"),
        (False, "756bbed0a3ef3da07bc6b1937d64c1676b4c1e98372f85d8fb5f605c3847f5e9"),
    ):
        assert send_intent_fingerprint(PEER, "Café 😀", "msg_1", True,
            4102444800000, None, 0, clear) == expected
    for author, captions, expected in (
        (False, False, "e17abc120fafda80afdcbdb1d6bf282954c09f0687933ddd7f4876e8ffe5b424"),
        (True, False, "d85e26768c9c9fd8c4891bcfdfca97d3dffdfabd9d46437f2fc2169af165461a"),
        (True, True, "af950852c5bf8218243a99e6d73068311f6148296e50a32f3bdda5109d890ac8"),
    ):
        assert forward_intent_fingerprint(PEER, "msg_1", "conv_saved_alice", author, captions) == expected
    for target, expected in (
        ("u_bob", "f3f18a19591ed57b70a9a9971cceaa2c6465c78fc69d51474af3efbdf69858ab"),
        ("", "19d260e6afdce6360e49d334d8e3aacec433d77a7432f33d980ffa2950c7a1b5"),
    ):
        intent = ContactCardIntent(PEER, "golden-contact", target, "Café 😀",
            "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Café\r\nEND:VCARD")
        assert intent.fingerprint() == expected
    return {"pre_refactor_committed_vectors": 7, "unicode_and_legacy_draft_forward_contact_fields": True}


def send(peer: Peer, key: str, **overrides) -> dict:
    return upload_document(peer, **{
        "conversation_id": PEER, "filename": "owned.bin", "mime_type": "application/octet-stream",
        "contents": BODY, "caption": CAPTION, "request_id": key, **overrides,
    })


def send_upload_chunks(peer: Peer, upload_id: str, key: str, contents: bytes,
                       chunk_size: int | None = None) -> None:
    size = len(contents) if chunk_size is None else chunk_size
    for sequence, offset in enumerate(range(0, len(contents), size)):
        body = contents[offset:offset + size]
        response = peer.request(MessageType.ATTACHMENT_UPLOAD_CHUNK_ONCE_REQUEST, {
            "upload_id": upload_id, "request_id": key, "sequence": sequence,
            "content_b64": base64.b64encode(body).decode("ascii"),
        })
        assert response["type"] == "attachment_upload_chunk_ack", response["payload"]
        assert response["payload"] == {"upload_id": upload_id, "request_id": key,
                                       "sequence": sequence, "received_bytes": offset + len(body)}


def prepare(peer: Peer, key: str, *, contents: bytes = BODY, **overrides) -> str:
    """Expose the real intermediate buffer for crossed-route and commit fault tests."""
    response = peer.request(MessageType.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST, {
        "conversation_id": PEER, "filename": "owned.bin", "mime_type": "application/octet-stream",
        "total_size_bytes": len(contents), "request_id": key, **overrides,
    })
    assert response["type"] == "attachment_upload_init_response", response["payload"]
    assert response["payload"]["request_id"] == key
    upload_id = response["payload"]["upload_id"]
    send_upload_chunks(peer, upload_id, key, contents)
    return upload_id


def complete(peer: Peer, upload_id: str, key: str, **overrides) -> dict:
    return peer.request(MessageType.ATTACHMENT_UPLOAD_COMPLETE_ONCE_REQUEST, {
        "upload_id": upload_id, "request_id": key, "caption": CAPTION, **overrides,
    })


def error(response: dict, *codes: ErrorCode) -> None:
    assert response["type"] == "error", response["type"]
    assert response["payload"]["code"] in codes, response["payload"]


def round_trip(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        features = alice.request(MessageType.ACCOUNT_FEATURES_GET_REQUEST, {})
        assert features["payload"]["media_send_once_supported"] is True
        draft = alice.request(MessageType.FORMATTED_DRAFT_SAVE_REQUEST, {
            "conversation_id": PEER, "text": "Independent draft", "formatting": FORMATTING,
        })
        assert draft["type"] == "draft_save_response"
        before_draft = asdict(app.drafts_service.get("u_alice", PEER))
        first = send(alice, "media-roundtrip", options={"clear_draft": False, "formatting": FORMATTING})
        bob.expect_delivery(first["message_id"])
        before = deepcopy(app.state._runtime_payload())
        fanouts = []
        original = app._fanout_to_conversation

        def observe(**kwargs):
            fanouts.append(kwargs["message_type"])
            return original(**kwargs)

        with patch.object(app, "_fanout_to_conversation", side_effect=observe):
            replay = send(alice, "media-roundtrip", options={"clear_draft": False, "formatting": FORMATTING})
        assert not first["replayed"] and replay["replayed"] and not fanouts
        assert replay["message_id"] == first["message_id"] and replay["attachment_id"] == first["attachment_id"]
        assert app.state._runtime_payload() == before, "Replay changed durable/unread/draft/notification state"
        assert asdict(app.drafts_service.get("u_alice", PEER)) == before_draft
        fetched = alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": first["attachment_id"]})
        assert base64.b64decode(fetched["payload"]["content_b64"]) == BODY
        assert len(app.state.message_send_receipts) == 1
    restored = ServerApplication(**storage)
    assert restored.state._runtime_payload() == app.state._runtime_payload()
    assert base64.b64decode(restored.chat_service.fetch_attachment(
        attachment_id=first["attachment_id"], requester_user_id="u_alice",
    ).content_b64) == BODY
    return {"canonical_message": first["message_id"], "exact_bytes": True, "replay_no_effects": True}


def conflicts_and_binding(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        first = send(alice, "media-conflict")
        for changes in ({"caption": "Changed"}, {"contents": b"Changed bytes"},
                        {"filename": "changed.bin"}, {"options": {"silent": True}},
                        {"options": {"clear_draft": False}}):
            upload_id = prepare(alice, "media-conflict", **{
                key: value for key, value in changes.items() if key != "caption"
            })
            error(complete(alice, upload_id, "media-conflict", **{
                key: value for key, value in changes.items() if key == "caption"
            }), ErrorCode.INVALID_INPUT_PAYLOAD)
        error(alice.request(MessageType.MESSAGE_SEND, {
            "conversation_id": PEER, "text": "Cross-kind", "request_id": "media-conflict",
        }), ErrorCode.INVALID_INPUT_PAYLOAD)
        other = send(bob, "media-conflict")
        assert other["message_id"] != first["message_id"] and len(app.state.message_send_receipts) == 2
        upload_id = prepare(alice, "media-live-buffer")
        saved = bytes(app.chat_service._uploads[upload_id].buffer)
        error(complete(bob, upload_id, "media-live-buffer"), ErrorCode.UNKNOWN_UPLOAD)
        error(complete(alice, upload_id, "media-wrong-key"), ErrorCode.UNKNOWN_UPLOAD)
        error(alice.request(MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST, {
            "upload_id": upload_id, "caption": CAPTION,
        }), ErrorCode.UNKNOWN_UPLOAD)
        for kind, extra in (
            (MessageType.ATTACHMENT_UPLOAD_CHUNK_ONCE_REQUEST, {"request_id": "wrong-key"}),
            (MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST, {}),
        ):
            error(alice.request(kind, {"upload_id": upload_id, "sequence": 1,
                "content_b64": "YQ==", **extra}), ErrorCode.UNKNOWN_UPLOAD)
        assert bytes(app.chat_service._uploads[upload_id].buffer) == saved
        assert complete(alice, upload_id, "media-live-buffer")["type"] == "message_deliver"
    return {"conflict_dimensions": 5, "cross_kind_and_actor": True, "wrong_mode_key_preserved_buffer": True}


def malformed_and_legacy(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice:
        alice.login("alice")
        for kind in (MessageType.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST,
                     MessageType.ATTACHMENT_UPLOAD_CHUNK_ONCE_REQUEST,
                     MessageType.ATTACHMENT_UPLOAD_COMPLETE_ONCE_REQUEST):
            for malformed in (None, [], True, "invalid"):
                error(alice.request(kind, malformed), ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        base = {"conversation_id": PEER, "filename": "owned.bin", "mime_type": "application/octet-stream",
                "total_size_bytes": len(BODY), "request_id": "valid-key"}
        for changed in ({"request_id": ""}, {"request_id": "bad/key"}, {"request_id": 1},
                        {"total_size_bytes": True}, {"options": []}, {"extra": True},
                        {"options": {"clear_draft": True}}, {"options": {"clear_draft": 0}}):
            response = alice.request(MessageType.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST, {**base, **changed})
            error(response, ErrorCode.INVALID_ATTACHMENT_PAYLOAD, ErrorCode.INVALID_INPUT_PAYLOAD)
        assert not app.chat_service._uploads and not app.state.message_send_receipts
        upload_id = prepare(alice, "media-strict-live")
        for sequence in (True, 1.5, -1, "1"):
            error(alice.request(MessageType.ATTACHMENT_UPLOAD_CHUNK_ONCE_REQUEST, {
                "upload_id": upload_id, "request_id": "media-strict-live",
                "sequence": sequence, "content_b64": "YQ==",
            }), ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        error(complete(alice, upload_id, "media-strict-live", caption=False), ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        assert bytes(app.chat_service._uploads[upload_id].buffer) == BODY
        assert complete(alice, upload_id, "media-strict-live")["type"] == "message_deliver"
        receipt_count = len(app.state.message_send_receipts)
        first = send(alice, "")
        second = send(alice, "")
        assert first["message_id"] != second["message_id"]
        assert "replayed" not in first and "request_id" not in first
        assert len(app.state.message_send_receipts) == receipt_count
        assert send(alice, "", options={"clear_draft": True})["message_id"]
    return {"strict_once_schema": True, "legacy_distinct_sends_and_clear_true": True}


def lifecycle_and_schedule(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice:
        alice.login("alice")
        first = send(alice, "media-edited")
        app.chat_service.edit_message(conversation_id=PEER, actor_user_id="u_alice",
            message_id=first["message_id"], new_text="Canonical current caption")
        assert send(alice, "media-edited")["text"] == "Canonical current caption"
        app.chat_service.delete_message(conversation_id=PEER, actor_user_id="u_alice", message_id=first["message_id"])
        error(complete(alice, prepare(alice, "media-edited"), "media-edited"), ErrorCode.MESSAGE_ALREADY_DELETED)
        send(alice, "media-hidden")
        app.chat_service.update_conversation_history(PEER, "u_alice", False, False)
        error(complete(alice, prepare(alice, "media-hidden"), "media-hidden"), ErrorCode.MESSAGE_ALREADY_DELETED)
        due = app.chat_service._now_ms() + 60000
        options = {"scheduled_at_ms": due, "silent": True}
        scheduled = send(alice, "media-scheduled", options=options)
        assert scheduled["scheduled"]
        app.chat_service.release_due_scheduled(now_ms=due + 1)
        with patch.object(app.chat_service, "_now_ms", return_value=due + 2):
            replay = send(alice, "media-scheduled", options=options)
        assert replay["replayed"] and replay["message_id"] == scheduled["message_id"] and not replay["scheduled"]
    return {"canonical_edit": True, "no_deleted_or_hidden_resurrection": True, "original_past_schedule": True}


def rollback_and_race(storage: dict) -> dict:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice:
        alice.login("alice")
        upload_id = prepare(alice, "media-failed-save")
        before = deepcopy(app.state._runtime_payload())
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned persistence failure")):
            error(complete(alice, upload_id, "media-failed-save"), ErrorCode.UNKNOWN)
        assert app.state._runtime_payload() == before
        assert not list(Path(storage["attachment_dir"]).glob("*.bin")), "Failed commit left a blob"
        assert ServerApplication(**storage).state._runtime_payload() == before
        assert not send(alice, "media-failed-save")["replayed"]

        def concurrent(_: int) -> dict:
            with Peer(address) as participant:
                participant.credential, participant.actor = alice.credential, alice.actor
                return send(participant, "media-racing")

        with ThreadPoolExecutor(max_workers=4) as executor:
            outcomes = list(executor.map(concurrent, range(4)))
        assert len({result["message_id"] for result in outcomes}) == 1
        assert sum(not result["replayed"] for result in outcomes) == 1
        assert len(app.state.message_send_receipts) == 2
    return {"atomic_receipt_message_blob_rollback": True, "four_concurrent_sessions_one_commit": True}


def membership_and_reply(storage: dict) -> dict:
    app = ServerApplication(**storage)
    app.state.conversations["owned-media-group"] = ConversationRecord(
        "owned-media-group", ["u_alice", "u_bob"], roles={"u_bob": "owner"}, peer_kind="group",
    )
    with local_server(app) as address, Peer(address) as alice:
        alice.login("alice")
        anchor = send(alice, "media-anchor")
        options = {"reply_to_message_id": anchor["message_id"], "formatting": FORMATTING}
        first = send(alice, "media-reply", options=options)
        app.chat_service.delete_message(conversation_id=PEER, actor_user_id="u_alice", message_id=anchor["message_id"])
        replay = send(alice, "media-reply", options=options)
        assert replay["replayed"] and replay["message_id"] == first["message_id"]
        group = send(alice, "media-lost-access", conversation_id="owned-media-group")
        app.chat_service.leave_conversation(conversation_id="owned-media-group", actor_user_id="u_alice", confirmed=True)
        response = alice.request(MessageType.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST, {
            "conversation_id": "owned-media-group", "filename": "owned.bin", "mime_type": "application/octet-stream",
            "total_size_bytes": len(BODY), "request_id": "media-lost-access",
        })
        error(response, ErrorCode.CONVERSATION_ACCESS_DENIED)
        assert group["message_id"]
    return {"replay_does_not_revalidate_deleted_reply": True, "current_membership_required": True}


def changed_permissions(storage: dict) -> dict:
    app = ServerApplication(**storage)
    app.state.conversations["owned-media-policy"] = ConversationRecord(
        "owned-media-policy", ["u_alice", "u_bob"], roles={"u_bob": "owner"}, peer_kind="group",
    )
    app.state.account_features.setdefault("u_alice", {})["premium"] = True
    with local_server(app) as address, Peer(address) as alice:
        alice.login("alice")
        group = send(alice, "media-policy-replay", conversation_id="owned-media-policy")
        policy = app.chat_service.group_policy("owned-media-policy", "u_bob", None, None, None)[0]
        app.chat_service.group_policy("owned-media-policy", "u_bob",
            policy.allowed & ~int(GroupPermission.FILE), 0, policy.revision)
        assert send(alice, "media-policy-replay", conversation_id="owned-media-policy")["message_id"] == group["message_id"]
        new = prepare(alice, "media-policy-new", conversation_id="owned-media-policy")
        error(complete(alice, new, "media-policy-new"), ErrorCode.GROUP_SEND_FORBIDDEN)
        due = app.chat_service._now_ms() + 60000
        options = {"scheduled_at_ms": due, "schedule_repeat_period": 86400}
        repeat = send(alice, "media-repeat-replay", options=options)
        app.state.account_features["u_alice"]["premium"] = False
        replay = send(alice, "media-repeat-replay", options=options)
        assert replay["replayed"] and replay["message_id"] == repeat["message_id"]
        response = alice.request(MessageType.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST, {
            "conversation_id": PEER, "filename": "owned.bin", "mime_type": "application/octet-stream",
            "total_size_bytes": len(BODY), "request_id": "media-repeat-new", "options": options,
        })
        error(response, ErrorCode.SCHEDULE_REPEAT_PREMIUM_REQUIRED)
    return {"committed_replay_after_file_or_premium_withdrawal": True, "new_send_still_authorized": True}


def attachment_snapshot_barrier(storage: dict) -> dict:
    app = ServerApplication(**storage)
    staged = threading.Event()
    release = threading.Event()
    with local_server(app) as address, Peer(address) as alice:
        alice.login("alice")
        upload_id = prepare(alice, "media-snapshot-failure")
        before = deepcopy(app.state._runtime_payload())

        def reject_staged(*_args, **_kwargs):
            staged.set()
            assert release.wait(5), "Owned staged-attachment barrier timed out"
            raise ServiceError(ErrorCode.UNKNOWN, "Owned staged-message failure")

        with (patch.object(app.chat_service, "_commit_new_message", side_effect=reject_staged),
              ThreadPoolExecutor(max_workers=2) as executor):
            failed = executor.submit(complete, alice, upload_id, "media-snapshot-failure")
            try:
                assert staged.wait(5)
                saving = executor.submit(app.state.save_runtime_state)
                assert not saving.done()
                # Wait on the future itself: a snapshot must remain blocked until rollback.
                try:
                    saving.result(timeout=0.15)
                except TimeoutError:
                    pass
                else:
                    raise AssertionError("Whole-state snapshot published a staged attachment")
            finally:
                release.set()
            error(failed.result(timeout=5), ErrorCode.UNKNOWN)
            saving.result(timeout=5)
        assert app.state._runtime_payload() == before
        assert ServerApplication(**storage).state._runtime_payload() == before
        assert not list(Path(storage["attachment_dir"]).glob("*.bin"))
    return {"staged_attachment_not_exported_by_concurrent_snapshot": True, "rollback_before_guard_release": True}


def idle_upload_retirement(storage: dict) -> dict:
    app = ServerApplication(**storage)
    now = [100.0]
    with (patch.object(app.chat_service, "_upload_now_seconds", side_effect=lambda: now[0]),
          local_server(app) as address, Peer(address) as alice):
        alice.login("alice")
        active = prepare(alice, "media-idle-active", total_size_bytes=len(BODY) + 1)
        for index in range(MAX_ACTIVE_UPLOADS_PER_USER - 1):
            initialized = alice.request(MessageType.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST, {
                "conversation_id": PEER, "filename": "idle.bin", "mime_type": "application/octet-stream",
                "total_size_bytes": 1, "request_id": f"media-idle-{index}",
            })
            assert initialized["type"] == "attachment_upload_init_response"
        error(alice.request(MessageType.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST, {
            "conversation_id": PEER, "filename": "limit.bin", "mime_type": "application/octet-stream",
            "total_size_bytes": 1, "request_id": "media-idle-limit",
        }), ErrorCode.UPLOAD_LIMIT_REACHED)
        now[0] += UPLOAD_IDLE_TIMEOUT_SECONDS - 1
        refreshed = alice.request(MessageType.ATTACHMENT_UPLOAD_CHUNK_ONCE_REQUEST, {
            "upload_id": active, "request_id": "media-idle-active", "sequence": 1, "content_b64": "eA==",
        })
        assert refreshed["type"] == "attachment_upload_chunk_ack"
        stamp = app.chat_service._uploads[active].last_activity_seconds
        now[0] += 1
        fresh = prepare(alice, "media-idle-new")
        assert len(app.chat_service._uploads) == 2, "Expired buffers retained occupied slots"
        error(complete(alice, active, "wrong-key"), ErrorCode.UNKNOWN_UPLOAD)
        assert app.chat_service._uploads[active].last_activity_seconds == stamp
        accepted = complete(alice, active, "media-idle-active")
        assert accepted["type"] == "message_deliver"
        legacy = alice.request(MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST, {
            "conversation_id": PEER, "filename": "legacy.bin", "mime_type": "application/octet-stream",
            "total_size_bytes": len(BODY), "options": {"clear_draft": True},
        })["payload"]["upload_id"]
        before = deepcopy(app.state._runtime_payload())
        now[0] += UPLOAD_IDLE_TIMEOUT_SECONDS
        # Even an expired buffer cannot be retired by a crossed key/mode call.
        error(complete(alice, legacy, "foreign-operation"), ErrorCode.UNKNOWN_UPLOAD)
        assert legacy in app.chat_service._uploads
        error(alice.request(MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST, {
            "upload_id": legacy, "caption": CAPTION,
        }), ErrorCode.UNKNOWN_UPLOAD)
        error(complete(alice, fresh, "media-idle-new"), ErrorCode.UNKNOWN_UPLOAD)
        assert app.state._runtime_payload() == before, "Expiry changed durable/draft/message state"
        replay = send(alice, "media-idle-active", contents=BODY + b"x")
        assert replay["replayed"] and replay["message_id"] == accepted["payload"]["message_id"]
    return {"monotonic_idle_seconds": UPLOAD_IDLE_TIMEOUT_SECONDS, "slots_recovered": True,
            "active_chunks_refresh": True, "crossed_requests_do_not_retire_or_refresh": True,
            "committed_receipt_survives_expiration": True}


def process_restart(storage: dict) -> dict:
    with process_service(storage) as (address, before_pid, _), Peer(address) as alice:
        alice.login("alice")
        credential, actor = alice.credential, alice.actor
        first = send(alice, "media-process-restart")
        abandoned = prepare(alice, "media-abandoned", total_size_bytes=len(BODY) + 1)
    with process_service(storage) as (address, after_pid, _), Peer(address) as resumed:
        assert before_pid != after_pid
        resumed.credential, resumed.actor = credential, actor
        replay = send(resumed, "media-process-restart")
        assert replay["replayed"] and replay["message_id"] == first["message_id"]
        live = prepare(resumed, "media-after-restart")
        assert live != abandoned
        error(complete(resumed, abandoned, "media-abandoned"), ErrorCode.UNKNOWN_UPLOAD)
        assert complete(resumed, live, "media-after-restart")["type"] == "message_deliver"
        fetched = resumed.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": first["attachment_id"]})
        assert base64.b64decode(fetched["payload"]["content_b64"]) == BODY
    return {"before_pid": before_pid, "after_pid": after_pid, "original_session_and_receipt": True,
            "abandoned_buffer_not_resumed_or_crossed": True}


def sdk_cases(binary: Path, folder: Path) -> list[dict]:
    rows = []
    modes = ["normal", "absent", "false", "malformed", "foreign", "rebind-user", "rebind-session",
             "progress-user", "progress-session", "drop", "ack-init-key", "ack-init-size",
             "ack-chunk-key", "ack-chunk-sequence", "ack-chunk-size", "ack-complete-key",
             "ack-complete-replayed", "ack-complete-size", "ack-complete-actor", "ack-complete-peer"]
    for mode in modes:
        app = ServerApplication(db_file=str(folder / f"sdk-{mode}.sqlite"),
                                attachment_dir=str(folder / f"sdk-{mode}-blobs"))
        requests = []
        mutations = []
        responses = []
        original = app.dispatch

        def dispatch(request, *, mode=mode, requests=requests, original=original, mutations=mutations,
                     responses=responses,
                     **kwargs):
            requests.append({"type": request["type"], "payload": deepcopy(request.get("payload", {}))})
            response = original(request, **kwargs)
            kind = response.get("type")
            payload = response.get("payload", {})
            responses.append({"type": kind, "error_code": payload.get("code")})
            if kind == "account_features_response":
                if mode == "absent":
                    payload.pop("media_send_once_supported", None)
                elif mode in {"false", "malformed"}:
                    payload["media_send_once_supported"] = False if mode == "false" else "true"
                elif mode == "foreign":
                    payload["user_id"] = "u_bob"
            stage = ("init" if kind == "attachment_upload_init_response" else "chunk"
                     if kind == "attachment_upload_chunk_ack" else "complete" if kind == "message_deliver" else "")
            if mode.startswith(f"ack-{stage}-") and stage and not mutations:
                field = mode.removeprefix(f"ack-{stage}-")
                name = {"key": "request_id", "actor": "sender_user_id", "peer": "conversation_id",
                        "size": {"init": "chunk_size", "chunk": "received_bytes", "complete": "size_bytes"}[stage]}.get(field, field)
                payload[name] = (True if field == "size" else 0.5 if field == "sequence"
                                 else "false" if field == "replayed" else "wrong-value")
                mutations.append(mode)
            return response

        app.dispatch = dispatch
        dropped = []

        def configure(server, *, mode=mode, dropped=dropped):
            if mode == "drop":
                dropped.append(drop_first_reply(server, lambda frame: (
                    frame.get("type") == "message_deliver"
                    and not frame.get("correlation_id", "").startswith("push_")
                    and frame.get("payload", {}).get("request_id") == "owned-sdk-media-once"
                ), "message_id"))

        with local_server(app, configure) as address:
            result = subprocess.run([str(binary), address[0], str(address[1]), mode],
                                    capture_output=True, text=True, timeout=90, check=False)
        (folder / f"sdk-{mode}.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        uploads = [request for request in requests if request["type"].startswith("attachment_upload_")]
        (folder / f"sdk-{mode}-operations.json").write_text(json.dumps({
            "return_code": result.returncode, "upload_requests": uploads,
            "declared_mutations": mutations, "dropped_message_ids": dropped,
            "request_types": [request["type"] for request in requests],
            "response_types": responses,
        }, indent=2) + "\n", encoding="utf-8")
        assert result.returncode == 0, (mode, result.stdout, result.stderr)
        assert all("_once_request" in request["type"] for request in uploads), "Unkeyed fallback occurred"
        if mode in {"absent", "false", "malformed", "foreign", "rebind-user", "rebind-session"}:
            assert not uploads
        if mode.startswith("progress-"):
            assert len(uploads) == 1 and uploads[0]["type"] == "attachment_upload_init_once_request"
        if mode.startswith("ack-"):
            assert mutations == [mode]
        if mode == "drop":
            assert len(dropped) == 1 and len(dropped[0]) == 1 and len(app.state.message_send_receipts) == 1
        rows.append({"case": f"sdk-{mode}", "passed": True, "upload_requests": len(uploads)})
        print("[ok] SDK", mode, flush=True)
    for backend in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="owned-media-sdk-restart-") as temporary:
            directory = Path(temporary)
            private = directory / "private-recovery.txt"
            storage = ({"state_file": str(directory / "state.json")} if backend == "json"
                       else {"db_file": str(directory / "state.sqlite")})
            storage["attachment_dir"] = str(directory / "blobs")
            pids = []
            for mode in ("process-first", "process-resume"):
                with process_service(storage) as (address, pid, _):
                    pids.append(pid)
                    result = subprocess.run([str(binary), address[0], str(address[1]), mode, str(private)],
                        capture_output=True, text=True, timeout=90, check=False)
                (folder / f"sdk-{backend}-{mode}.log").write_text(result.stdout + result.stderr, encoding="utf-8")
                assert result.returncode == 0, (backend, mode, result.stdout, result.stderr)
            assert pids[0] != pids[1]
            private.unlink()
            assert len(ServerApplication(**storage).state.message_send_receipts) == 1
            rows.append({"case": f"sdk-{backend}-process-restart", "passed": True, "owned_service_pids": pids})
            print("[ok] SDK", backend, "process-restart", flush=True)
    return rows


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--sdk-only", action="store_true")
    args = parser.parse_args()
    folder = args.evidence_dir.resolve()
    folder.mkdir(parents=True, exist_ok=False)
    frozen = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    rows = [{"case": "legacy_fingerprints", "result": legacy_fingerprints(), "passed": True}]
    if not args.sdk_only:
        for backend in ("json", "sqlite"):
            for case in (round_trip, conflicts_and_binding, malformed_and_legacy,
                         lifecycle_and_schedule, rollback_and_race, membership_and_reply,
                         changed_permissions, attachment_snapshot_barrier, idle_upload_retirement, process_restart):
                with tempfile.TemporaryDirectory(prefix="owned-media-once-") as temporary:
                    directory = Path(temporary)
                    storage = ({"state_file": str(directory / "state.json")} if backend == "json"
                               else {"db_file": str(directory / "state.sqlite")})
                    storage["attachment_dir"] = str(directory / "blobs")
                    result = case(storage)
                rows.append({"backend": backend, "case": case.__name__, "result": result, "passed": True})
                (folder / "completed-cases.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
                print("[ok]", backend, case.__name__, flush=True)
    if args.sdk_binary:
        binary = args.sdk_binary.resolve()
        binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
        rows.extend(sdk_cases(binary, folder))
        assert hashlib.sha256(binary.read_bytes()).hexdigest() == binary_hash
    assert rows and frozen == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    (folder / "verification.json").write_text(json.dumps({
        "passed": True, "cases": rows, "source_sha256": frozen,
        "sdk_binary_sha256": binary_hash if args.sdk_binary else None,
        "boundary": "Real owned TCP/JSON/SQLite/process paths; explicit storage/ACK/capability/drop faults. No PostgreSQL runtime, native durable body/Retry or whole-stage acceptance.",
    }, indent=2) + "\n", encoding="utf-8")
    print(f"Preserving media once: {len(rows)} checks passed")


if __name__ == "__main__":
    multiprocessing.freeze_support()
    main()
