"""Verify real Saved group pages, isolated history and navigation in the desktop window."""

from __future__ import annotations

import argparse
import base64
import hashlib
import io
import json
import math
import os
import re
import struct
import subprocess
import sys
import threading
import time
import wave
import zlib
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts import validate_saved_message_groups as scenario
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_sticker_library import DOCUMENT
from scripts.validate_user_avatar import privacy as update_photo_privacy
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType


def contact_photo_png(color: tuple[int, int, int]) -> str:
    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack("!I", len(data)) + kind + data + struct.pack("!I", zlib.crc32(kind + data))

    rows = b"".join(b"\x00" + bytes(color) * 16 for _ in range(16))
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack("!2I5B", 16, 16, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")
    return base64.b64encode(png).decode("ascii")


def verify_desktop(args: argparse.Namespace, endpoint: tuple, manifest_file: Path,
                   evidence: Path, server: ThreadedControlPlaneServer) -> None:
    manifest = json.loads(manifest_file.read_text(encoding="utf-8"))
    notes = next(group for group in manifest["groups"] if group["kind"] == "notes")
    app = server.app
    animation_sources = []
    if args.animation:
        source_group = next(group for group in manifest["groups"] if group["kind"] == "chat"
                            and group["can_open_source"] and len(group["message_ids"]) > 1)
        fixture = (ROOT / "client/src/app_desktop/tests/fixtures/animation_mp4.h").read_text(encoding="utf-8")
        encoded = fixture.split("animation_mp4_base64[] =", 1)[1].split(";", 1)[0]
        gif_bytes = base64.b64decode("".join(re.findall(r'"([A-Za-z0-9+/=]+)"', encoded)), validate=True)
        assert hashlib.sha256(gif_bytes).hexdigest() == "5c3f46935286000998f512e18521f6b2dcfccb0ab15cf6fe4f852f540f778988"
        animation_sources.append({"format": "gif", "filename": "retained-animation.mp4", "mime_type": "video/mp4",
                                  "contents": gif_bytes,
                                  "document": {"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000}})
        for format_name, filename, mime in (("webp", "square.webp", "image/webp"),
                                            ("tgs", "moving_square.tgs", "application/x-tgsticker"),
                                            ("webm", "transparent.webm", "video/webm")):
            document = deepcopy(DOCUMENT)
            document["sticker"]["format"] = format_name
            document["duration_ms"] = 0 if format_name == "webp" else 1000
            animation_sources.append({"format": format_name, "filename": filename, "mime_type": mime,
                "contents": (ROOT / "client/src/animation/tests/fixtures" / filename).read_bytes(),
                "document": document})
        with Peer(endpoint) as bob:
            bob.login("bob")
            for item in animation_sources:
                time.sleep(0.21)
                item["uploaded"] = upload_document(bob, conversation_id=source_group["source_conversation_id"],
                    filename=item["filename"], mime_type=item["mime_type"], contents=item["contents"], document=item["document"])
    audio_attempts = []
    audio_failed_read = threading.Event()
    audio_read_failure_reached = threading.Event()
    audio_fetch_held = threading.Event()
    audio_late_success = threading.Event()
    media_read_attempts = []
    media_read_failed_save = threading.Event()
    media_read_rollback = threading.Event()
    media_read_held = threading.Event()
    if args.audio or args.media_read:
        source_group = next(group for group in manifest["groups"] if group["kind"] == "chat"
                            and group["can_open_source"] and len(group["message_ids"]) > 1)
        pcm = b"".join(int(100 * math.sin(index * math.tau * 220 / 8000)).to_bytes(2, "little", signed=True)
                       for index in range(8000 * 20))
        stream = io.BytesIO()
        with wave.open(stream, "wb") as audio_file:
            audio_file.setnchannels(1)
            audio_file.setsampwidth(2)
            audio_file.setframerate(8000)
            audio_file.writeframes(pcm)
        audio_bytes = stream.getvalue()
        with Peer(endpoint) as bob:
            bob.login("bob")
            if args.media_read:
                source_conversation = source_group["source_conversation_id"]
                attributes = {"kind": "voice", "duration_ms": 20_000}
                audio = upload_document(bob, conversation_id=source_conversation, filename="typed-voice.wav",
                                        mime_type="audio/wav", contents=audio_bytes, document=attributes)
                for index in range(51):
                    time.sleep(0.21)
                    scenario.send(bob, source_conversation, f"Actual older voice history boundary {index}")
                time.sleep(0.21)
                recent_audio = scenario.forward(bob, source_conversation, audio["message_id"], source_conversation)
                time.sleep(0.21)
                additional_audio = scenario.forward(bob, source_conversation, audio["message_id"], source_conversation)
                time.sleep(0.21)
                second_audio = upload_document(bob, conversation_id=source_conversation, filename="second-voice.wav",
                                               mime_type="audio/wav", contents=audio_bytes, document=attributes)
                time.sleep(0.21)
                late_audio = upload_document(bob, conversation_id=source_conversation, filename="late-voice.wav",
                                             mime_type="audio/wav", contents=audio_bytes, document=attributes)
            else:
                audio = scenario.expect(bob, MessageType.MESSAGE_SEND_ATTACHMENT, {
                    "conversation_id": source_group["source_conversation_id"], "filename": "retained-audio.wav",
                    "mime_type": "audio/wav", "size_bytes": len(audio_bytes),
                    "content_b64": base64.b64encode(audio_bytes).decode("ascii"),
                }, "message_deliver")
    contact_attempts = []
    contact_failed_save = threading.Event()
    contact_rollback_verified = threading.Event()
    contact_photo_held = threading.Event()
    contact_photo_returned = threading.Event()
    contact_photo_release = threading.Event()
    contact_photo_state: dict[str, str] = {}
    contact_photo_fetches: list[str] = []

    def publish_photo(name: str, payload: dict) -> None:
        temporary = evidence / ("contact-photo-" + name + ".tmp")
        temporary.write_text(json.dumps(payload), encoding="utf-8")
        temporary.replace(evidence / ("contact-photo-" + name + ".json"))

    def photo_owner() -> Peer:
        peer = Peer(endpoint)
        try:
            response = peer.request(MessageType.LOGIN_REQUEST, {
                "username": "savedcard", "password": "savedcard_fixture_pw",
                "device_id": "saved-card-photo-owner",
            })
            assert response["type"] == "login_response", response
            peer.credential = response["payload"]["session_id"]
            peer.actor = response["payload"]["user_id"]
            return peer
        except Exception:
            peer.close()
            raise

    def upload_photo(owner: Peer, color: tuple[int, int, int]) -> str:
        encoded = contact_photo_png(color)
        response = owner.request(MessageType.AVATAR_UPLOAD_REQUEST, {"content_b64": encoded})
        assert response["type"] == "avatar_upload_response", response
        attachment = response["payload"]["avatar_attachment_id"]
        contact_photo_state[attachment] = encoded
        return attachment

    if args.contacts:
        source_group = next(group for group in manifest["groups"] if group["kind"] == "chat"
                            and group["can_open_source"] and len(group["message_ids"]) > 1)
        target = app.auth_service.register(
            username="savedcard", password="savedcard_fixture_pw", display_name="Saved Contact Person",
            device_id="saved-contact-fixture",
        )["user_id"]
        if args.contact_photos:
            with photo_owner() as owner:
                contact_photo_state["primary"] = upload_photo(owner, (224, 75, 51))
                update_photo_privacy(owner, "everybody")
        with Peer(endpoint) as bob:
            bob.login("bob")
            scenario.expect(bob, MessageType.CONTACT_ADD, {
                "target_user_id": target, "display_name": "Sender Only Alias",
            }, "contact_list_response")
            contact = scenario.expect(bob, MessageType.MESSAGE_SEND_CONTACT, {
                "conversation_id": source_group["source_conversation_id"], "target_user_id": target,
            }, "message_deliver")
        public_card = deepcopy(contact["contact_card"])
        assert public_card["display_name"] == "Saved Contact Person"
        if args.contact_details:
            detail_vcard = (
                "BEGIN:VCARD\r\nVERSION:3.0\r\nTEL:+100000001\r\nTEL;PREF:+100000002\r\n"
                "TEL;HOME:+100000003\r\nTEL;CELL:+100000004\r\nTEL;WORK:+100000005\r\nTEL;OTHER:+100000006\r\n"
                "EMAIL:shared@example.com\r\nADR:;;Main Street;City;;123;Country\r\n"
                "URL:https://example.com:8443/contact?a=b:c\r\nNOTE:<b>literal & text</b>\\nSecond\r\n"
                "BDAY:2000-01-02\r\nORG:Company;Team\r\nFN:Shared Contact\r\n"
                "UID:u_bob\r\nPHOTO;VALUE=uri:https://example.com/not-fetched\r\nEND:VCARD\r\n"
            )
            detail_user_ids = set(app.state.users)
            with Peer(endpoint) as bob:
                bob.login("bob")
                raw_detail = scenario.expect(bob, MessageType.MESSAGE_SEND_CONTACT_ONCE, {
                    "conversation_id": source_group["source_conversation_id"], "request_id": "native-detail-raw",
                    "display_name": "Unregistered Contact", "vcard": detail_vcard,
                }, "message_deliver")
                known_detail = scenario.expect(bob, MessageType.MESSAGE_SEND_CONTACT_ONCE, {
                    "conversation_id": source_group["source_conversation_id"], "request_id": "native-detail-known",
                    "target_user_id": target, "display_name": "Ignored sender alias", "vcard": detail_vcard,
                }, "message_deliver")
            assert raw_detail["contact_card"] == {
                "user_id": "", "display_name": "Unregistered Contact", "username": "", "vcard": detail_vcard,
            }
            assert known_detail["contact_card"] == {**public_card, "vcard": detail_vcard}

    poll_attempts = []
    poll_failed_save = threading.Event()
    poll_rollback_verified = threading.Event()
    if args.polls:
        source_group = next(group for group in manifest["groups"] if group["kind"] == "chat"
                            and group["can_open_source"] and len(group["message_ids"]) > 1)
        with Peer(endpoint) as bob:
            bob.login("bob")
            poll = scenario.expect(bob, MessageType.POLL_CREATE_CONFIGURED_REQUEST, {
                "conversation_id": source_group["source_conversation_id"], "question": "Retained shared poll",
                "options": ["Build", "Test"], "multiple_choice": False, "settings": {},
            }, "poll_updated")
    checklist_attempts = []
    checklist_recipient_attempts = []
    checklist_failed_save = threading.Event()
    if args.checklists:
        source_group = next(group for group in manifest["groups"] if group["kind"] == "chat"
                            and group["can_open_source"] and len(group["message_ids"]) > 1)
        app.state.account_features["u_bob"] = {"premium": True}
        app.state.save_runtime_state()
        with Peer(endpoint) as bob:
            bob.login("bob")
            checklist = scenario.expect(bob, MessageType.CHECKLIST_CREATE_REQUEST, {
                "conversation_id": source_group["source_conversation_id"], "title": "Retained checklist",
                "tasks": ["Build", "Test"], "allow_add": False, "allow_mark": True,
            }, "checklist_updated")
            checklist = scenario.expect(bob, MessageType.CHECKLIST_UPDATE_REQUEST, {
                "conversation_id": source_group["source_conversation_id"], "message_id": checklist["message_id"],
                "revision": 1, "task_id": 1, "done": True,
            }, "checklist_updated")
    # Retain actual send receipts independently so the native model must page past 50.
    with Peer(endpoint) as carol:
        carol.login("carol")
        if args.animation:
            manifest["animation"] = {"group_id": source_group["group_id"],
                "conversation_id": manifest["conversation_id"], "destination": source_group["source_conversation_id"],
                "items": []}
            for item in animation_sources:
                time.sleep(0.21)
                uploaded = item["uploaded"]
                copied = scenario.forward(carol, source_group["source_conversation_id"], uploaded["message_id"],
                                          manifest["conversation_id"])
                assert copied["document_media"] == uploaded["document_media"]
                item["saved_id"] = copied["message_id"]
                source_group["message_ids"].append(copied["message_id"])
                manifest["animation"]["items"].append({"format": item["format"],
                    "message_id": copied["message_id"], "source_id": uploaded["message_id"],
                    "attachment_id": uploaded["attachment_id"]})
        if args.audio or args.media_read:
            copied = scenario.forward(carol, source_group["source_conversation_id"], audio["message_id"],
                                      manifest["conversation_id"])
            assert copied["attachment_id"] == audio["attachment_id"] and copied["mime_type"] == "audio/wav"
            source_group["message_ids"].append(copied["message_id"])
            manifest["media_read" if args.media_read else "audio"] = {
                "group_id": source_group["group_id"], "message_id": copied["message_id"],
                "source_id": audio["message_id"], "attachment_id": audio["attachment_id"],
                "destination": source_group["source_conversation_id"],
            }
            if args.media_read:
                manifest["media_read"].update({
                    "loaded_id": recent_audio["message_id"], "second_id": second_audio["message_id"],
                    "additional_id": additional_audio["message_id"],
                    "second_attachment_id": second_audio["attachment_id"], "late_id": late_audio["message_id"],
                    "late_attachment_id": late_audio["attachment_id"],
                })
        if args.contacts:
            copied = scenario.forward(carol, source_group["source_conversation_id"], contact["message_id"],
                                      manifest["conversation_id"])
            assert copied["contact_card"] == public_card
            source_group["message_ids"].append(copied["message_id"])
            manifest["contact"] = {
                "group_id": source_group["group_id"], "message_id": copied["message_id"],
                "source_id": contact["message_id"], "target_user_id": target,
                "display_name": public_card["display_name"], "sender_private_alias": "Sender Only Alias",
                "destination": source_group["source_conversation_id"],
                "cancel_after_failure": args.contact_cancel_retry,
                "photos": args.contact_photos,
            }
        if args.contact_details:
            detail_copies = []
            for detail in (raw_detail, known_detail):
                copied = scenario.forward(carol, source_group["source_conversation_id"], detail["message_id"],
                                          manifest["conversation_id"])
                assert copied["contact_card"] == detail["contact_card"]
                source_group["message_ids"].append(copied["message_id"])
                detail_copies.append(copied)
            manifest["contact_details"] = {
                "group_id": source_group["group_id"], "destination": source_group["source_conversation_id"],
                "raw_id": detail_copies[0]["message_id"], "known_id": detail_copies[1]["message_id"],
                "raw_source_id": raw_detail["message_id"], "known_source_id": known_detail["message_id"],
                "target_user_id": target, "vcard": detail_vcard,
            }
        if args.polls:
            copied = scenario.forward(carol, source_group["source_conversation_id"], poll["message_id"],
                                      manifest["conversation_id"])
            assert copied["poll"]["revision"] == 1 and copied["poll"]["can_close"] is False
            source_group["message_ids"].append(copied["message_id"])
            manifest["poll"] = {"group_id": source_group["group_id"], "message_id": copied["message_id"],
                                "source_id": poll["message_id"], "conversation_id": manifest["conversation_id"],
                                "destination": source_group["source_conversation_id"]}
        if args.checklists:
            copied = scenario.expect(carol, MessageType.MESSAGE_FORWARD, {
                "source_conversation_id": source_group["source_conversation_id"],
                "source_message_id": checklist["message_id"],
                "target_conversation_id": manifest["conversation_id"], "drop_author": True,
            }, "message_deliver")
            assert copied["checklist"]["revision"] == 1 and len(copied["checklist"]["tasks"]) == 2
            source_group["message_ids"].append(copied["message_id"])
            manifest["checklist"] = {"group_id": source_group["group_id"], "message_id": copied["message_id"],
                                     "source_id": checklist["message_id"], "conversation_id": manifest["conversation_id"],
                                     "destination": source_group["source_conversation_id"]}
            original_checklist = deepcopy(next(
                message["checklist"]
                for message in app.state.conversations[source_group["source_conversation_id"]].messages
                if message["message_id"] == checklist["message_id"]
            ))
        if args.media:
            photos = []
            for index, content in enumerate(['iVBORw0KGgoAAAANSUhEUgAAABAAAAAMCAIAAADkharWAAAAGklEQVR4nGN8qKHMQApgIkk1w6gG4sBwCFYAzXABRHoBrxMAAAAASUVORK5CYII=', 'iVBORw0KGgoAAAANSUhEUgAAABAAAAAMCAIAAADkharWAAAAGklEQVR4nGNUdnvIQApgIkk1w6gG4sBwCFYAEK8BYh0wAzwAAAAASUVORK5CYII=']):
                time.sleep(0.21)
                photo = scenario.expect(carol, MessageType.MESSAGE_SEND_ATTACHMENT, {
                    "conversation_id": manifest["conversation_id"], "filename": f"saved-photo-{index}.png",
                    "mime_type": "image/png", "size_bytes": len(base64.b64decode(content)),
                    "content_b64": content,
                }, "message_deliver")
                photos.append({"message_id": photo["message_id"], "content_b64": content,
                               "attachment_id": photo["attachment_id"], "filename": photo["filename"]})
                notes["message_ids"].append(photo["message_id"])
            manifest["media"] = {"group_id": notes["group_id"], "photos": photos}
            time.sleep(0.21)
            video_bytes = (ROOT / "scripts/fixtures/round-video.mp4").read_bytes()
            video = scenario.expect(carol, MessageType.MESSAGE_SEND_ATTACHMENT, {
                "conversation_id": manifest["conversation_id"], "filename": "saved-video.mp4",
                "mime_type": "video/mp4", "size_bytes": len(video_bytes),
                "content_b64": base64.b64encode(video_bytes).decode(),
            }, "message_deliver")
            notes["message_ids"].append(video["message_id"])
            manifest["media"]["video_id"] = video["message_id"]
        if args.forward_recipients:
            media = scenario.expect(carol, MessageType.MESSAGE_SEND_ATTACHMENT, {
                "conversation_id": manifest["conversation_id"], "caption": "Multi recipient media caption",
                "filename": "recipient.txt", "mime_type": "text/plain", "size_bytes": 1,
                "content_b64": "YQ==",
            }, "message_deliver")
            notes["message_ids"].append(media["message_id"])
        for index in range(55):
            time.sleep(0.21)  # Respect the real 5/s message_send token bucket.
            message = scenario.send(carol, manifest["conversation_id"], f"Saved notes page {index}")
            notes["message_ids"].append(message["message_id"])
    attempts = []
    failed_save = threading.Event()
    dropped = threading.Event()
    targets = notes["message_ids"][:2]
    app = server.app
    own = manifest["conversation_id"]
    originals = [(peer.conversation_id, message["message_id"], message.get("deleted", False), message.get("text", ""))
                 for peer in app.state.conversations.values() if peer.conversation_id != own
                 for message in peer.messages]
    if (args.actions or args.forward or args.forward_recipients or args.media or args.checklists or args.polls or args.contacts
            or args.audio or args.animation or args.media_read):
        # Exercise the service's real bounded-history contract for the ordinary
        # timeline. Grouped history still independently pages its full subset.
        dispatch = app.dispatch

        def bounded_normal_history(message, **options):
            if (message.get("type") == MessageType.CONVERSATION_SYNC
                    and message.get("actor_user_id") == carol.actor
                    and message.get("correlation_id", "").startswith("rpc_")):
                payload = message.get("payload", {})
                limits = payload.get("history_limits", {})
                if args.media_read:
                    limits = {source_group["source_conversation_id"]: 50, **limits}
                    message = {**message, "payload": {**payload, "history_limits": limits}}
                if own not in limits:
                    message = {**message, "payload": {**payload, "history_limits": {**limits, own: 50}}}
            return dispatch(message, **options)

        app.dispatch = bounded_normal_history
    if args.audio:
        fetch_audio = app.chat_service.fetch_attachment
        blob_store = app.chat_service._attachment_store
        blob_get = blob_store.get
        audio_record = app.state.attachments[audio["attachment_id"]]
        assert audio_record.storage_key, "Actual durable audio blob fixture missing"

        def observed_audio_fetch(**options):
            if options["attachment_id"] != audio["attachment_id"] or options["requester_user_id"] != carol.actor:
                return fetch_audio(**options)
            audio_attempts.append(dict(options))
            if not audio_failed_read.is_set():
                audio_failed_read.set()

                def fail_audio_blob(key):
                    if key == audio_record.storage_key:
                        audio_read_failure_reached.set()
                        raise OSError("Owned Saved audio blob read failure")
                    return blob_get(key)

                with patch.object(blob_store, "get", side_effect=fail_audio_blob):
                    return fetch_audio(**options)
            held = (evidence / "saved-audio-hold-next.txt").exists() and not audio_fetch_held.is_set()
            if held:
                audio_fetch_held.set()
                (evidence / "saved-audio-fetch-held.txt").write_text("ready", encoding="utf-8")
                deadline = time.monotonic() + 2
                while not (evidence / "saved-audio-fetch-release.txt").exists():
                    assert time.monotonic() < deadline, "Native client did not retire and release held audio fetch"
                    time.sleep(0.01)
            result = fetch_audio(**options)
            assert base64.b64decode(result.content_b64) == audio_bytes
            if held:
                audio_late_success.set()
            return result

        app.chat_service.fetch_attachment = observed_audio_fetch
    if args.media_read:
        mark_media_read = app.chat_service.mark_message_media_read
        config = manifest["media_read"]

        def media_message(identifier):
            return next(row for row in app.state.conversations[config["destination"]].messages
                        if row["message_id"] == identifier)

        def wait_native_release(name):
            deadline = time.monotonic() + 2
            while not (evidence / name).exists():
                assert time.monotonic() < deadline, "Native media receipt coordination exceeded RPC budget"
                time.sleep(0.01)

        def observed_media_read(**options):
            if (options["conversation_id"] != config["destination"]
                    or options["reader_user_id"] != carol.actor):
                return mark_media_read(**options)
            identifier = options["message_id"]
            with app.chat_service.message_mutation():
                conversation = app.state.conversations[config["destination"]]
                before_markers = dict(conversation.read_markers)
                before_readers = list(media_message(identifier)["media_read_user_ids"])
                before_version, before_changes = conversation.change_seq, deepcopy(conversation.changes)
                if identifier == config["additional_id"]:
                    assert carol.actor in media_message(config["loaded_id"])["media_read_user_ids"], \
                        "Additional read was sent before the first reference recovered"
                if identifier == config["loaded_id"] and not media_read_failed_save.is_set():
                    media_read_failed_save.set()
                    try:
                        with patch.object(app.state, "save_runtime_state", side_effect=OSError("Declared media receipt writer failure")):
                            mark_media_read(**options)
                    except ValueError:
                        assert media_message(identifier)["media_read_user_ids"] == before_readers
                        assert conversation.change_seq == before_version and conversation.changes == before_changes
                        assert conversation.read_markers == before_markers
                        media_read_rollback.set()
                        temporary = evidence / "media-read-failed.tmp"
                        temporary.write_text(json.dumps({"message_id": identifier, "rollback": True}), encoding="utf-8")
                        temporary.replace(evidence / "media-read-failed.json")
                        media_read_attempts.append({**options, "ok": False, "rollback": True})
                        wait_native_release("media-read-failure-observed.txt")
                        raise
                    raise AssertionError("Declared media receipt writer did not fail")
                result = mark_media_read(**options)
                assert conversation.read_markers == before_markers
                media_read_attempts.append({**options, "ok": True, "dialog_unchanged": True})
            if identifier == config["late_id"] and not media_read_held.is_set():
                media_read_held.set()
                (evidence / "media-read-held.txt").write_text("committed", encoding="utf-8")
                wait_native_release("media-read-late-release.txt")
            return result

        app.chat_service.mark_message_media_read = observed_media_read
    if args.contacts:
        add_contact = app.contacts_service.add

        def observed_contact_add(**options):
            if options["owner_user_id"] != carol.actor or options["target_user_id"] != target:
                return add_contact(**options)
            contact_attempts.append(deepcopy(options))
            if not contact_failed_save.is_set():
                contact_failed_save.set()
                try:
                    with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned Saved contact write failure")):
                        return add_contact(**options)
                except Exception:
                    assert target not in app.state.contacts.get(carol.actor, [])
                    assert target not in app.state.contact_aliases.get(carol.actor, {})
                    contact_rollback_verified.set()
                    raise
            return add_contact(**options)

        app.contacts_service.add = observed_contact_add
        if args.contact_photos:
            fetch_photo = app.chat_service.fetch_attachment

            def observed_photo_fetch(**options):
                result = fetch_photo(**options)
                if options["requester_user_id"] != carol.actor or options["attachment_id"] not in contact_photo_state:
                    return result
                assert result.content_b64 == contact_photo_state[result.attachment_id]
                contact_photo_fetches.append(result.attachment_id)
                if result.attachment_id == contact_photo_state.get("late") and not contact_photo_held.is_set():
                    contact_photo_held.set()
                    publish_photo("held", {"actual_authorized_bytes": True})
                    assert contact_photo_release.wait(2), "Owned photo hold exceeded the original RPC budget"
                    contact_photo_returned.set()
                return result

            app.chat_service.fetch_attachment = observed_photo_fetch
    if args.polls:
        vote_poll = app.polls_service.vote

        def observed_poll_vote(**options):
            if (options["conversation_id"] != own or options["message_id"] != manifest["poll"]["message_id"]
                    or options["voter_user_id"] != carol.actor):
                return vote_poll(**options)
            poll_attempts.append(list(options["option_indices"]))
            if not poll_failed_save.is_set():
                poll_failed_save.set()
                try:
                    with patch.object(app.state, "_write_runtime_state", side_effect=OSError("Owned Saved poll write failure")):
                        return vote_poll(**options)
                except Exception:
                    data = next(message["poll"] for message in app.state.conversations[own].messages
                                if message["message_id"] == options["message_id"])
                    assert data["revision"] == 1 and not data["votes"]
                    poll_rollback_verified.set()
                    raise
            return vote_poll(**options)

        app.polls_service.vote = observed_poll_vote
    if args.checklists:
        update_checklist = app.chat_service.checklist

        def observed_checklist(conversation_id, message_id, actor, **options):
            if (actor == carol.actor and options.get("mutate")
                    and (conversation_id != own or message_id != manifest["checklist"]["message_id"])):
                checklist_recipient_attempts.append({"conversation_id": conversation_id, "message_id": message_id})
            if (conversation_id != own or message_id != manifest["checklist"]["message_id"]
                    or actor != carol.actor or not options.get("mutate")):
                return update_checklist(conversation_id, message_id, actor, **options)
            checklist_attempts.append(dict(options))
            if not checklist_failed_save.is_set():
                checklist_failed_save.set()
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned Saved checklist update failure")):
                    return update_checklist(conversation_id, message_id, actor, **options)
            return update_checklist(conversation_id, message_id, actor, **options)

        app.chat_service.checklist = observed_checklist
    if args.media:
        source_group = next(group for group in manifest["groups"] if group["kind"] == "chat"
                            and group["can_open_source"] and len(group["message_ids"]) > 1)
        own_messages = {message["message_id"]: message for message in app.state.conversations[own].messages}
        document = next(own_messages[identifier] for identifier in source_group["message_ids"]
                        if own_messages[identifier].get("attachment_id"))
        manifest["media"].update({"document_group": source_group["group_id"],
                                  "destination": source_group["source_conversation_id"],
                                  "document_id": document["message_id"],
                                  "document_attachment": document["attachment_id"],
                                  "document_filename": app.state.attachments[document["attachment_id"]].filename})
        (evidence / "expected-photo.png").write_bytes(base64.b64decode(manifest["media"]["photos"][0]["content_b64"]))
    if args.actions:
        source_group = next(group for group in manifest["groups"] if group["kind"] == "chat"
                            and group["can_open_source"] and len(group["message_ids"]) > 1)
        owned_messages = {message["message_id"]: message for message in app.state.conversations[own].messages}
        forward_target = next(identifier for identifier in source_group["message_ids"]
                              if not owned_messages[identifier].get("attachment_id"))
        manifest["actions"] = {"group_id": notes["group_id"], "targets": targets,
                               "forward_group_id": source_group["group_id"], "forward_target": forward_target,
                               "remote_target": notes["message_ids"][2]}
        delete = app.chat_service.delete_messages

        def observed_delete(**options):
            selected = set(options["message_ids"])
            if selected != set(targets) and selected != {forward_target}:
                return delete(**options)
            attempts.append({"ids": list(options["message_ids"]), "request_id": options["request_id"],
                             "conversation_id": options["conversation_id"], "for_everyone": options["for_everyone"]})
            if not failed_save.is_set():
                failed_save.set()
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned Saved batch write failure")):
                    return delete(**options)
            return delete(**options)

        app.chat_service.delete_messages = observed_delete
        original_handler = server.RequestHandlerClass

        class Stream:
            def __init__(self, stream):
                self.stream = stream

            def write(self, frame):
                envelope = json.loads(frame)
                body = envelope.get("payload", {})
                if (not dropped.is_set() and envelope.get("type") == "message_delete_batch_response"
                        and set(body.get("deleted_message_ids", [])) == set(targets)):
                    dropped.set()
                    return len(frame)
                return self.stream.write(frame)

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class Handler(original_handler):
            def setup(self):
                super().setup()
                self.wfile = Stream(self.wfile)

        server.RequestHandlerClass = Handler
    forward_attempts = []
    if args.forward:
        source_group = next(group for group in manifest["groups"] if group["kind"] == "chat"
                            and group["can_open_source"])
        hidden_group = next(group for group in manifest["groups"] if group["kind"] == "hidden_author")
        own_messages = {message["message_id"]: message for message in app.state.conversations[own].messages}
        deleted_target = notes["message_ids"][3]
        destination = source_group["source_conversation_id"]
        manifest["forward"] = {"group_id": notes["group_id"], "targets": targets,
                               "conversation_id": own, "destination": destination,
                               "other_group_id": hidden_group["group_id"],
                               "deleted_target": deleted_target, "deleted_text": own_messages[deleted_target]["text"]}
        old_destination_ids = {message["message_id"] for message in app.state.conversations[destination].messages}
        forward = app.chat_service.forward_message_once

        def observe_forward(**options):
            if options["source_conversation_id"] == own and options["actor_user_id"] == carol.actor:
                forward_attempts.append(dict(options))
            return forward(**options)

        app.chat_service.forward_message_once = observe_forward
    if args.forward_options:
        media_target = next(identifier for identifier in source_group["message_ids"]
                            if own_messages[identifier].get("attachment_id"))
        with Peer(endpoint) as editor:
            editor.login("carol")
            scenario.expect(editor, MessageType.MESSAGE_EDIT_FORMATTED, {
                "conversation_id": own, "message_id": media_target, "text": "Saved media caption",
                "formatting": {"spans": [{"offset": 0, "length": 5, "tags": "bold"}], "blocks": []},
            }, "message_edited")
        manifest["forward_options"] = {
            "destination": destination, "notes_group_id": notes["group_id"], "note_target": targets[0],
            "media_group_id": source_group["group_id"], "media_target": media_target,
            "attachment_id": own_messages[media_target]["attachment_id"],
        }
        base = server.RequestHandlerClass

        class ForwardStream:
            def __init__(self, stream):
                self.stream = stream

            def write(self, frame):
                envelope = json.loads(frame)
                payload = envelope.get("payload", {})
                if (not dropped.is_set() and envelope.get("type") == "message_deliver"
                        and payload.get("drop_author") is True
                        and payload.get("source_message_id") == targets[0]):
                    dropped.set()
                    (evidence / "forward-options-dropped.json").write_text(json.dumps({
                        "message_id": payload["message_id"], "request_id": payload["request_id"],
                    }), encoding="utf-8")
                    return len(frame)
                return self.stream.write(frame)

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class ForwardHandler(base):
            def setup(self):
                super().setup()
                self.wfile = ForwardStream(self.wfile)

        server.RequestHandlerClass = ForwardHandler
    comment_attempts = []
    comment_save_failures = set()
    comment_drops = {text: threading.Event() for text in (
        "Saved recipient comment", "Forward comment retried from outbox",
    )}
    if args.forward_comments:
        manifest["forward"]["comment_recovery"] = True
        send_once = app.chat_service.send_message_once
        tracked_comments = {*comment_drops, "Forward comment removed from outbox"}

        def observe_comment(**options):
            text = options["text"]
            if (options["conversation_id"] != destination or options["sender_user_id"] != carol.actor
                    or text not in tracked_comments):
                return send_once(**options)
            comment_attempts.append(dict(options))
            if text in ("Saved recipient comment", "Forward comment removed from outbox") and text not in comment_save_failures:
                comment_save_failures.add(text)
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned comment durable write failure")):
                    return send_once(**options)
            return send_once(**options)

        app.chat_service.send_message_once = observe_comment
        base = server.RequestHandlerClass

        class CommentStream:
            def __init__(self, stream):
                self.stream = stream

            def write(self, frame):
                envelope = json.loads(frame)
                payload = envelope.get("payload", {})
                text = payload.get("text", "")
                event = comment_drops.get(text)
                if (event is not None and not event.is_set() and envelope.get("type") == "message_deliver"
                        and envelope.get("correlation_id", "").startswith("rpc_") and payload.get("request_id")):
                    event.set()
                    filename = "forward-comment-dropped.json" if text == "Saved recipient comment" else "forward-comment-outbox-dropped.json"
                    (evidence / filename).write_text(json.dumps({
                        "message_id": payload["message_id"], "request_id": payload["request_id"],
                    }), encoding="utf-8")
                    return len(frame)
                return self.stream.write(frame)

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class CommentHandler(base):
            def setup(self):
                super().setup()
                self.wfile = CommentStream(self.wfile)

        server.RequestHandlerClass = CommentHandler
    recipient_attempts = []
    recipient_comments = []
    recipient_transport = []
    recipient_save_failure = threading.Event()
    recipient_policy_withdrawn = threading.Event()
    recipient_dropped = []
    if args.forward_recipients:
        source_group = next(group for group in manifest["groups"]
                            if group["kind"] == "chat" and group["can_open_source"])
        with Peer(endpoint) as writer:
            writer.login("carol")
            extra = scenario.open_chat(writer, "u_alice")["conversation_id"]
            recipients = [own, source_group["source_conversation_id"], extra]
            assert len(set(recipients)) == 3
            for destination in recipients:
                scenario.expect(writer, MessageType.DRAFT_SAVE_REQUEST, {
                    "conversation_id": destination, "text": "Independent recipient draft " + destination,
                }, "draft_save_response")
        manifest["forward_recipients"] = {
            "group_id": notes["group_id"], "targets": targets, "recipients": recipients,
            "unsupported": args.forward_recipients_unsupported,
        }
        recipient_dispatch = app.dispatch

        def observe_recipient_transport(message, **options):
            payload = message.get("payload", {})
            if (message.get("actor_user_id") == carol.actor
                    and ((message.get("type") == MessageType.MESSAGE_FORWARD
                          and payload.get("source_conversation_id") == own)
                         or (message.get("type") in (MessageType.MESSAGE_SEND, MessageType.MESSAGE_SEND_FORMATTED)
                             and payload.get("text") == "Native multi-recipient comment"))):
                recipient_transport.append({"type": str(message["type"]),
                    "destination": payload.get("target_conversation_id", payload.get("conversation_id")),
                    "request_id": payload.get("request_id")})
            response = recipient_dispatch(message, **options)
            if message.get("type") == scenario.HISTORY:
                with (evidence / "forward-recipient-history.jsonl").open("a", encoding="utf-8") as output:
                    output.write(json.dumps({"type": response.get("type"),
                        "payload": response.get("payload")}, ensure_ascii=False) + "\n")
            return response

        app.dispatch = observe_recipient_transport
        if args.forward_recipients_unsupported:
            feature_dispatch = app.dispatch

            def withdrawn_draft_policy(message, **options):
                response = feature_dispatch(message, **options)
                if (message.get("type") == MessageType.ACCOUNT_FEATURES_GET_REQUEST
                        and message.get("actor_user_id") == carol.actor
                        and response.get("type") == "account_features_response"):
                    # Declared capability-withdrawal fixture; domain writes remain real.
                    response["payload"]["text_send_clear_draft_supported"] = False
                    recipient_policy_withdrawn.set()
                return response

            app.dispatch = withdrawn_draft_policy
        original_ids = {destination: {row["message_id"] for row in app.state.conversations[destination].messages}
                        for destination in recipients}
        recipient_drafts = {destination: deepcopy(app.state.drafts[(carol.actor, destination)])
                            for destination in recipients if destination != own}
        forward_once = app.chat_service.forward_message_once

        def observe_recipient_forward(**options):
            if options["source_conversation_id"] != own or options["actor_user_id"] != carol.actor:
                return forward_once(**options)
            recipient_attempts.append(dict(options))
            if (options["target_conversation_id"] == recipients[2]
                    and options["source_message_id"] == targets[-1]
                    and not recipient_save_failure.is_set()):
                recipient_save_failure.set()
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned recipient save failure")):
                    return forward_once(**options)
            return forward_once(**options)

        app.chat_service.forward_message_once = observe_recipient_forward
        text_once = app.chat_service.send_message_once

        def observe_recipient_comment(**options):
            if options["sender_user_id"] == carol.actor and options["text"] == "Native multi-recipient comment":
                recipient_comments.append(dict(options))
            return text_once(**options)

        app.chat_service.send_message_once = observe_recipient_comment
        recipient_media = next(
            row for row in app.state.conversations[own].messages if row["message_id"] == targets[-1])
        def drop_recipient_reply(frame):
            matches = (frame.get("type") == "message_deliver"
                       and frame.get("correlation_id", "").startswith("rpc_")
                       and frame.get("payload", {}).get("conversation_id") == recipients[1]
                       and frame.get("payload", {}).get("attachment_id") == recipient_media["attachment_id"])
            if matches:
                (evidence / "forward-recipient-ack-reached.txt").touch()
            return matches

        recipient_dropped = drop_first_reply(server, drop_recipient_reply, "message_id")

    (evidence / "saved-groups-input.json").write_text(
        json.dumps(manifest, ensure_ascii=False), encoding="utf-8"
    )
    preferences = evidence / "Telegram-like"
    preferences.mkdir(exist_ok=False)
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic")
        + "\n" + ("[downloads]\nask_path=true\n" if args.media else ""),
        encoding="utf-8",
    )
    environment = dict(os.environ)
    environment["PATH"] = str(args.qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
    environment["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM"] = args.platform
    environment["QT_FORCE_STDERR_LOGGING"] = "1"
    environment["QT_SCALE_FACTOR"] = "1"
    environment.pop("QT_SCREEN_SCALE_FACTORS", None)
    command = [
        str(args.binary.resolve()), "--ui-saved-groups-smoke", "--host", str(endpoint[0]),
        "--port", str(endpoint[1]), "--user", "carol", "--password", "carol_pw",
        "--device", "saved-groups-desktop", "--conversation", manifest["conversation_id"],
        "--cache-file", "", "--smoke-save-dir", str(evidence),
    ]
    stopped = threading.Event()
    failures = []

    def change_contact_photos() -> None:
        try:
            deadline = time.monotonic() + 120
            with photo_owner() as owner:
                for stage in ("hide", "public", "primary", "hold", "retire",
                              "sidebar-hide", "sidebar-show", "sidebar-finished"):
                    ready = evidence / ("contact-photo-" + stage + ".json")
                    while not ready.exists() and not stopped.wait(0.025):
                        assert time.monotonic() < deadline, "Native contact photo stage was not requested"
                    if stopped.is_set():
                        return
                    conversations_before = set(app.state.conversations)
                    direct = [peer for peer in app.state.conversations.values()
                              if target in peer.participant_user_ids and carol.actor in peer.participant_user_ids]
                    if stage.startswith("sidebar-"):
                        assert len(direct) == 1, "Sidebar workflow lost the actual user-created chat"
                    else:
                        assert not direct, "Photo rendering implicitly created a chat"
                    if stage == "hide":
                        update_photo_privacy(owner, "nobody")
                    elif stage == "public":
                        encoded = contact_photo_png((40, 164, 107))
                        public = update_photo_privacy(owner, "nobody", public=encoded)["public_avatar_attachment_id"]
                        contact_photo_state[public] = encoded
                        contact_photo_state["public"] = public
                    elif stage == "primary":
                        contact_photo_state["changed"] = upload_photo(owner, (46, 116, 216))
                        update_photo_privacy(owner, "everybody")
                    elif stage == "hold":
                        contact_photo_state["late"] = upload_photo(owner, (240, 161, 45))
                    elif stage == "retire":
                        assert contact_photo_held.is_set(), "No old authorized photo response was held"
                        contact_photo_state["final"] = upload_photo(owner, (46, 116, 216))
                        contact_photo_release.set()
                    elif stage == "sidebar-hide":
                        hidden = update_photo_privacy(owner, "nobody", public="")
                        assert hidden["public_avatar_attachment_id"] == ""
                    elif stage == "sidebar-show":
                        update_photo_privacy(owner, "everybody")
                    assert set(app.state.conversations) == conversations_before
                    receipt = {"no_implicit_chat": True}
                    if stage != "sidebar-finished":
                        receipt["actual_service_change"] = True
                    publish_photo(stage + "-ack", receipt)
        except (AssertionError, OSError, ValueError) as error:
            failures.append(type(error).__name__ + ": " + str(error))
        finally:
            contact_photo_release.set()

    def send_live_note() -> None:
        try:
            ready = evidence / "saved-live-refresh-ready.txt"
            deadline = time.monotonic() + 120
            while not ready.exists() and not stopped.wait(0.025):
                if time.monotonic() >= deadline:
                    raise AssertionError("Actual desktop never requested the live Saved mutation")
            if stopped.is_set():
                return
            with Peer(endpoint) as writer:
                writer.login("carol")
                message = scenario.send(writer, manifest["conversation_id"], "Live note while browsing older Saved history")
            temporary = evidence / "saved-live-refresh-receipt.tmp"
            temporary.write_text(json.dumps(message), encoding="utf-8")
            temporary.replace(evidence / "saved-live-refresh-receipt.json")
            if args.actions:
                ready = evidence / "saved-actions-remote-ready.txt"
                while not ready.exists() and not stopped.wait(0.025):
                    if time.monotonic() >= deadline:
                        raise AssertionError("Actual desktop never requested the older remote deletion")
                if stopped.is_set():
                    return
                with Peer(endpoint) as writer:
                    writer.login("carol")
                    remote_target = manifest["actions"]["remote_target"]
                    scenario.expect(writer, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                        "conversation_id": own, "message_ids": [remote_target],
                        "for_everyone": True, "request_id": "5" * 32,
                    }, "message_delete_batch_response")
                temporary = evidence / "saved-actions-remote-receipt.tmp"
                temporary.write_text(json.dumps({"message_id": remote_target}), encoding="utf-8")
                temporary.replace(evidence / "saved-actions-remote-receipt.json")
            if args.forward:
                ready = evidence / "saved-forward-delete-ready.txt"
                while not ready.exists() and not stopped.wait(0.025):
                    if time.monotonic() >= deadline:
                        raise AssertionError("Desktop did not request the real deleted forward source")
                if stopped.is_set():
                    return
                with Peer(endpoint) as writer:
                    writer.login("carol")
                    scenario.expect(writer, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                        "conversation_id": own, "message_ids": [deleted_target],
                        "for_everyone": True, "request_id": "6" * 32,
                    }, "message_delete_batch_response")
                temporary = evidence / "saved-forward-delete-receipt.tmp"
                temporary.write_text(json.dumps({"message_id": deleted_target}), encoding="utf-8")
                temporary.replace(evidence / "saved-forward-delete-receipt.json")
            if args.animation:
                ready = evidence / "saved-animation-delete-ready.txt"
                while not ready.exists() and not stopped.wait(0.025):
                    if time.monotonic() >= deadline:
                        raise AssertionError("Desktop did not request actual Saved animation deletion")
                if stopped.is_set():
                    return
                with Peer(endpoint) as writer:
                    writer.login("carol")
                    deleted = scenario.expect(writer, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                        "conversation_id": own, "message_ids": [manifest["animation"]["items"][0]["message_id"]],
                        "for_everyone": True, "request_id": "8" * 32,
                    }, "message_delete_batch_response")
                (evidence / "saved-animation-delete-receipt.json").write_text(json.dumps(deleted), encoding="utf-8")
            if args.audio:
                ready = evidence / "saved-audio-delete-ready.txt"
                while not ready.exists() and not stopped.wait(0.025):
                    if time.monotonic() >= deadline:
                        raise AssertionError("Desktop did not request actual Saved audio deletion")
                if stopped.is_set():
                    return
                with Peer(endpoint) as writer:
                    writer.login("carol")
                    deleted = scenario.expect(writer, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                        "conversation_id": own, "message_ids": [manifest["audio"]["message_id"]],
                        "for_everyone": True, "request_id": "7" * 32,
                    }, "message_delete_batch_response")
                (evidence / "saved-audio-delete-receipt.json").write_text(json.dumps(deleted), encoding="utf-8")
            if args.media_read:
                ready = evidence / "media-read-second-ready.txt"
                while not ready.exists() and not stopped.wait(0.025):
                    if time.monotonic() >= deadline:
                        raise AssertionError("Desktop did not request real second-device media read")
                if stopped.is_set():
                    return
                config = manifest["media_read"]
                with Peer(endpoint) as writer:
                    writer.login("carol")
                    scenario.expect(writer, MessageType.MESSAGE_MEDIA_READ, {
                        "conversation_id": config["destination"], "message_id": config["second_id"],
                        "attachment_id": config["second_attachment_id"],
                    }, "message_media_read_update")
            if args.polls:
                ready = evidence / "saved-poll-close-ready.txt"
                while not ready.exists() and not stopped.wait(0.025):
                    if time.monotonic() >= deadline:
                        raise AssertionError("Desktop did not request actual canonical poll close")
                if stopped.is_set():
                    return
                with Peer(endpoint) as writer:
                    writer.login("bob")
                    scenario.expect(writer, MessageType.POLL_CLOSE_REQUEST, {
                        "conversation_id": manifest["poll"]["destination"],
                        "message_id": manifest["poll"]["source_id"],
                    }, "poll_updated")
        except (AssertionError, OSError, ValueError) as error:
            failures.append(type(error).__name__ + ": " + str(error))

    writer_thread = threading.Thread(target=send_live_note, name="owned-saved-live-writer")
    writer_thread.start()
    photo_thread = None
    if args.contact_photos:
        photo_thread = threading.Thread(target=change_contact_photos, name="owned-contact-photo-writer")
        photo_thread.start()
    try:
        result = subprocess.run(
            command, cwd=ROOT, env=environment, capture_output=True, text=True,
            encoding="utf-8", errors="replace", timeout=120, check=False,
        )
    except subprocess.TimeoutExpired as error:
        output = "".join(
            part.decode("utf-8", errors="replace") if isinstance(part, bytes) else part or ""
            for part in (error.stdout, error.stderr)
        )
        (evidence / "desktop-timeout.log").write_text(output, encoding="utf-8")
        raise
    finally:
        stopped.set()
        contact_photo_release.set()
        writer_thread.join(6)
        if photo_thread:
            photo_thread.join(6)
            assert not photo_thread.is_alive(), "Owned contact photo writer did not finish"
        (evidence / "live-writer-errors.json").write_text(json.dumps(failures), encoding="utf-8")
        if args.media_read:
            (evidence / "media-read-attempts.json").write_text(json.dumps({
                "attempts": media_read_attempts, "failed_save": media_read_failed_save.is_set(),
                "rollback_verified": media_read_rollback.is_set(), "committed_reply_held": media_read_held.is_set(),
            }, indent=2), encoding="utf-8")
        assert not writer_thread.is_alive(), "Owned Saved writer did not finish"
        if args.audio:
            (evidence / "saved-audio-attempts.json").write_text(json.dumps({
                "attempts": audio_attempts, "declared_read_failure": audio_failed_read.is_set(),
                "actual_blob_failure_reached": audio_read_failure_reached.is_set(),
                "actual_fetch_held": audio_fetch_held.is_set(), "successful_late_read": audio_late_success.is_set(),
            }, indent=2) + "\n", encoding="utf-8")
    (evidence / "desktop.log").write_text(result.stdout + result.stderr, encoding="utf-8")
    if args.media_read:
        (evidence / "media-read-attempts.json").write_text(json.dumps({
            "attempts": media_read_attempts, "failed_save": media_read_failed_save.is_set(),
            "rollback_verified": media_read_rollback.is_set(), "committed_reply_held": media_read_held.is_set(),
        }, indent=2), encoding="utf-8")
    if args.forward_recipients:
        (evidence / "forward-recipients-attempts.json").write_text(json.dumps({
            "forwards": recipient_attempts, "comments": recipient_comments,
            "transport": recipient_transport,
            "dropped": recipient_dropped, "failed_save": recipient_save_failure.is_set(),
        }, indent=2), encoding="utf-8")
    if args.actions:
        (evidence / "saved-actions-attempts.json").write_text(json.dumps({
            "attempts": attempts, "failed_save": failed_save.is_set(), "dropped_committed_reply": dropped.is_set(),
            "deleted_targets": [message["message_id"] for message in app.state.conversations[own].messages
                                if message["message_id"] in targets and message.get("deleted")],
            "ordinary_history_window": 50,
        }, indent=2) + "\n", encoding="utf-8")
    if args.checklists:
        (evidence / "saved-checklist-attempts.json").write_text(json.dumps({
            "attempts": checklist_attempts, "failed_save": checklist_failed_save.is_set(),
        }, indent=2) + "\n", encoding="utf-8")
    if args.forward_comments:
        (evidence / "forward-comment-attempts.json").write_text(json.dumps({
            "requests": comment_attempts, "failed_saves": sorted(comment_save_failures),
            "dropped": {text: event.is_set() for text, event in comment_drops.items()},
            "direct_harness_cache_disabled": True,
        }, indent=2) + "\n", encoding="utf-8")
    assert not failures, failures
    assert result.returncode == 0, (result.stdout + result.stderr)[-6000:]
    if args.actions:
        assert failed_save.is_set() and dropped.is_set(), "Saved durable failure/lost reply were not exercised"
        assert len(attempts) == 4 and all(set(attempt["ids"]) == set(targets)
                                       and attempt["conversation_id"] == own for attempt in attempts[:3]), attempts
        assert attempts[3]["ids"] == [forward_target] and attempts[3]["conversation_id"] == own
        assert len({attempt["request_id"] for attempt in attempts[:3]}) == 1
        assert attempts[3]["request_id"] != attempts[0]["request_id"]
        assert all(attempt["for_everyone"] for attempt in attempts)
        after = [(peer.conversation_id, message["message_id"], message.get("deleted", False), message.get("text", ""))
                 for peer in app.state.conversations.values() if peer.conversation_id != own
                 for message in peer.messages]
        assert after == originals, "Saved subset deletion changed original chats"
        storage = {"state_file" if args.storage == "json" else "db_file":
                   str(evidence / ("state.json" if args.storage == "json" else "state.sqlite3"))}
        restored = ServerApplication(**storage)
        deleted = {message["message_id"] for message in restored.state.conversations[own].messages
                   if message.get("deleted")}
        assert set(targets) | {forward_target} <= deleted, "Saved batch deletion was not durable"
        assert manifest["actions"]["remote_target"] in deleted
        proof = json.loads((evidence / "saved-actions-verification.json").read_text())
        assert proof["older_subset_absent_normal_store"] and proof["native_copy_cancel_delete"]
        (evidence / "saved-actions-service.json").write_text(json.dumps({
            "attempts": attempts, "failed_save": True, "dropped_committed_reply": True,
            "source_originals_unchanged": True, "durable_reload": True,
        }, indent=2) + "\n", encoding="utf-8")
    if args.forward_recipients_unsupported:
        assert not recipient_attempts and not recipient_comments and not recipient_dropped and not recipient_transport
        assert recipient_policy_withdrawn.is_set(), "Declared capability withdrawal was not observed"
        assert not recipient_save_failure.is_set()
        for destination in recipients:
            unexpected = [row for row in app.state.conversations[destination].messages
                          if row["message_id"] not in original_ids[destination]
                          and row["text"] != "Live note while browsing older Saved history"]
            assert not unexpected, "Unsupported preservation produced a real message"
        assert all(json.loads((evidence / "forward-recipients-unsupported.json").read_text()).values())
        (evidence / "forward-recipients-service.json").write_text(json.dumps({
            "declared_capability_withdrawal": True, "no_forward_or_comment_transport": True,
        }), encoding="utf-8")
    if args.forward_recipients and not args.forward_recipients_unsupported:
        assert recipient_save_failure.is_set() and len(recipient_dropped) == 1
        assert len(recipient_attempts) == 8, recipient_attempts
        assert len(recipient_comments) == 3, recipient_comments
        assert all(row["clear_draft"] is False for row in recipient_comments)
        assert len({row["request_id"] for row in recipient_comments}) == 3
        for destination in recipients:
            for identifier in targets:
                attempts_for_item = [row for row in recipient_attempts
                                     if row["target_conversation_id"] == destination
                                     and row["source_message_id"] == identifier]
                count = 2 if destination in recipients[1:] and identifier == targets[-1] else 1
                assert len(attempts_for_item) == count
                assert len({row["request_id"] for row in attempts_for_item}) == 1
                assert all(row["drop_author"] is True for row in attempts_for_item)
                assert all(row["drop_media_captions"] is True for row in attempts_for_item)
        storage = {"state_file" if args.storage == "json" else "db_file":
                   str(evidence / ("state.json" if args.storage == "json" else "state.sqlite3"))}
        restored = ServerApplication(**storage)
        for destination in recipients:
            delivered = [row for row in restored.state.conversations[destination].messages
                         if row["message_id"] not in original_ids[destination]]
            # The existing live-note fixture legitimately adds one separate source message.
            delivered = [row for row in delivered if row["text"] != "Live note while browsing older Saved history"]
            assert len(delivered) == 3, (destination, delivered)
            assert delivered[0]["text"] == "Native multi-recipient comment"
            assert delivered[0]["formatting"]["spans"] == [{"offset": 0, "length": 6, "tags": "**"}]
            assert delivered[2]["attachment_id"] == recipient_media["attachment_id"]
            assert delivered[2]["text"] == "" and not delivered[2].get("formatting")
            assert not any(row.get(name) for row in delivered[1:] for name in ("forwarded_from_conversation_id", "forwarded_from_message_id", "forwarded_from_sender_user_id", "forwarded_from_name"))
            assert all(restored.state.message_send_receipts[(carol.actor, row["send_request_id"])].message_id
                       == row["message_id"] for row in delivered)
            if destination != own:
                assert restored.state.drafts[(carol.actor, destination)] == recipient_drafts[destination]
        assert restored.state.drafts[(carol.actor, own)].text == "Keep the multi-recipient source draft"
        assert all(json.loads((evidence / "forward-recipients-native.json").read_text()).values())
        (evidence / "forward-recipients-service.json").write_text(json.dumps({
            "actual_recipients": 3, "actual_messages_each": 3, "same_retry_keys": True,
            "no_duplicate_comments_or_messages": True, "independent_drafts_preserved": True,
            "durable_reload": True, "declared_ack_loss": True, "declared_save_failure": True,
        }, indent=2), encoding="utf-8")
    if args.forward:
        assert len(forward_attempts) == (5 if args.forward_comments else 7 if args.forward_options else 3), forward_attempts
        if args.forward_comments:
            assert [row["source_message_id"] for row in forward_attempts] == [*targets, *targets, deleted_target]
        else:
            assert [row["source_message_id"] for row in forward_attempts[:3]] == [*targets, deleted_target]
        assert all(row["source_conversation_id"] == own and row["target_conversation_id"] == destination
                   for row in forward_attempts)
        after_originals = {(peer.conversation_id, message["message_id"]):
                           (message.get("deleted", False), message.get("text", ""))
                           for peer in app.state.conversations.values() if peer.conversation_id != own
                           for message in peer.messages}
        assert all(after_originals[(peer, identifier)] == (removed, text)
                   for peer, identifier, removed, text in originals), "Forwarding changed original chat rows"
        storage = {"state_file" if args.storage == "json" else "db_file":
                   str(evidence / ("state.json" if args.storage == "json" else "state.sqlite3"))}
        restored = ServerApplication(**storage)
        delivered = [message for message in restored.state.conversations[destination].messages
                     if message["message_id"] not in old_destination_ids]
        assert len(delivered) == (6 if args.forward_options or args.forward_comments else 3), delivered
        assert delivered[0]["text"] == "Saved recipient comment"
        assert [message.get("forwarded_from_message_id") for message in delivered[1:3]] == targets
        assert all(message.get("forwarded_from_conversation_id") == own for message in delivered[1:3])
        assert [message["text"] for message in delivered[1:3]] == [own_messages[identifier]["text"] for identifier in targets]
        assert next(message for message in restored.state.conversations[own].messages
                    if message["message_id"] == deleted_target)["deleted"]
        assert all(json.loads((evidence / "saved-forward-verification.json").read_text()).values())
        if args.forward_options:
            extra = forward_attempts[3:]
            assert [row["source_message_id"] for row in extra] == [targets[0]] * 3 + [media_target]
            assert all(row["drop_author"] is True for row in extra)
            assert [row["drop_media_captions"] for row in extra] == [False, False, False, True]
            assert extra[0]["request_id"] == extra[1]["request_id"] != extra[2]["request_id"]
            assert dropped.is_set()
            drop = json.loads((evidence / "forward-options-dropped.json").read_text())
            assert delivered[3]["message_id"] == drop["message_id"]
            assert delivered[4]["message_id"] != drop["message_id"]
            assert all(not message.get(name) for message in delivered[3:] for name in (
                "forwarded_from_conversation_id", "forwarded_from_message_id",
                "forwarded_from_sender_user_id", "forwarded_from_name",
            ))
            assert [message["text"] for message in delivered[3:5]] == [own_messages[targets[0]]["text"]] * 2
            assert delivered[5]["attachment_id"] == own_messages[media_target]["attachment_id"]
            assert not delivered[5]["text"] and not delivered[5].get("formatting")
            assert next(message for message in restored.state.conversations[own].messages
                        if message["message_id"] == media_target)["text"] == "Saved media caption"
            assert all(json.loads((evidence / "forward-options-native.json").read_text()).values())
            (evidence / "forward-options-service.json").write_text(json.dumps({
                "requests": extra, "durable_option_copies": 3, "same_key_no_duplicate": True,
                "intentional_repeat_new_copy": True, "caption_removed_media_retained": True,
                "source_unchanged": True, "durable_reload": True,
            }, indent=2) + "\n", encoding="utf-8")
        if args.forward_comments:
            assert delivered[0]["formatting"] == {
                "spans": [{"offset": 0, "length": 5, "tags": "**"}], "blocks": [],
            }
            expected_counts = {"Saved recipient comment": 3, "Forward comment retried from outbox": 2,
                               "Forward comment removed from outbox": 1}
            keys = []
            for text, count in expected_counts.items():
                requests = [entry for entry in comment_attempts if entry["text"] == text]
                assert len(requests) == count, requests
                assert len({entry["request_id"] for entry in requests}) == 1
                assert all(entry["request_id"] and entry["conversation_id"] == destination
                           and entry["sender_user_id"] == carol.actor for entry in requests)
                assert all(entry == requests[0] for entry in requests)
                keys.append(requests[0]["request_id"])
            assert len(set(keys)) == 3 and all(event.is_set() for event in comment_drops.values())
            assert comment_save_failures == {"Saved recipient comment", "Forward comment removed from outbox"}
            assert delivered[3]["text"] == "Forward comment retried from outbox"
            assert [message.get("forwarded_from_message_id") for message in delivered[4:]] == targets
            assert all(message.get("forwarded_from_conversation_id") == own for message in delivered[4:])
            assert not any(message["text"] in ("Forward comment removed from outbox", "Newer recipient input",
                                              "Newer outbox recipient input") for message in delivered)
            assert all(json.loads((evidence / "forward-comment-recovery.json").read_text()).values())
            assert all(json.loads((evidence / "forward-comment-outbox.json").read_text()).values())
            (evidence / "forward-comment-service.json").write_text(json.dumps({
                "requests": comment_attempts, "durable_comments": 2, "durable_forward_copies": 4,
                "same_key_recovery": True, "native_outbox_retry_without_parent_resend": True,
                "removed_comment_not_resent": True, "newer_input_not_sent": True,
                "source_originals_unchanged": True, "durable_server_reload": True,
                "direct_harness_cache_disabled": True,
            }, indent=2) + "\n", encoding="utf-8")
        (evidence / "saved-forward-service.json").write_text(json.dumps({
            "requests": forward_attempts, "durable_deliveries": len(delivered), "deleted_source_not_delivered": True,
            "source_originals_unchanged": True, "durable_reload": True,
        }, indent=2) + "\n", encoding="utf-8")
    if args.animation:
        assert all(json.loads((evidence / "saved-animation-native.json").read_text()).values())
        hashes = json.loads((evidence / "saved-animation-frame-hashes.json").read_text())
        assert set(hashes) == {"gif", "webp", "tgs", "webm"}
        assert all(len(set(values)) >= (1 if name == "webp" else 2) for name, values in hashes.items())
        assert all(re.fullmatch("[0-9a-f]{64}", value) for values in hashes.values() for value in values)
        config = manifest["animation"]
        sources = app.state.conversations[config["destination"]].messages
        saved = app.state.conversations[own].messages
        for position, item in enumerate(animation_sources):
            uploaded = item["uploaded"]
            source = next(row for row in sources if row["message_id"] == uploaded["message_id"])
            copied = next(row for row in saved if row["message_id"] == item["saved_id"])
            assert not source.get("deleted") and bool(copied.get("deleted")) == (position == 0)
            recipients = [row for row in sources if row.get("attachment_id") == uploaded["attachment_id"]
                          and row["sender_user_id"] == carol.actor]
            assert len(recipients) == (1 if position in (0, 2) else 0)
            assert not any(row.get("deleted") for row in recipients)
        storage = {"state_file" if args.storage == "json" else "db_file":
                   str(evidence / ("state.json" if args.storage == "json" else "state.sqlite3")),
                   "attachment_dir": str(evidence / "attachments")}
        reloaded = ServerApplication(**storage)

        def check_animation_service(reader):
            page = scenario.expect(reader, MessageType.CONVERSATION_SYNC, {
                "history_limits": {own: 1000, config["destination"]: 1000},
            }, MessageType.CONVERSATION_SYNC)
            peers = {row["conversation_id"]: row for row in page["conversations"]}
            for position, item in enumerate(animation_sources):
                expected = item["uploaded"]["document_media"]
                source = next(row for row in peers[config["destination"]]["messages"]
                              if row["message_id"] == item["uploaded"]["message_id"])
                assert source["document_media"] == expected
                if position:
                    copied = next(row for row in peers[own]["messages"] if row["message_id"] == item["saved_id"])
                    assert copied["document_media"] == expected
                for recipient in peers[config["destination"]]["messages"]:
                    if (recipient.get("attachment_id") == item["uploaded"]["attachment_id"]
                            and recipient["sender_user_id"] == carol.actor):
                        assert recipient["document_media"] == expected
                fetched = scenario.expect(reader, MessageType.ATTACHMENT_FETCH_REQUEST,
                    {"attachment_id": item["uploaded"]["attachment_id"]}, "attachment_fetch_response")
                assert base64.b64decode(fetched["content_b64"]) == item["contents"]
                assert fetched["mime_type"] == item["mime_type"] and fetched["size_bytes"] == len(item["contents"])

        with Peer(endpoint) as reader, Peer(endpoint) as unauthorized:
            reader.login("carol")
            unauthorized.login("alice")
            check_animation_service(reader)
            for item in animation_sources:
                scenario.denied(unauthorized, MessageType.ATTACHMENT_FETCH_REQUEST,
                                {"attachment_id": item["uploaded"]["attachment_id"]}, "attachment_access_denied")
        with local_server(reloaded) as restarted, Peer(restarted) as reader:
            reader.login("carol")
            check_animation_service(reader)
        for state in (app.state, reloaded.state):
            for position, item in enumerate(animation_sources):
                uploaded = item["uploaded"]
                source = next(row for row in state.conversations[config["destination"]].messages
                              if row["message_id"] == uploaded["message_id"])
                copied = next(row for row in state.conversations[own].messages if row["message_id"] == item["saved_id"])
                assert not source.get("deleted") and source["attachment_id"] == uploaded["attachment_id"]
                assert bool(copied.get("deleted")) == (position == 0)
                if position:
                    assert copied["attachment_id"] == uploaded["attachment_id"]
                recipients = [row for row in state.conversations[config["destination"]].messages
                              if row.get("attachment_id") == uploaded["attachment_id"] and row["sender_user_id"] == carol.actor]
                assert len(recipients) == (1 if position in (0, 2) else 0)
        (evidence / "saved-animation-service.json").write_text(json.dumps({
            "typed_original_saved_recipient_preserved": True, "exact_bytes_and_metadata": True,
            "unauthorized_fetch_denied": True, "actual_saved_deletion": True, "durable_reload": True,
            "ordinary_history_window": 50,
            "formats": {item["format"]: hashlib.sha256(item["contents"]).hexdigest() for item in animation_sources},
        }, indent=2) + "\n", encoding="utf-8")
    if args.media_read:
        config = manifest["media_read"]
        assert media_read_failed_save.is_set() and media_read_rollback.is_set() and media_read_held.is_set()
        assert all(json.loads((evidence / "media-read-native.json").read_text()).values())
        assert any(not item["ok"] and item["message_id"] == config["loaded_id"] for item in media_read_attempts)
        assert any(item["ok"] and item["message_id"] == config["loaded_id"] for item in media_read_attempts)
        assert all(item["message_id"] != config["source_id"] for item in media_read_attempts)
        storage = {"state_file" if args.storage == "json" else "db_file":
                   str(evidence / ("state.json" if args.storage == "json" else "state.sqlite3")),
                   "attachment_dir": str(evidence / "attachments")}
        restored = ServerApplication(**storage)
        for service in (app, restored):
            source = service.state.conversations[config["destination"]]
            by_id = {item["message_id"]: item for item in source.messages}
            assert by_id[config["source_id"]]["media_read_user_ids"] == []
            for identifier in (config["loaded_id"], config["additional_id"], config["second_id"], config["late_id"]):
                assert by_id[identifier]["media_read_user_ids"] == [carol.actor]
            copied = next(item for item in service.state.conversations[own].messages
                          if item["message_id"] == config["message_id"])
            assert copied["media_read_user_ids"] == []
            fetched = service.chat_service.fetch_attachment(attachment_id=config["attachment_id"], requester_user_id=carol.actor)
            assert base64.b64decode(fetched.content_b64) == audio_bytes
            try:
                service.chat_service.fetch_attachment(attachment_id=config["attachment_id"], requester_user_id="u_alice")
            except ValueError:
                pass
            else:
                raise AssertionError("Saved voice leaked to unrelated account")
        (evidence / "media-read-service.json").write_text(json.dumps({
            "durable_current_and_reloaded": True, "loaded_original_only": True, "saved_copy_independent": True,
            "typed_wav_bytes": True, "unrelated_access_denied": True,
        }), encoding="utf-8")
    if args.audio:
        assert all(json.loads((evidence / "saved-audio-native.json").read_text()).values())
        assert audio_read_failure_reached.is_set() and audio_fetch_held.is_set() and audio_late_success.is_set()
        assert len(audio_attempts) >= 5
        config = manifest["audio"]
        copied = next(row for row in app.state.conversations[own].messages if row["message_id"] == config["message_id"])
        assert copied.get("deleted")
        source = next(row for row in app.state.conversations[config["destination"]].messages
                      if row["message_id"] == config["source_id"])
        recipients = [row for row in app.state.conversations[config["destination"]].messages
                      if row.get("attachment_id") == config["attachment_id"] and row["sender_user_id"] == carol.actor]
        assert len(recipients) == 1 and not source.get("deleted") and not recipients[0].get("deleted")
        storage = {"state_file" if args.storage == "json" else "db_file":
                   str(evidence / ("state.json" if args.storage == "json" else "state.sqlite3"))}
        storage["attachment_dir"] = str(evidence / "attachments")
        reloaded = ServerApplication(**storage)
        for service in (app, reloaded):
            fetched = service.chat_service.fetch_attachment(attachment_id=config["attachment_id"], requester_user_id=carol.actor)
            assert base64.b64decode(fetched.content_b64) == audio_bytes
            assert fetched.mime_type == "audio/wav" and fetched.size_bytes == len(audio_bytes)
            assert next(row for row in service.state.conversations[own].messages
                        if row["message_id"] == copied["message_id"]).get("deleted")
            for row in (source, recipients[0]):
                durable = next(item for item in service.state.conversations[config["destination"]].messages
                               if item["message_id"] == row["message_id"])
                assert durable["attachment_id"] == config["attachment_id"]
                assert service.state.attachments[durable["attachment_id"]].mime_type == "audio/wav"
        with Peer(endpoint) as unauthorized:
            unauthorized.login("alice")
            scenario.denied(unauthorized, MessageType.ATTACHMENT_FETCH_REQUEST,
                            {"attachment_id": config["attachment_id"]}, "attachment_access_denied")
        (evidence / "saved-audio-service.json").write_text(json.dumps({
            "actual_blob_io_failure": True, "successful_held_fetch": True, "native_recipient_delivery": True,
            "actual_saved_deletion": True, "original_and_recipient_retained": True, "exact_audio_bytes": True,
            "unauthorized_fetch_denied": True, "durable_reload": True, "ordinary_history_window": 50,
            "audio_sha256": hashlib.sha256(audio_bytes).hexdigest(),
        }, indent=2) + "\n", encoding="utf-8")
    if args.contact_details:
        proof = json.loads((evidence / "contact-details-native.json").read_text())
        assert all(proof.values())
        details = manifest["contact_details"]
        received = [row for row in app.state.conversations[details["destination"]].messages
                    if row.get("contact_card", {}).get("user_id") == ""
                    and row.get("contact_card", {}).get("vcard") == detail_vcard
                    and row["sender_user_id"] == carol.actor]
        assert len(received) == 1, "Actual raw UI forward did not produce one recipient snapshot"
        assert received[0]["contact_card"] == raw_detail["contact_card"]
        assert set(app.state.users) == detail_user_ids, "Raw details unexpectedly registered an account"
        restored = ServerApplication(**{
            "state_file" if args.storage == "json" else "db_file":
                str(evidence / ("state.json" if args.storage == "json" else "state.sqlite3")),
        })
        for state in (app.state, restored.state):
            for room, message in ((own, details["raw_id"]), (own, details["known_id"]),
                                  (details["destination"], received[0]["message_id"])):
                body = next(row for row in state.conversations[room].messages if row["message_id"] == message)
                assert body["contact_card"]["vcard"] == detail_vcard
        (evidence / "contact-details-service.json").write_text(json.dumps({
            "actual_sender_snapshots": True, "raw_ui_forward_once": True,
            "exact_durable_details": True, "no_implicit_account": True,
        }, indent=2) + "\n", encoding="utf-8")
    if args.contacts:
        (evidence / "saved-contact-attempts.json").write_text(json.dumps({
            "attempts": contact_attempts, "failed_save": contact_failed_save.is_set(),
            "rollback_verified": contact_rollback_verified.is_set(),
        }, indent=2) + "\n", encoding="utf-8")
        assert contact_failed_save.is_set() and contact_rollback_verified.is_set()
        assert len(contact_attempts) == 2 and contact_attempts[0] == contact_attempts[1]
        assert all(json.loads((evidence / "saved-contact-native.json").read_text()).values())
        config = manifest["contact"]
        source = next(row for row in app.state.conversations[config["destination"]].messages
                      if row["message_id"] == config["source_id"])
        copied = next(row for row in app.state.conversations[own].messages if row["message_id"] == config["message_id"])
        recipients = [row for row in app.state.conversations[config["destination"]].messages
                      if row.get("contact_card", {}).get("user_id") == target and row["sender_user_id"] == carol.actor]
        assert len(recipients) == 1
        assert source["contact_card"] == copied["contact_card"] == recipients[0]["contact_card"] == public_card
        direct = [peer for peer in app.state.conversations.values()
                  if peer.peer_kind == "user" and set(peer.participant_user_ids) == {carol.actor, target}]
        assert len(direct) == 1
        sent = [row for row in direct[0].messages if row.get("text") == "Message from retained contact card"]
        assert len(sent) == 1 and sent[0]["sender_user_id"] == carol.actor
        storage = {"state_file" if args.storage == "json" else "db_file":
                   str(evidence / ("state.json" if args.storage == "json" else "state.sqlite3"))}
        reloaded = ServerApplication(**storage)
        for state in (app.state, reloaded.state):
            assert target in state.contacts[carol.actor]
            assert state.contact_aliases[carol.actor][target] == "Saved Card Alias"
            assert state.contact_aliases["u_bob"][target] == "Sender Only Alias"
            assert any(row["message_id"] == sent[0]["message_id"] for row in state.conversations[direct[0].conversation_id].messages)
            for conversation, message in ((own, copied), (config["destination"], source), (config["destination"], recipients[0])):
                assert next(row for row in state.conversations[conversation].messages
                            if row["message_id"] == message["message_id"])["contact_card"] == public_card
        (evidence / "saved-contact-service.json").write_text(json.dumps({
            "failed_save_rolled_back": True, "private_aliases_isolated": True, "actual_direct_message": True,
            "public_card_preserved": True, "durable_reload": True, "ordinary_history_window": 50,
        }, indent=2) + "\n", encoding="utf-8")
        if args.contact_photos:
            assert contact_photo_held.is_set() and contact_photo_returned.is_set() and contact_photo_state.get("final")
            assert contact_photo_state["late"] in contact_photo_fetches
            assert contact_photo_state["final"] in contact_photo_fetches
            assert all(json.loads((evidence / "saved-contact-photos-native.json").read_text()).values())
            native_photos = json.loads((evidence / "saved-contact-photos-native.json").read_text())
            assert native_photos["sidebar_photo_without_card"] and native_photos["sidebar_privacy_refresh"]
            assert native_photos["sidebar_row_identity_preserved"] and native_photos["sidebar_selection_scroll_preserved"]
            for state in (app.state, reloaded.state):
                assert state.users[target].avatar_attachment_id == contact_photo_state["final"]
            with photo_owner() as owner, Peer(endpoint) as reader:
                reader.login("carol")
                metadata = scenario.expect(reader, MessageType.USER_AVATAR_GET_REQUEST, {
                    "user_id": target,
                }, "user_avatar_response")
                assert metadata["avatar_attachment_id"] == contact_photo_state["final"]
                content = scenario.expect(reader, MessageType.ATTACHMENT_FETCH_REQUEST, {
                    "attachment_id": metadata["avatar_attachment_id"],
                }, "attachment_fetch_response")
                assert content["content_b64"] == contact_photo_state[contact_photo_state["final"]]
            (evidence / "saved-contact-photos-service.json").write_text(json.dumps({
                "no_implicit_chat_before_action": True, "actual_privacy_and_public_fallback": True,
                "authorized_old_reply_held": True, "old_authorized_read_returned": True,
                "actual_changed_image_bytes": True,
                "current_blob_and_reload": True, "public_contact_body_unchanged": True,
                "sidebar_privacy_changed_without_chat_creation": True,
            }, indent=2) + "\n", encoding="utf-8")
    if args.polls:
        config = manifest["poll"]
        assert poll_failed_save.is_set() and poll_rollback_verified.is_set() and poll_attempts == [[1], [1]]
        copied = next(message for message in app.state.conversations[own].messages
                      if message["message_id"] == config["message_id"])
        source = next(message for message in app.state.conversations[config["destination"]].messages
                      if message["message_id"] == config["source_id"])
        copies = [message for message in app.state.conversations[config["destination"]].messages
                  if message.get("poll_id") == copied["poll_id"] and message["sender_user_id"] == carol.actor]
        assert len(copies) == 1 and source["poll"] is copied["poll"] is copies[0]["poll"]
        assert copied["poll"]["votes"] == {carol.actor: [1]}
        assert copied["poll"]["revision"] == 3 and copied["poll"]["closed"]
        storage = {"state_file" if args.storage == "json" else "db_file":
                   str(evidence / ("state.json" if args.storage == "json" else "state.sqlite3"))}
        reloaded = ServerApplication(**storage)
        for conversation, message in ((own, copied), (config["destination"], source), (config["destination"], copies[0])):
            assert next(row for row in reloaded.state.conversations[conversation].messages
                        if row["message_id"] == message["message_id"])["poll"] == copied["poll"]
        (evidence / "saved-poll-attempts.json").write_text(json.dumps({
            "attempts": poll_attempts, "failed_save": True, "rollback_verified": True,
        }, indent=2) + "\n", encoding="utf-8")
        (evidence / "saved-poll-service.json").write_text(json.dumps({
            "failed_save_rolled_back": True, "shared_vote_and_close": True, "native_recipient_copy": True,
            "one_canonical_record": True, "durable_reload": True, "ordinary_history_window": 50,
        }, indent=2) + "\n", encoding="utf-8")
    if args.checklists:
        config = manifest["checklist"]
        assert checklist_failed_save.is_set() and len(checklist_attempts) == 3, checklist_attempts
        assert checklist_attempts[0] == checklist_attempts[1]
        assert not checklist_recipient_attempts, checklist_recipient_attempts
        copied = next(message for message in app.state.conversations[own].messages
                      if message["message_id"] == config["message_id"])
        assert copied["checklist"]["revision"] == 3 and len(copied["checklist"]["tasks"]) == 3
        assert copied["checklist"]["tasks"][0]["done_by"] == "u_bob"
        assert copied["checklist"]["tasks"][1]["done_by"] == carol.actor
        assert copied["checklist"]["tasks"][2]["text"] == "Saved only task"
        source = next(message for message in app.state.conversations[config["destination"]].messages
                      if message["message_id"] == config["source_id"])
        assert source["checklist"] == original_checklist
        copies = [message for message in app.state.conversations[config["destination"]].messages
                  if message.get("checklist") and message["message_id"] != config["source_id"]]
        assert len(copies) == 1 and copies[0]["checklist"]["revision"] == 1
        assert len(copies[0]["checklist"]["tasks"]) == 3
        assert copies[0]["checklist"]["tasks"] == copied["checklist"]["tasks"]
        assert copies[0].get("forwarded_from_sender_user_id") or copies[0].get("forwarded_from_name")
        storage = {"state_file" if args.storage == "json" else "db_file":
                   str(evidence / ("state.json" if args.storage == "json" else "state.sqlite3"))}
        reloaded = ServerApplication(**storage)
        for conversation, message in ((own, copied), (config["destination"], source), (config["destination"], copies[0])):
            assert next(row for row in reloaded.state.conversations[conversation].messages
                        if row["message_id"] == message["message_id"])["checklist"] == message["checklist"]
        (evidence / "saved-checklist-service.json").write_text(json.dumps({
            "failed_save_rolled_back": True, "saved_mark_and_add": True, "native_recipient_copy": True,
            "independent_task_state": True, "source_original_unchanged": True, "durable_reload": True,
            "attributed_recipient_read_only": True, "no_recipient_mutation_requests": True,
            "ordinary_history_window": 50,
        }, indent=2) + "\n", encoding="utf-8")
    if args.media:
        photos = manifest["media"]["photos"]
        assert (evidence / "saved-media-photo.png").read_bytes() == base64.b64decode(photos[0]["content_b64"])
        assert (evidence / "saved-media-document.txt").read_bytes() == b"a"
        own_messages = app.state.conversations[own].messages
        deleted = next(message for message in own_messages if message["message_id"] == photos[0]["message_id"])
        assert deleted.get("deleted"), "Viewer delete did not reach durable Saved data"
        destination = manifest["media"]["destination"]
        copies = [message for message in app.state.conversations[destination].messages
                  if message.get("attachment_id") == photos[0]["attachment_id"]]
        assert len(copies) == 1 and copies[0]["sender_user_id"] == carol.actor
        after_originals = {(peer.conversation_id, message["message_id"]):
                           (message.get("deleted", False), message.get("text", ""))
                           for peer in app.state.conversations.values() for message in peer.messages}
        assert all(after_originals[(peer, identifier)] == (deleted, text)
                   for peer, identifier, deleted, text in originals)
        reloaded = ServerApplication(**({"state_file": str(evidence / "state.json")} if args.storage == "json"
                                        else {"db_file": str(evidence / "state.sqlite3")}))
        assert next(message for message in reloaded.state.conversations[own].messages
                    if message["message_id"] == photos[0]["message_id"]).get("deleted")
        assert any(message["message_id"] == copies[0]["message_id"]
                   for message in reloaded.state.conversations[destination].messages)
        (evidence / "saved-media-service.json").write_text(json.dumps({
            "exact_photo_bytes": True, "exact_document_bytes": True, "durable_saved_delete": True,
            "actual_forwarded_photo": True, "source_originals_unchanged": True,
            "durable_reload": True, "ordinary_history_window": 50,
            "boundary": "Real native viewer and attachment service; source scope, not full inline playback acceptance.",
        }, indent=2) + "\n", encoding="utf-8")
    version = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout + result.stderr)
    assert version and version.groups() == (args.expected_qt_version, args.expected_qt_version)
    assert "Actual native Saved groups list/bubbles/paging/back/source/sync isolation/context passed" in result.stdout
    frames = sorted(path.name for path in evidence.glob("*.png"))
    assert all(name in frames for name in (
        "saved-groups-info.png", "saved-group-hidden_author.png", "saved-group-live-range.png",
    ))
    (evidence / "native-verification.json").write_text(json.dumps({
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "theme": args.theme, "platform": args.platform, "storage": args.storage,
        "groups": len(manifest["groups"]), "notes_messages": len(notes["message_ids"]),
        "live_note_message_id": json.loads((evidence / "saved-live-refresh-receipt.json").read_text())["message_id"],
        "live_refresh_range_and_viewport": True,
        "frames": frames, "return_code": result.returncode,
        "boundary": "Actual Qt window and real Python TCP service; independently retained message IDs. Read/navigation baseline and only explicitly enabled action/forward cases; remaining Saved functionality and full-page acceptance stay open.",
    }, indent=2) + "\n", encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--animation", action="store_true")
    parser.add_argument("--audio", action="store_true")
    parser.add_argument("--media-read", action="store_true")
    parser.add_argument("--contacts", action="store_true")
    parser.add_argument("--contact-cancel-retry", action="store_true")
    parser.add_argument("--contact-photos", action="store_true")
    parser.add_argument("--contact-details", action="store_true")
    parser.add_argument("--polls", action="store_true")
    parser.add_argument("--checklists", action="store_true")
    parser.add_argument("--media", action="store_true")
    parser.add_argument("--actions", action="store_true")
    parser.add_argument("--forward", action="store_true")
    parser.add_argument("--forward-recipients", action="store_true")
    parser.add_argument("--forward-recipients-unsupported", action="store_true")
    parser.add_argument("--forward-options", action="store_true")
    parser.add_argument("--forward-comments", action="store_true")
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--platform", choices=("windows", "offscreen"), default="windows")
    parser.add_argument("--storage", choices=("json", "sqlite"), default="sqlite")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    assert not args.contact_cancel_retry or args.contacts, "Contact cancel/retry requires --contacts"
    assert not args.contact_photos or args.contacts, "Contact photos require --contacts"
    assert not args.contact_details or args.contacts, "Contact details require --contacts"
    assert not (args.contact_details and args.contact_photos), "Contact detail and photo fixtures have separate scopes"
    assert not (args.media_read and (args.animation or args.audio or args.contacts or args.polls or args.checklists
                                   or args.media or args.actions or args.forward or args.forward_options or args.forward_comments))
    assert not (args.animation and (args.audio or args.contacts or args.polls or args.checklists or args.media or args.actions
                                   or args.forward or args.forward_options or args.forward_comments))
    assert not (args.audio and (args.contacts or args.polls or args.checklists or args.media or args.actions
                               or args.forward or args.forward_options or args.forward_comments))
    assert not (args.contacts and (args.polls or args.checklists or args.media or args.actions
                                  or args.forward or args.forward_options or args.forward_comments))
    assert not (args.media and (args.actions or args.forward or args.forward_options or args.forward_comments))
    assert not (args.polls and (args.checklists or args.media or args.actions or args.forward or args.forward_options or args.forward_comments))
    assert not (args.checklists and (args.media or args.actions or args.forward or args.forward_options or args.forward_comments))
    args.forward_recipients = args.forward_recipients or args.forward_recipients_unsupported
    assert not (args.forward_recipients and any((args.forward, args.forward_options, args.forward_comments,
        args.actions, args.animation, args.audio, args.contacts, args.media_read, args.media, args.polls, args.checklists))), "Run independent multi-recipient faults separately"
    args.forward = args.forward or args.forward_options or args.forward_comments
    assert not (args.forward_comments and args.forward_options), "Run independent forwarding fault scenarios separately"
    assert not (args.actions and args.forward), "Run independent Saved action scenarios separately"
    evidence = args.evidence_dir.resolve()
    assert not evidence.exists(), "Use fresh evidence; existing verification is preserved"
    option = "state_file" if args.storage == "json" else "db_file"
    filename = "state.json" if args.storage == "json" else "state.sqlite3"
    original = scenario.sdk_run
    initialize = ThreadedControlPlaneServer.__init__
    servers = []

    def capture_server(server, *values, **options):
        initialize(server, *values, **options)
        servers.append(server)

    def native_run(binary: Path, endpoint: tuple, manifest: Path, mode: str,
                   count: int, directory: Path) -> None:
        assert binary == args.binary and mode == "normal" and count == 1
        server = next(server for server in servers if server.server_address == endpoint)
        verify_desktop(args, endpoint, manifest, directory, server)

    scenario.sdk_run = native_run
    try:
        with patch.object(ThreadedControlPlaneServer, "__init__", capture_server):
            storage = {option: str(evidence / filename)}
            if args.audio or args.animation or args.media_read:
                storage["attachment_dir"] = str(evidence / "attachments")
            scenario.verify(storage, args.binary, evidence)
    finally:
        scenario.sdk_run = original
    print("Actual native Saved groups and durable service workflow passed", args.storage, args.theme)


if __name__ == "__main__":
    main()
