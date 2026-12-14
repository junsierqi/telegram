"""Verify explicit private video_note templates through real TCP and durable state."""
from __future__ import annotations

import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_attachment_send_once import send_upload_chunks
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_template_file_uploads import upload_file
from scripts.validate_template_file_uploads import prepare_file, complete_file
from scripts.validate_template_voice import VOICE, complete_voice, prepare_voice, upload_voice
from server.server.app import ServerApplication
from server.server.protocol import MessageType, ServiceError
from server.server.services.document_media import video_note_document_from_mp4
from server.server.services.quick_reply_media import MEDIA_FEATURE


VIDEO_NOTE = (ROOT / "scripts/fixtures/round-video.mp4").read_bytes()
DOCUMENT = {"kind": "video_note", "width": 64, "height": 64, "duration_ms": 1000}


def request(peer: Peer, operation: MessageType, payload: dict, expected: str) -> dict:
    result = peer.request(operation, payload)
    assert result["type"] == expected, (operation, result)
    return result["payload"]


def denied(peer: Peer, operation: MessageType, payload: dict, code: str) -> None:
    result = request(peer, operation, payload, "error")
    assert result["code"] == code, (operation, result)


def prepare_video_note(peer: Peer, mutation: dict, key: str, content: bytes = VIDEO_NOTE,
                  **overrides) -> str:
    payload = {**mutation, "filename": "video-message.mp4", "mime_type": "video/mp4",
               "total_size_bytes": len(content), "request_id": key, **overrides}
    initialized = request(peer, MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST,
                          payload, "attachment_upload_init_response")
    send_upload_chunks(peer, initialized["upload_id"], key, content, initialized["chunk_size"])
    return initialized["upload_id"]


def complete_video_note(peer: Peer, identifier: str, key: str, expected: str = "quick_reply_response") -> dict:
    return request(peer, MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_COMPLETE_REQUEST,
                   {"upload_id": identifier, "request_id": key}, expected)


def upload_video_note(peer: Peer, mutation: dict, key: str, content: bytes = VIDEO_NOTE) -> dict:
    return complete_video_note(peer, prepare_video_note(peer, mutation, key, content), key)


def verify_formats() -> None:
    manifest = json.loads((ROOT / "scripts/fixtures/round-video.json").read_text())
    assert hashlib.sha256(VIDEO_NOTE).hexdigest() == manifest["sha256"]
    assert video_note_document_from_mp4(VIDEO_NOTE) == DOCUMENT
    invalid = [b"", VIDEO_NOTE[:31], VIDEO_NOTE[:-1], VIDEO_NOTE + b"x",
               VIDEO_NOTE + b"x" * (8 * 1024 * 1024 + 1 - len(VIDEO_NOTE))]

    def altered(tag: bytes, relative: int, form: str, value: int) -> bytes:
        content = bytearray(VIDEO_NOTE)
        offset = content.index(tag) + 4 + relative
        struct.pack_into(">" + form, content, offset, value)
        return bytes(content)

    for tag, relative, form, value in (
            (b"mvhd", 12, "I", 0), (b"mvhd", 16, "I", 2000),
            (b"mdhd", 12, "I", 0), (b"mdhd", 16, "I", 0),
            (b"tkhd", 3, "B", 0), (b"tkhd", 76, "I", 128 << 16),
            (b"tkhd", 80, "I", 0), (b"tkhd", 40, "I", 0),
            (b"stts", 8, "I", 5), (b"stts", 12, "I", 0),
            (b"stsz", 8, "I", 0), (b"stsz", 12, "I", 0),
            (b"stsc", 8, "I", 2), (b"stsc", 12, "I", 0),
            (b"stsc", 16, "I", 2), (b"stco", 8, "I", 0),
            (b"ctts", 8, "I", 0), (b"ctts", 12, "I", 0),
            (b"elst", 8, "I", 0), (b"elst", 12, "I", 0),
            (b"elst", 16, "I", 2), (b"url ", 0, "I", 0),
            (b"avcC", 0, "B", 2), (b"avcC", 4, "B", 0),
            (b"mdat", 0, "I", 0), (b"mdat", 4, "B", 128)):
        invalid.append(altered(tag, relative, form, value))
    content = bytearray(VIDEO_NOTE)
    entry = content.index(b"avc1", content.index(b"stsd"))
    content[entry:entry + 4] = b"hev1"
    invalid.append(bytes(content))
    content = bytearray(VIDEO_NOTE)
    entry = content.index(b"avc1", content.index(b"stsd"))
    struct.pack_into(">H", content, entry + 4 + 24, 128)
    invalid.append(bytes(content))
    movie = VIDEO_NOTE.index(b"moov") - 4
    movie_size = struct.unpack_from(">I", VIDEO_NOTE, movie)[0]
    invalid.append(VIDEO_NOTE + VIDEO_NOTE[movie:movie + movie_size])
    invalid.append(VIDEO_NOTE + b"\0\0\0\x08mdat")
    invalid.append(VIDEO_NOTE + b"\0\0\0\x08moof")
    invalid.append(VIDEO_NOTE[:32] + b"\0\0\0\x08free" * 4097 + VIDEO_NOTE[32:])
    for content in invalid:
        try:
            video_note_document_from_mp4(content)
        except ServiceError as error:
            assert str(error.code) == "invalid_attachment_payload"
        else:
            raise AssertionError("Invalid video-note container/sample bytes were accepted")
    print("[ok ] real H264 dimensions/presentation timing and", len(invalid), "bounded MP4 rejections")


