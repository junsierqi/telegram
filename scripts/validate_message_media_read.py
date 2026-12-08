"""Exercise media-only receipts over TCP with durable viewer and privacy checks."""
from __future__ import annotations

import base64
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
import json
from pathlib import Path
import sys
import tempfile
import time
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_message_deletion import login
from scripts.validate_saved_message_groups import expect, forward
from server.server.app import ServerApplication
from server.server.media_read import MEDIA_READ_USERS
from server.server.protocol import MessageType

CHAT = "conv_alice_bob"
UPDATE = "message_media_read_update"


def sync(peer: Peer, conversation: str, **options) -> dict:
    result = expect(peer, MessageType.CONVERSATION_SYNC, {
        "conversation_ids": [conversation], **options,
    }, "conversation_sync")
    return next((item for item in result["conversations"]
                 if item["conversation_id"] == conversation), {})


def message(peer: Peer, conversation: str, identifier: str) -> dict:
    snapshot = sync(peer, conversation)
    assert MEDIA_READ_USERS not in json.dumps(snapshot), "Private readers escaped projection"
    return next(item for item in snapshot["messages"] if item["message_id"] == identifier)


def stored(app: ServerApplication, conversation: str, identifier: str) -> dict:
    return next(item for item in app.state.conversations[conversation].messages
                if item["message_id"] == identifier)


def upload(peer: Peer, conversation: str, kind: str, **options) -> dict:
    # Opaque transport bytes test authority, not native decoding or playback.
    contents = b"owned typed media receipt transport fixture"
    video = kind == "video_note"
    initialized = expect(peer, MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST, {
        "conversation_id": conversation, "filename": "note.mp4" if video else "note.wav",
        "mime_type": "video/mp4" if video else "audio/wav", "total_size_bytes": len(contents),
        "options": {"document_media": {"kind": kind}, **options},
    }, "attachment_upload_init_response")
    identifier = initialized["upload_id"]
    expect(peer, MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST, {
        "upload_id": identifier, "sequence": 0,
        "content_b64": base64.b64encode(contents).decode("ascii"),
    }, "attachment_upload_chunk_ack")
    result = expect(peer, MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST, {
        "upload_id": identifier, "caption": "",
    }, "message_deliver")
    time.sleep(0.21)
    return result


def receipt(peer: Peer, conversation: str, item: dict, code: str = "") -> dict:
    response = peer.request(MessageType.MESSAGE_MEDIA_READ, {
        "conversation_id": conversation, "message_id": item["message_id"],
        "attachment_id": item["attachment_id"],
    })
    if code:
        assert response["type"] == "error" and response["payload"]["code"] == code, response
    else:
        assert response["type"] == UPDATE, response
        assert response["payload"] == {
            "conversation_id": conversation, "message_id": item["message_id"],
            "attachment_id": item["attachment_id"], "media_unread": False,
        }, response
    return response