def verify_storage(label: str, **storage) -> dict:
    app = ServerApplication(**storage)
    app.state.account_features["u_alice"] = {"premium": True}
    mutation = {"id": "local:30200000-0000-4000-8000-000000000055", "operation": "create",
                "revision": 1, "name": "video_note_template", "text": ""}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        initial_messages = {identifier: len(record.messages) for identifier, record in app.state.conversations.items()}
        initial_attachments = set(app.state.attachments)
        first = complete_video_note(alice, prepare_video_note(alice, mutation, "video_note.create", duration_ms=90000), "video_note.create")
        message, = first["messages"]
        asset = message["video_note"]
        assert set(message) == {"id", "text", "formatting", "video_note"}
        assert asset["document_media"] == DOCUMENT and asset["mime_type"] == "video/mp4"
        assert asset["size_bytes"] == len(VIDEO_NOTE) and asset["sha256"] == hashlib.sha256(VIDEO_NOTE).hexdigest()
        assert first["uploaded_video_note_id"] == asset["id"] and first["revision"] == 2 and not first["replayed"]
        assert {identifier: len(record.messages) for identifier, record in app.state.conversations.items()} == initial_messages
        assert set(app.state.attachments) == initial_attachments
        repeated = upload_video_note(alice, mutation, "video_note.create")
        assert repeated["replayed"] and repeated["messages"] == first["messages"]
        assert len(app.state.account_features["u_alice"][MEDIA_FEATURE]) == 1
        fetched = request(alice, MessageType.ATTACHMENT_FETCH_REQUEST,
                          {"attachment_id": asset["id"]}, "attachment_fetch_response")
        assert base64.b64decode(fetched["content_b64"], validate=True) == VIDEO_NOTE
        denied(bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": asset["id"]}, "unknown_attachment")
        print("[ok ]", label, "video_note intent/derived duration/private bytes/idempotent receipt/no hidden message")

        ordinary = upload_file(alice, {**mutation, "id": mutation["id"].replace("055", "056"),
            "name": "ordinary_mp4"}, "ordinary.mp4", VIDEO_NOTE, "video-message.mp4", "video/mp4")
        assert ordinary["messages"][0]["file"]["document_media"] == {
            "kind": "file", "width": 0, "height": 0, "duration_ms": 0}
        target = {"id": first["id"], "operation": "append", "revision": first["revision"], "text": ""}
        denied(bob, MessageType.QUICK_REPLY_UPDATE_REQUEST,
               {**target, "video_note_id": asset["id"]}, "conversation_permission_denied")
        app.state.account_features["u_bob"] = {"premium": True}
        denied(bob, MessageType.QUICK_REPLY_UPDATE_REQUEST,
               {**target, "video_note_id": asset["id"]}, "quick_reply_not_found")
        own_foreign = request(bob, MessageType.QUICK_REPLY_UPDATE_REQUEST,
            {**mutation, "id": mutation["id"].replace("055", "057"), "name": "bob_own", "text": "Bob own"},
            "quick_reply_response")
        denied(bob, MessageType.QUICK_REPLY_UPDATE_REQUEST,
               {"id": own_foreign["id"], "operation": "append", "revision": own_foreign["revision"],
                "video_note_id": asset["id"]}, "unknown_attachment")
        denied(alice, MessageType.QUICK_REPLY_UPDATE_REQUEST,
               {**target, "video_note_id": ordinary["uploaded_file_id"]}, "unknown_attachment")
        denied(alice, MessageType.QUICK_REPLY_UPDATE_REQUEST,
               {**target, "video_note_id": asset["id"], "file_id": ordinary["uploaded_file_id"]}, "invalid_input_payload")
        voice = upload_voice(alice, {**mutation, "id": mutation["id"].replace("055", "059"),
            "name": "retained_voice"}, "retained.voice", VOICE)
        denied(alice, MessageType.QUICK_REPLY_UPDATE_REQUEST,
               {**target, "video_note_id": voice["uploaded_voice_id"]}, "unknown_attachment")
        denied(alice, MessageType.QUICK_REPLY_UPDATE_REQUEST,
               {**target, "video_note_id": asset["id"], "voice_id": voice["uploaded_voice_id"]}, "invalid_input_payload")
        request(alice, MessageType.QUICK_REPLY_UPDATE_REQUEST,
            {"id": voice["id"], "revision": voice["revision"], "operation": "delete"}, "quick_reply_response")
        denied(alice, MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST,
               {**target, "filename": "x.ogg", "mime_type": "video/webm", "total_size_bytes": len(VIDEO_NOTE),
                "request_id": "invalid.mime"}, "invalid_attachment_payload")
        denied(alice, MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST,
               {**target, "text": "caption", "filename": "x.mp4", "mime_type": "video/mp4",
                "total_size_bytes": len(VIDEO_NOTE), "request_id": "invalid.caption"}, "invalid_input_payload")
        invalid = prepare_video_note(alice, target, "invalid.bytes", VIDEO_NOTE[:-1])
        assert complete_video_note(alice, invalid, "invalid.bytes", "error")["code"] == "invalid_attachment_payload"
        print("[ok ]", label, "ordinary video stays file, foreign/mixed/caption/MIME/corrupt bytes rejected")

        before = deepcopy(app.state.account_features["u_alice"])
        before_blobs = set(Path(storage["attachment_dir"]).glob("*.bin")) if storage.get("attachment_dir") else set()
        pending = prepare_video_note(alice, target, "video_note.rollback")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned video_note save fault")):
            assert complete_video_note(alice, pending, "video_note.rollback", "error")["code"] == "unknown"
        assert app.state.account_features["u_alice"] == before
        if storage.get("attachment_dir"):
            assert set(Path(storage["attachment_dir"]).glob("*.bin")) == before_blobs
        second = upload_video_note(alice, target, "video_note.rollback")
        assert second["revision"] == 3 and len(second["messages"]) == 2
        assert len(app.state.account_features["u_alice"][MEDIA_FEATURE]) == 3
        for operation in (MessageType.QUICK_REPLY_GET_REQUEST, MessageType.ACCOUNT_EXPORT_REQUEST):
            payload = request(alice, operation, {"id": first["id"]} if operation == MessageType.QUICK_REPLY_GET_REQUEST
                              else {}, "quick_reply_response" if operation == MessageType.QUICK_REPLY_GET_REQUEST
                              else "account_export_response")
            assert base64.b64encode(VIDEO_NOTE).decode("ascii") not in json.dumps(payload)
        print("[ok ]", label, "atomic save rollback/retry and metadata-only owner export")

        current = second
        if storage:
            restored = ServerApplication(**storage)
            with local_server(restored) as restored_endpoint, Peer(restored_endpoint) as owner:
                owner.login("alice")
                loaded = request(owner, MessageType.QUICK_REPLY_GET_REQUEST, {"id": first["id"]}, "quick_reply_response")
                assert loaded["messages"] == current["messages"]
            print("[ok ]", label, "fresh service reconstruction retains video_note identity/duration/bytes")
        sent = request(alice, MessageType.QUICK_REPLY_SEND_REQUEST,
            {"conversation_id": "conv_alice_bob", "id": current["id"], "revision": current["revision"],
             "send_key": "30200000000000000000000000000001"}, "quick_reply_send_response")
        assert len(sent["messages"]) == 2
        for delivered in sent["messages"]:
            assert delivered["document_media"] == DOCUMENT
            fetched = request(bob, MessageType.ATTACHMENT_FETCH_REQUEST,
                {"attachment_id": delivered["attachment_id"]}, "attachment_fetch_response")
            assert base64.b64decode(fetched["content_b64"], validate=True) == VIDEO_NOTE
        away = request(alice, MessageType.BUSINESS_AUTOMATION_GET_REQUEST, {"kind": "away"}, "business_automation_response")
        rule = {**away["rule"], "enabled": True, "template_id": current["id"], "all_except": False,
                "include_users": [bob.actor], "offline_only": False, "schedule": "always"}
        request(alice, MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST,
            {"kind": "away", "revision": away["revision"], "rule": rule}, "business_automation_response")
        conversation = app.state.conversations["conv_alice_bob"]
        start = len(conversation.messages)
        request(bob, MessageType.MESSAGE_SEND, {"conversation_id": "conv_alice_bob", "text": "Voice question"}, "message_deliver")
        automatic = conversation.messages[start:]
        assert len(automatic) == 3
        assert all(message["document_media"] == DOCUMENT and message["business_reply"] == "away" for message in automatic[1:])
        print("[ok ]", label, "actual manual and automatic recipient copies preserve video_note semantics")

        request(alice, MessageType.QUICK_REPLY_UPDATE_REQUEST,
            {"id": current["id"], "revision": current["revision"], "operation": "delete"}, "quick_reply_response")
        denied(alice, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": asset["id"]}, "unknown_attachment")
        assert len(app.state.account_features["u_alice"][MEDIA_FEATURE]) == 1
        for delivered in sent["messages"]:
            fetched = request(bob, MessageType.ATTACHMENT_FETCH_REQUEST,
                {"attachment_id": delivered["attachment_id"]}, "attachment_fetch_response")
            assert base64.b64decode(fetched["content_b64"], validate=True) == VIDEO_NOTE
        print("[ok ]", label, "last-reference private cleanup preserves independent recipient copies")
    return {"storage": label, "video_note_document": DOCUMENT, "ordinary_mp4_stays_file": True,
            "rollback": True, "replay": True, "manual_and_automatic": True,
            "private_cleanup": True, "reload": bool(storage)}


def verify_transactions() -> dict:
    app = ServerApplication()
    app.state.account_features["u_alice"] = {"premium": True}
    mutation = {"id": "local:30200000-0000-4000-8000-000000000088", "operation": "create",
                "revision": 1, "name": "video_note_concurrent", "text": ""}
    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as foreign:
        owner.login("alice")
        foreign.login("bob")
        payload = {**mutation, "filename": "video-message.mp4", "mime_type": "video/mp4",
                   "total_size_bytes": len(VIDEO_NOTE), "request_id": "video_note.auth"}
        assert owner.request(MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST, payload,
                             credential="", actor="u_alice")["payload"]["code"] == "invalid_session"
        assert foreign.request(MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST, payload,
                               actor="u_alice")["payload"]["code"] == "session_actor_mismatch"
        denied(foreign, MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST, payload, "conversation_permission_denied")
        assert not app.attachment_uploads.sessions

        def duplicate(_: int) -> dict:
            with Peer(endpoint) as peer:
                peer.login("alice")
                return upload_video_note(peer, mutation, "video_note.concurrent")

        with ThreadPoolExecutor(max_workers=8) as pool:
            results = list(pool.map(duplicate, range(8)))
        assert sum(not result["replayed"] for result in results) == 1
        assert {result["uploaded_video_note_id"] for result in results} == {results[0]["uploaded_video_note_id"]}
        assert len(app.state.account_features["u_alice"][MEDIA_FEATURE]) == 1
        print("[ok ] video_note authenticated actor/Premium admission and eight concurrent exact-once commits")
        ordinary_mutation = {**mutation, "id": mutation["id"].replace("088", "089"), "name": "purpose_file"}
        ordinary_upload = prepare_file(owner, ordinary_mutation, "purpose.file", VIDEO_NOTE, "video-message.mp4", "video/mp4")
        wrong = complete_video_note(owner, ordinary_upload, "purpose.file", "error")
        assert wrong["code"] and ordinary_upload in app.attachment_uploads.sessions
        assert complete_file(owner, ordinary_upload, "purpose.file")["type"] == "quick_reply_response"
        voice_mutation = {**mutation, "id": mutation["id"].replace("088", "090"), "name": "purpose_voice"}
        voice_upload = prepare_voice(owner, voice_mutation, "purpose.voice", VOICE)
        wrong = complete_video_note(owner, voice_upload, "purpose.voice", "error")
        assert wrong["code"] and voice_upload in app.attachment_uploads.sessions
        assert complete_voice(owner, voice_upload, "purpose.voice")["messages"][0]["voice"]
        denied(owner, MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST,
               {**payload, "id": mutation["id"], "revision": 1, "request_id": "video_note.stale", "operation": "append"},
               "quick_reply_conflict")
        request(owner, MessageType.ACCOUNT_DELETE_REQUEST,
                {"password": "alice_pw", "two_fa_code": ""}, "account_delete_response")
        assert "u_alice" not in app.state.account_features
        print("[ok ] video_note/file upload purpose separation, stale revision and actor deletion cleanup")
    return {"concurrent": 8, "exactly_one_commit": True, "authenticated_admission": True,
            "purpose_separation": True, "account_delete": True}


def verify_sdk(binary: Path, evidence: Path | None) -> dict:
    with TemporaryDirectory(prefix="video_note-sdk-") as directory:
        mp4_path = Path(directory) / "video-message.mp4"
        mp4_path.write_bytes(VIDEO_NOTE)
        app = ServerApplication()
        app.state.account_features["u_alice"] = {"premium": True}
        with local_server(app) as endpoint, Peer(endpoint) as owner:
            owner.login("alice")

            def run(mode: str, name: str) -> None:
                result = subprocess.run([str(binary.resolve()), str(endpoint[1]), mode, str(mp4_path)],
                                        capture_output=True, text=True, timeout=30)
                if evidence:
                    (evidence / ("sdk-" + name + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
                assert result.returncode == 0, (name, result.stderr[-1200:])

            run("read", "valid")
            mutation = {"id": "local:30200000-0000-4000-8000-000000000077", "operation": "create",
                        "revision": 1, "name": "sdk_video_note", "text": ""}
            uploaded = upload_video_note(owner, mutation, "sdk.video_note.malformed.fixture")
            source = request(owner, MessageType.QUICK_REPLY_GET_REQUEST, {"id": mutation["id"]}, "quick_reply_response")
            print("[ok ] fresh portable SDK actual upload/retry/reopen/private bytes/delivery/delete")
            variations = []
            for key in ("id", "attachment_id", "filename", "mime_type", "size_bytes", "sha256", "document_media"):
                value = deepcopy(source)
                del value["messages"][0]["video_note"][key]
                variations.append(("missing-" + key, value))
            for key, invalid in (("duration_ms", 0), ("duration_ms", -1), ("duration_ms", True),
                                 ("duration_ms", "1000"), ("duration_ms", 1000.5), ("duration_ms", 60001),
                                 ("kind", "file"), ("width", 1), ("height", 1), ("width", 0), ("height", 0), ("width", 1025)):
                value = deepcopy(source)
                value["messages"][0]["video_note"]["document_media"][key] = invalid
                variations.append((key + "-" + str(invalid), value))
            for key, invalid in (("attachment_id", "foreign"), ("mime_type", "video/webm"),
                                 ("sha256", "x" * 64), ("size_bytes", False), ("size_bytes", -1), ("size_bytes", 8 * 1024 * 1024 + 1)):
                value = deepcopy(source)
                value["messages"][0]["video_note"][key] = invalid
                variations.append(("field-" + key, value))
            for name in ("null-video_note", "array-video_note", "caption", "mixed-file", "duplicate-id", "over-limit", "bad-format"):
                value = deepcopy(source)
                message = value["messages"][0]
                if name == "null-video_note":
                    message["video_note"] = None
                elif name == "array-video_note":
                    message["video_note"] = []
                elif name == "caption":
                    message["text"] = "invalid caption"
                elif name == "mixed-file":
                    message["file"] = deepcopy(message["video_note"])
                    message["file"]["document_media"] = {"kind": "file", "width": 0, "height": 0, "duration_ms": 0}
                elif name == "duplicate-id":
                    value["messages"].append(deepcopy(message))
                elif name == "over-limit":
                    value["messages"] = [dict(deepcopy(message), id=f"video_note-{index}") for index in range(21)]
                else:
                    message["formatting"]["spans"] = "invalid"
                variations.append((name, value))
            dispatch = app.dispatch
            for name, body in variations:
                def malformed(message: dict, **options) -> dict:
                    response = deepcopy(dispatch(message, **options))
                    if message.get("type") == "quick_reply_get_request" and response.get("type") == "quick_reply_response":
                        response["payload"] = body
                    return response

                with patch.object(app, "dispatch", side_effect=malformed):
                    run("invalid", name)
            assert uploaded["uploaded_video_note_id"] in app.state.account_features["u_alice"][MEDIA_FEATURE]
            print("[ok ] fresh portable SDK rejected", len(variations), "malformed video_note replies")
    return {"sdk": str(binary), "real_product_path": True, "malformed": len(variations)}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--sdk", type=Path)
    args = parser.parse_args()
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
    verify_formats()
    proofs = [verify_storage("memory")]
    with TemporaryDirectory(prefix="template-video_note-") as directory:
        root = Path(directory)
        proofs.append(verify_storage("json", state_file=str(root / "state.json"), attachment_dir=str(root / "json-assets")))
        proofs.append(verify_storage("sqlite", db_file=str(root / "state.sqlite"), attachment_dir=str(root / "sqlite-assets")))
    proofs.append(verify_transactions())
    if args.sdk:
        proofs.append(verify_sdk(args.sdk, args.evidence_dir))
    if args.evidence_dir:
        (args.evidence_dir / "proof.json").write_text(json.dumps(proofs, indent=2) + "\n", newline="\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