def verify(kind: str, directory: Path) -> None:
    now = 1_800_000_000
    storage = {"state_file" if kind == "json" else "db_file": str(directory / ("read." + kind))}
    app = ServerApplication(clock=lambda: now, **storage)
    app.auth_service.register(username="carol", password="carol_pw", display_name="Media reader",
                              device_id="media-read-fixture-registration")
    with (local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob,
          Peer(endpoint) as second_bob, Peer(endpoint) as carol):
        for peer, user, device in ((alice, "alice", "sender"), (bob, "bob", "reader"),
                                   (second_bob, "bob", "second"), (carol, "carol", "outsider")):
            login(peer, user, "media-read-" + device)
        own = open_chat(bob, bob.actor)["conversation_id"]
        recipient = open_chat(bob, carol.actor)["conversation_id"]
        voice = upload(alice, CHAT, "voice")
        identifier = voice["message_id"]
        assert voice["media_unread"] is True
        assert message(bob, CHAT, identifier)["media_unread"] is True
        assert any(item["type"] == "message_deliver"
                   and item["payload"]["message_id"] == identifier
                   and item["payload"]["media_unread"] is True for item in bob.pending)
        assert message(alice, CHAT, identifier)["media_unread"] is True
        before_read = sync(bob, CHAT)
        expect(bob, MessageType.MESSAGE_READ, {
            "conversation_id": CHAT, "message_id": identifier,
        }, "message_read_update")
        assert message(bob, CHAT, identifier)["media_unread"] is True
        receipt(carol, CHAT, voice, "conversation_access_denied")
        receipt(alice, CHAT, voice, "invalid_input_payload")
        receipt(bob, CHAT, {**voice, "attachment_id": "stale-body"}, "invalid_input_payload")
        for field in ("conversation_id", "message_id", "attachment_id"):
            for value in (None, [], True, "", "x" * 257):
                response = bob.request(MessageType.MESSAGE_MEDIA_READ, {
                    "conversation_id": CHAT, "message_id": identifier,
                    "attachment_id": voice["attachment_id"], field: value,
                })
                assert response["type"] == "error" and response["payload"]["code"] == "invalid_input_payload", response
        conversation = app.state.conversations[CHAT]
        original = deepcopy(stored(app, CHAT, identifier))
        sequence, changes = conversation.change_seq, deepcopy(conversation.changes)
        markers = dict(conversation.read_markers)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("declared receipt writer failure")):
            receipt(bob, CHAT, voice, "unknown")
        assert stored(app, CHAT, identifier) == original
        assert conversation.change_seq == sequence and conversation.changes == changes
        assert conversation.read_markers == markers
        assert message(bob, CHAT, identifier)["media_unread"] is True
        durable_failure = ServerApplication(clock=lambda: now, **storage)
        assert stored(durable_failure, CHAT, identifier)[MEDIA_READ_USERS] == []
        for peer in (alice, bob, second_bob, carol):
            peer.pending.clear()
        receipt(bob, CHAT, voice)
        assert conversation.read_markers == markers, "Media receipt changed dialog watermark"
        assert message(bob, CHAT, identifier)["media_unread"] is False
        assert message(second_bob, CHAT, identifier)["media_unread"] is False
        assert message(alice, CHAT, identifier)["media_unread"] is False
        for peer in (alice, second_bob):
            updates = [item for item in peer.pending if item["type"] == UPDATE]
            assert any(item["payload"]["message_id"] == identifier for item in updates), updates
            assert MEDIA_READ_USERS not in json.dumps(updates)
        version = conversation.change_seq
        receipt(bob, CHAT, voice)
        assert conversation.change_seq == version, "Retry was not idempotent"
        delta = sync(bob, CHAT, cursors={CHAT: identifier}, versions={CHAT: sequence})
        assert any(item["kind"] == "media_read" and item["media_unread"] is False
                   and item["attachment_id"] == voice["attachment_id"]
                   and not item["reader_user_id"] for item in delta["changes"]), delta
        saved = forward(bob, CHAT, identifier, own)
        assert saved["media_unread"] is False
        assert message(bob, own, saved["message_id"])["media_unread"] is False
        receipt(bob, own, saved, "invalid_input_payload")
        forwarded = forward(bob, own, saved["message_id"], recipient)
        assert forwarded["media_unread"] is True
        assert message(carol, recipient, forwarded["message_id"])["media_unread"] is True
        assert stored(app, recipient, forwarded["message_id"])[MEDIA_READ_USERS] == []
        receipt(carol, recipient, forwarded)
        assert stored(app, CHAT, identifier)[MEDIA_READ_USERS] == [bob.actor]
        assert stored(app, own, saved["message_id"])[MEDIA_READ_USERS] == []
        music = upload(alice, CHAT, "music")
        assert message(bob, CHAT, music["message_id"])["media_unread"] is None
        receipt(bob, CHAT, music, "invalid_input_payload")
        legacy = upload(alice, CHAT, "voice")
        stored(app, CHAT, legacy["message_id"]).pop(MEDIA_READ_USERS)
        app.state.save_runtime_state()
        assert message(bob, CHAT, legacy["message_id"])["media_unread"] is None
        receipt(bob, CHAT, legacy, "invalid_input_payload")
        queued = upload(alice, CHAT, "voice", scheduled_at_ms=(now + 3600) * 1000)
        assert queued["media_unread"] is None
        receipt(bob, CHAT, queued, "unknown_message")
        receipt(alice, CHAT, queued, "unknown_message")
        released = expect(alice, MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST, {
            "conversation_id": CHAT, "message_id": queued["message_id"],
        }, "message_deliver")
        assert released["media_unread"] is True
        assert message(bob, CHAT, queued["message_id"])["media_unread"] is True
        receipt(bob, CHAT, queued)
        round_video = upload(alice, CHAT, "video_note")
        assert message(bob, CHAT, round_video["message_id"])["media_unread"] is True
        expect(bob, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
            "conversation_id": CHAT, "message_ids": [round_video["message_id"]],
            "for_everyone": False, "request_id": "e" * 32,
        }, "message_delete_batch_response")
        receipt(bob, CHAT, round_video, "unknown_message")
        removed = upload(alice, CHAT, "voice")
        expect(alice, MessageType.MESSAGE_DELETE, {
            "conversation_id": CHAT, "message_id": removed["message_id"],
        }, "message_deleted")
        receipt(bob, CHAT, removed, "unknown_message")
        group = expect(alice, MessageType.CONVERSATION_CREATE, {
            "title": "Private listening state", "participant_user_ids": [bob.actor, carol.actor],
        }, "conversation_updated")["conversation_id"]
        group_voice = upload(alice, group, "voice")
        group_id = group_voice["message_id"]
        baseline = sync(carol, group)
        for peer in (alice, bob, second_bob, carol):
            sync(peer, group)
            peer.pending.clear()
        receipt(bob, group, group_voice)
        assert message(bob, group, group_id)["media_unread"] is False
        assert message(second_bob, group, group_id)["media_unread"] is False
        assert message(carol, group, group_id)["media_unread"] is True
        assert message(alice, group, group_id)["media_unread"] is False
        assert not any(item["type"] == UPDATE for peer in (alice, carol) for item in peer.pending)
        private_delta = sync(carol, group, cursors={group: group_id}, versions={group: baseline["version"]})
        assert not any(item["kind"] == "media_read" for item in private_delta.get("changes", []))
        receipt(carol, group, group_voice)
        assert set(stored(app, group, group_id)[MEDIA_READ_USERS]) == {bob.actor, carol.actor}
        concurrent = upload(alice, group, "voice")
        with ThreadPoolExecutor(max_workers=2) as executor:
            results = [executor.submit(receipt, peer, group, concurrent) for peer in (bob, carol)]
            for result in results:
                result.result()
        assert set(stored(app, group, concurrent["message_id"])[MEDIA_READ_USERS]) == {bob.actor, carol.actor}
        app.state.save_runtime_state()
        restored = ServerApplication(clock=lambda: now, **storage)
        assert stored(restored, CHAT, identifier)[MEDIA_READ_USERS] == [bob.actor]
        assert MEDIA_READ_USERS not in stored(restored, CHAT, legacy["message_id"])
        with local_server(restored) as reopened, Peer(reopened) as returning:
            login(returning, "bob", "media-read-reload")
            assert message(returning, CHAT, identifier)["media_unread"] is False
            assert message(returning, group, group_id)["media_unread"] is False
            receipt(returning, group, group_voice)
        expect(carol, MessageType.ACCOUNT_DELETE_REQUEST, {"password": "carol_pw"}, "account_delete_response")
        assert carol.actor not in stored(app, group, group_id)[MEDIA_READ_USERS]
        assert stored(app, group, group_id)[MEDIA_READ_USERS] == [bob.actor]
        restored = ServerApplication(clock=lambda: now, **storage)
        assert stored(restored, group, group_id)[MEDIA_READ_USERS] == [bob.actor]
        assert before_read["conversation_id"] == CHAT
    print(kind + ": media receipts, private/group views, rollback, forward, sync and reload ok")


def main() -> int:
    for kind in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="message-media-read-") as directory:
            verify(kind, Path(directory))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
