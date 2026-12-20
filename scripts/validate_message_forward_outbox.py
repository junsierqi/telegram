"""Exercise original scalar reference Core/account/SDK recovery with real services.

Owned source data, strict snapshot mutations and one precisely lost committed
reply are fixtures. Actual SDK, account settlement, JSON/SQLite receipts and
current service authorization supply product outcomes. Native mixed UI is next.
"""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_chat_photo_albums import PHOTOS, send as send_album
from scripts.validate_connection_resume import Peer
from scripts.validate_direct_conversations import open_chat
from scripts.validate_message_forward_once import (
    LEGACY_CONTACT_USER_ID, POLL_CONFIGURATIONS, expect, poll_configuration, service,
)
from scripts.validation_media import upload_document
from scripts.validate_business_bot_animation import animation_fixture
from scripts.validate_template_voice import voice_bytes
from scripts.validate_business_bot_video_note import video_note_fixture
from scripts.validate_business_bot_sticker import sticker_fixture
from scripts.validate_contact_vcard import VCARD
from server.server.app import ServerApplication
from server.server.protocol import MessageType

CASES = ("text", "names", "photo", "caption", "fragment", "forward-lost", "comment-lost",
         "source-gone", "source-revoked", "target-edited", "target-gone", "target-revoked")
CASES += ("file-plain", "file-names", "file-caption", "file-forward-lost", "file-comment-lost",
          "file-source-gone", "file-source-revoked", "file-target-edited", "file-target-gone", "file-target-revoked")
AS_FILE_CASES = ("as-file-png", "as-file-video", "as-file-plain", "as-file-names", "as-file-caption",
    "as-file-forward-lost", "as-file-comment-lost", "as-file-source-gone", "as-file-source-revoked",
    "as-file-target-edited", "as-file-target-gone", "as-file-target-revoked")
CASES += AS_FILE_CASES
VIDEO_CASES = ("video-plain", "video-names", "video-caption", "video-forward-lost", "video-comment-lost",
    "video-source-gone", "video-source-revoked", "video-target-edited", "video-target-gone", "video-target-revoked")
CASES += VIDEO_CASES
GIF_CASES = tuple(name.replace("video-", "gif-", 1) for name in VIDEO_CASES)
GIFV_CASES = tuple(name.replace("video-", "gifv-", 1) for name in VIDEO_CASES)
VOICE_CASES = tuple(name.replace("video-", "voice-", 1) for name in VIDEO_CASES)
MUSIC_CASES = tuple(name.replace("video-", "music-", 1) for name in VIDEO_CASES)
REGULAR_AUDIO_CASES = tuple(name.replace("video-", "regular-audio-", 1) for name in VIDEO_CASES)
VIDEO_NOTE_CASES = tuple(name.replace("video-", "video-note-", 1) for name in VIDEO_CASES)
CASES += GIF_CASES + GIFV_CASES + VOICE_CASES + MUSIC_CASES + REGULAR_AUDIO_CASES + VIDEO_NOTE_CASES
STICKER_FIXTURES = tuple("sticker-" + name for name in ("webp", "tgs", "webm"))
STICKER_CASES = {name: tuple(case.replace("video-", name + "-", 1) for case in VIDEO_CASES)
                 for name in STICKER_FIXTURES}
STICKER_DOCUMENTS = {name: sticker_fixture(name.removeprefix("sticker-"))[1]
                     for name in STICKER_FIXTURES}
CASES += tuple(case for cases in STICKER_CASES.values() for case in cases)
CONTACT_FIXTURES = ("contact", "contact-vcard", "raw-vcard", "redacted-contact")
CONTACT_CASES = {name: tuple(case.replace("video-", name + "-", 1).replace("target-edited", "target-edit-denied")
    for case in VIDEO_CASES) for name in CONTACT_FIXTURES[:3]}
CONTACT_CASES["redacted-contact"] = ("redacted-contact-plain", "redacted-contact-forward-lost")
CASES += tuple(case for cases in CONTACT_CASES.values() for case in cases)
CASES += ("raw-vcard-bad-contact-user", "raw-vcard-bad-contact-handle")
POLL_FIXTURES = ("poll-single", "poll-multiple", "quiz-single", "quiz-multiple")
POLL_CASES = {name: tuple(case.replace("video-", name + "-", 1).replace("target-edited", "target-edit-denied")
    for case in VIDEO_CASES) + (name + "-voted-replay", name + "-closed-replay") for name in POLL_FIXTURES}
for quiz in ("quiz-single", "quiz-multiple"):
    POLL_CASES[quiz] += (quiz + "-hidden", quiz + "-hidden-replay", quiz + "-hidden-closed")
CASES += tuple(case for cases in POLL_CASES.values() for case in cases)
VIDEO_NOTE_FIXTURES = ("video-note",)
VIDEO_NOTE_DOCUMENT = {"kind": "video_note", "width": 64, "height": 64, "duration_ms": 1000}
MUSIC_FIXTURES = ("music", "regular-audio")
MUSIC_DOCUMENTS = {name: {"kind": "music" if name == "music" else "regular",
    "width": 0, "height": 0, "duration_ms": 3000} for name in MUSIC_FIXTURES}
VOICE_FIXTURES = ("voice",)
VOICE_DOCUMENT = {"kind": "voice", "width": 0, "height": 0, "duration_ms": 3000}
ANIMATION_FIXTURES = ("gif", "gifv")
ANIMATION_DOCUMENTS = {
    "gif": {"kind": "animation", "width": 16, "height": 8, "duration_ms": 0},
    "gifv": {"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000},
}
VIDEO_DOCUMENT = {"kind": "regular", "width": 128, "height": 72, "duration_ms": 1000}
FILE_DOCUMENT = {"kind": "file", "width": 0, "height": 0, "duration_ms": 0}
EXPLICIT_FIXTURES = ("explicit-file", "photo-as-file", "video-as-file")
FILE_BYTES = b"Owned original file reference\x00\r\n\xff"
SOURCES = (
    "client/src/backend/poll_forward.h", "client/src/transport/poll_codec.h",
    "server/server/services/polls.py", "server/server/poll_records.py",
    "client/src/backend/contact_card.h", "client/src/transport/contact_card_codec.h",
    "scripts/validate_contact_vcard.py", "client/src/chat/chat_store.h", "client/src/chat/chat_store.cpp",
    "client/src/accounts/account_session.h", "client/src/accounts/account_session.cpp",
    "client/src/chat/message_forward_outbox_test.cpp", "client/core/CMakeLists.txt",
    "client/src/transport/control_plane_client.cpp", "scripts/validate_message_forward_outbox.py",
    "scripts/validate_message_forward_once.py", "server/server/app.py", "server/server/protocol.py",
    "server/server/services/chat.py", "server/server/message_sends.py", "scripts/validation_media.py",
    "client/src/media/document_media.h", "client/src/transport/document_media_codec.cpp",
    "scripts/fixtures/story-blue.mp4",
    "scripts/fixtures/business-bot-video.mp4", "scripts/fixtures/business-bot-video.json",
    "scripts/fixtures/business-bot-animation.gif", "scripts/fixtures/business-bot-animation.json",
    "client/src/app_desktop/tests/fixtures/animation_mp4.h", "scripts/validate_business_bot_animation.py",
    "scripts/validate_template_voice.py",
    "scripts/fixtures/round-video.mp4", "scripts/fixtures/round-video.json",
    "scripts/validate_business_bot_video_note.py", "scripts/validate_business_bot_sticker.py",
    "scripts/validate_sticker_library.py", "client/src/media/sticker_document.h",
    "client/src/media/sticker_limits.h", "client/src/animation/tests/fixtures/square.webp",
    "client/src/animation/tests/fixtures/moving_square.tgs",
    "client/src/animation/tests/fixtures/transparent.webm",
)


def verify(args: argparse.Namespace) -> dict:
    binary = args.binary.resolve()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    sha = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
    inputs = {n: sha(ROOT / n) for n in SOURCES}
    digest = sha(binary)
    records = []

    def run(name: str, *values: object, executable: Path = binary) -> int:
        path = evidence / (name + ".log")
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("w", encoding="utf-8") as log:
            process = subprocess.Popen([str(executable), *map(str, values)], cwd=ROOT,
                stdout=log, stderr=subprocess.STDOUT)
            try:
                code = process.wait(timeout=120)
            finally:
                if process.poll() is None:
                    process.terminate()  # Only this directly created validation child.
                    process.wait(timeout=5)
        assert code == 0, (name, path.read_text(encoding="utf-8", errors="replace"))
        return process.pid

    if not args.skip_codec:
        run("core-state")
        fixtures = evidence / "fixtures"
        run("emit", "emit", fixtures)
        for name in ("text", "photo", "file", *EXPLICIT_FIXTURES, "video", *ANIMATION_FIXTURES, *VOICE_FIXTURES, *MUSIC_FIXTURES, *VIDEO_NOTE_FIXTURES, *STICKER_FIXTURES, *CONTACT_FIXTURES, *POLL_FIXTURES):
            path = fixtures / (name + ".json")
            run("current-" + name, "decode", path, "accept")
            if args.legacy_reader:
                run("older-" + name, path, "reject", executable=args.legacy_reader.resolve())
            if args.forward_reader:
                run("forward343-" + name, "decode", path, "reject", executable=args.forward_reader.resolve())
            if name == "file" and args.previous_scalar_reader:
                run("scalar350-file", "decode", path, "reject", executable=args.previous_scalar_reader.resolve())
            if args.previous_file_reader:
                run("file351-" + name, "decode", path, "reject" if name in EXPLICIT_FIXTURES + ANIMATION_FIXTURES + VOICE_FIXTURES + MUSIC_FIXTURES + VIDEO_NOTE_FIXTURES + STICKER_FIXTURES + CONTACT_FIXTURES + POLL_FIXTURES or name == "video" else "accept",
                    executable=args.previous_file_reader.resolve())
            if args.previous_document_reader:
                run("document352-" + name, "decode", path, "reject" if name == "video" or name in ANIMATION_FIXTURES + VOICE_FIXTURES + MUSIC_FIXTURES + VIDEO_NOTE_FIXTURES + STICKER_FIXTURES + CONTACT_FIXTURES + POLL_FIXTURES else "accept",
                    executable=args.previous_document_reader.resolve())
            if getattr(args, "previous_video_reader", None):
                run("video353-" + name, "decode", path, "reject" if name in ANIMATION_FIXTURES + VOICE_FIXTURES + MUSIC_FIXTURES + VIDEO_NOTE_FIXTURES + STICKER_FIXTURES + CONTACT_FIXTURES + POLL_FIXTURES else "accept",
                    executable=args.previous_video_reader.resolve())
            if getattr(args, "previous_animation_reader", None):
                run("animation356-" + name, "decode", path, "reject" if name in VOICE_FIXTURES + MUSIC_FIXTURES + VIDEO_NOTE_FIXTURES + STICKER_FIXTURES + CONTACT_FIXTURES + POLL_FIXTURES else "accept",
                    executable=args.previous_animation_reader.resolve())
            if getattr(args, "previous_voice_reader", None):
                run("voice357-" + name, "decode", path, "reject" if name in MUSIC_FIXTURES + VIDEO_NOTE_FIXTURES + STICKER_FIXTURES + CONTACT_FIXTURES + POLL_FIXTURES else "accept",
                    executable=args.previous_voice_reader.resolve())
            if getattr(args, "previous_music_reader", None):
                run("music358-" + name, "decode", path, "reject" if name in VIDEO_NOTE_FIXTURES + STICKER_FIXTURES + CONTACT_FIXTURES + POLL_FIXTURES else "accept",
                    executable=args.previous_music_reader.resolve())
            if getattr(args, "previous_video_note_reader", None):
                run("video-note359-" + name, "decode", path,
                    "reject" if name in STICKER_FIXTURES + CONTACT_FIXTURES + POLL_FIXTURES else "accept",
                    executable=args.previous_video_note_reader.resolve())
            if args.previous_contact_reader:
                run("contact361-" + name, "decode", path, "reject" if name in POLL_FIXTURES else "accept",
                    executable=args.previous_contact_reader.resolve())
            if args.previous_poll_reader:
                run("poll362-" + name, "decode", path, "reject" if name.startswith("quiz-") else "accept",
                    executable=args.previous_poll_reader.resolve())
            original = json.loads(path.read_text())
            mutations = {
                "source-null": ("send_forward_source", None),
                "source-string": ("send_forward_source", "bad"),
                "missing-group": ("grouped_id", None),
                "foreign-binding": ("forwarded_from_message_id", "foreign"),
                "wrong-actor": ("sender_user_id", "u_bob"),
                "foreign-target": ("conversation_id", "foreign"),
                "bad-key": ("send_request_id", "with space"),
                "bad-state": ("delivery_state", "sent"),
                "size-bool": ("size_bytes", True),
                "timestamp-fraction": ("created_at_ms", 0.5),
                "album-singleton": ("send_album_size", 1),
                "unprotected-body": ("send_body_key", "foreign-body"),
                "unsupported-card": ("contact_card", {"display_name": "Foreign"}),
                "unsupported-poll": ("poll", False),
                "unsupported-document": ("document_media", {"kind": "bad"}),
                "invalid-format": ("formatting", {"spans": [{"offset": -1, "length": 2, "tags": "**"}], "blocks": []}),
            }
            if name == "file":
                mutations.update({"size-over-limit": ("size_bytes", 64 * 1024 * 1024 + 1),
                    "filename-empty": ("filename", ""), "mime-empty": ("mime_type", ""),
                    "attachment-pending": ("attachment_id", "pending"),
                    "filename-nul": ("filename", "bad\0name"), "mime-nul": ("mime_type", "text/plain\0"),
                    "attachment-nul": ("attachment_id", "bad\0id"),
                    "file-group": ("grouped_id", "media_group_" + "a" * 32)})
            if name in CONTACT_FIXTURES:
                card = next(m["contact_card"] for room in original["conversations"]
                            for m in room["messages"] if m.get("send_forward_source"))
                for field in ("user_id", "display_name", "username", "vcard"):
                    changed_card = {**card, field: False}
                    mutations["contact-type-" + field] = ("contact_card", changed_card)
                mutations.update({
                    "contact-empty-name": ("contact_card", {**card, "display_name": " "}),
                    "contact-large-name": ("contact_card", {**card, "display_name": "x" * 257}),
                    "contact-large-vcard": ("contact_card", {**card, "vcard": "x" * (32 * 1024 + 1)}),
                    "contact-control-vcard": ("contact_card", {**card, "vcard": "bad\0data"}),
                    "contact-attachment": ("attachment_id", "unexpected"),
                    "contact-filename": ("filename", "unexpected.txt"),
                    "contact-group": ("grouped_id", "media_group_" + "a" * 32),
                })
                if name == "raw-vcard":
                    mutations["contact-raw-username"] = ("contact_card", {**card, "username": "bob"})
            if name in EXPLICIT_FIXTURES + ANIMATION_FIXTURES + VOICE_FIXTURES + MUSIC_FIXTURES + VIDEO_NOTE_FIXTURES + STICKER_FIXTURES or name == "video":
                mutations.update({
                    "other-kind": ("document_media", {"kind": "regular", "width": 64,
                        "height": 64, "duration_ms": 1000}),
                    "file-width": ("document_media", {"kind": "file", "width": -1, "height": 48}),
                    "file-shape": ("document_media", {"kind": "file", "width": 64, "height": 0}),
                    "file-duration": ("document_media", {"kind": "file", "duration_ms": -1}),
                    "file-duration-fraction": ("document_media", {"kind": "file", "duration_ms": 0.5}),
                    "file-width-bool": ("document_media", {"kind": "file", "width": True, "height": 1}),
                    "file-sticker": ("document_media", {"kind": "file", "sticker": {}}),
                    "file-group": ("grouped_id", "media_group_" + "a" * 32),
                    "file-over-limit": ("size_bytes", 64 * 1024 * 1024 + 1),
                })
            if name in POLL_FIXTURES:
                poll = next(m["poll"] for room in original["conversations"]
                            for m in room["messages"] if m.get("send_forward_source"))
                # An inactive valid order is ignored by the established codec, not malformed.
                inactive_order = deepcopy(original)
                inactive_row = next(m for room in inactive_order["conversations"] for m in room["messages"]
                                    if m.get("send_forward_source"))
                inactive_row["poll"]["option_order"] = [1, 0]
                inactive_path = fixtures / (name + "-inactive-order.json")
                inactive_path.write_text(json.dumps(inactive_order), encoding="utf-8")
                run(name + "-inactive-order", "decode", inactive_path, "accept")
                for field, value in (("options", False), ("multiple_choice", "false"), ("closed", 1),
                                     ("revision", True), ("total_voters", False), ("can_close", "false"),
                                     ("my_choices", [0, 0]), ("option_order", [0, 0]),
                                     ("description", "x" * 4097), ("can_close", True),
                                     ("can_add_option", "false"), ("can_add_option", 0),
                                     ("can_add_option", True)):
                    changed_poll = deepcopy(poll)
                    changed_poll[field] = value
                    mutations["poll-" + field + "-" + str(type(value).__name__)] = ("poll", changed_poll)
                for field, value in (("text", False), ("text", "x" * 401), ("vote_count", True),
                                     ("vote_count", -1)):
                    changed_poll = deepcopy(poll)
                    changed_poll["options"][0][field] = value
                    mutations["poll-option-" + field + "-" + str(type(value).__name__)] = ("poll", changed_poll)
                if name.startswith("quiz-"):
                    for field, value in (("quiz", False), ("revoting", "true"), ("correct_options", [0, 0]),
                                         ("correct_options", [2]), ("correct_options", []),
                                         ("explanation", False), ("explanation", "x" * 801)):
                        changed_poll = deepcopy(poll)
                        changed_poll[field] = value
                        mutations["quiz-" + field + "-" + str(value)[:24]] = ("poll", changed_poll)
            if name == "video":
                mutations.update({"video-wrong-mime": ("mime_type", "video/webm"),
                    "video-regular-png": ("mime_type", "image/png")})
            if name in ANIMATION_FIXTURES:
                mutations.update({
                    "animation-wrong-mime": ("mime_type", "video/webm"),
                    "animation-png": ("mime_type", "image/png"),
                    "animation-shape": ("document_media", {"kind": "animation", "width": 16, "height": 0}),
                    "animation-width-bool": ("document_media", {"kind": "animation", "width": True, "height": 1}),
                    "animation-duration-fraction": ("document_media", {"kind": "animation", "duration_ms": 0.5}),
                    "animation-duration-negative": ("document_media", {"kind": "animation", "duration_ms": -1}),
                    "animation-sticker": ("document_media", {"kind": "animation", "sticker": {}}),
                })
            if name in VOICE_FIXTURES:
                mutations.update({
                    "voice-wrong-mime": ("mime_type", "video/mp4"),
                    "voice-png": ("mime_type", "image/png"),
                    "voice-width": ("document_media", {"kind": "voice", "width": 16, "height": 16}),
                    "voice-duration-bool": ("document_media", {"kind": "voice", "duration_ms": True}),
                    "voice-duration-fraction": ("document_media", {"kind": "voice", "duration_ms": 0.5}),
                    "voice-duration-negative": ("document_media", {"kind": "voice", "duration_ms": -1}),
                })
            if name in MUSIC_FIXTURES:
                mutations.update({
                    "audio-wrong-mime": ("mime_type", "video/webm"),
                    "audio-png": ("mime_type", "image/png"),
                    "audio-duration-bool": ("document_media", {"kind": "music", "duration_ms": True}),
                    "audio-duration-fraction": ("document_media", {"kind": "music", "duration_ms": 0.5}),
                    "audio-duration-negative": ("document_media", {"kind": "music", "duration_ms": -1}),
                })
            if name == "music":
                mutations["music-width"] = ("document_media", {"kind": "music", "width": 16, "height": 16})
            if name in STICKER_FIXTURES:
                mutations.update({
                    "sticker-over-limit": ("size_bytes", 2 * 1024 * 1024 + 1),
                    "sticker-wrong-mime": ("mime_type", "application/octet-stream"),
                    "sticker-missing-attributes": ("document_media", {"kind": "sticker", "width": 64, "height": 64}),
                })
                for field, value in (("format", "unknown"), ("set_kind", "unknown"),
                                     ("premium", 1), ("text_color", True), ("alt", None), ("set_id", None)):
                    changed_document = deepcopy(next(m["document_media"] for room in original["conversations"]
                        for m in room["messages"] if m.get("send_forward_source")))
                    changed_document["sticker"][field] = value
                    mutations["sticker-" + field] = ("document_media", changed_document)
            if name in VIDEO_NOTE_FIXTURES:
                mutations.update({
                    "round-wrong-mime": ("mime_type", "video/webm"),
                    "round-audio": ("mime_type", "audio/wav"),
                    "round-nonsquare": ("document_media", {"kind": "video_note", "width": 64, "height": 32}),
                    "round-width-bool": ("document_media", {"kind": "video_note", "width": True, "height": 1}),
                    "round-duration-fraction": ("document_media", {"kind": "video_note", "duration_ms": 0.5}),
                    "round-duration-negative": ("document_media", {"kind": "video_note", "duration_ms": -1}),
                })
            if name == "gif":
                mutations["regular-gif"] = ("document_media", {"kind": "regular", "width": 16, "height": 8})
            for label, (field, value) in mutations.items():
                changed = deepcopy(original)
                row = next(m for room in changed["conversations"] for m in room["messages"]
                           if m.get("send_forward_source"))
                row[field] = value
                if label == "other-kind":
                    row["mime_type"] = "application/pdf"
                path = fixtures / (name + "-" + label + ".json")
                path.write_text(json.dumps(changed), encoding="utf-8")
                before = path.read_bytes()
                run(name + "-" + label, "decode", path, "reject")
                assert path.read_bytes() == before

    for engine in args.storage or ("sqlite", "json"):
        for selected_case in args.case or CASES:
            poll = next((name for name, cases in POLL_CASES.items() if selected_case in cases), "")
            quiz = poll.startswith("quiz-")
            configuration = getattr(args, "poll_configuration", None)
            assert not configuration or poll, "Configured poll selection needs a poll case"
            option_photos = getattr(args, "poll_option_photos", False)
            question_photo = getattr(args, "poll_question_photo", False)
            feedback_photo = getattr(args, "poll_feedback_photo", False)
            assert not option_photos or poll, "Option-photo originals need a poll case"
            quiz = quiz or configuration == "quiz-revote" or (not option_photos and configuration == "combined")
            assert not question_photo or poll, "Question photos need a poll case"
            assert not feedback_photo or quiz, "Feedback photos need a quiz case"
            contact = next((name for name, cases in CONTACT_CASES.items() if selected_case in cases), "")
            if selected_case.startswith("raw-vcard-bad-contact-"):
                contact = "raw-vcard"
            explicit_file = selected_case in AS_FILE_CASES
            video = selected_case in VIDEO_CASES
            voice = selected_case in VOICE_CASES
            video_note = selected_case in VIDEO_NOTE_CASES
            sticker = next((name for name, cases in STICKER_CASES.items() if selected_case in cases), "")
            music = "music" if selected_case in MUSIC_CASES else "regular-audio" if selected_case in REGULAR_AUDIO_CASES else ""
            animation = "gif" if selected_case in GIF_CASES else "gifv" if selected_case in GIFV_CASES else ""
            if sticker:
                document = STICKER_DOCUMENTS[sticker]
            elif video_note:
                document = VIDEO_NOTE_DOCUMENT
            elif music:
                document = MUSIC_DOCUMENTS[music]
            elif voice:
                document = VOICE_DOCUMENT
            elif animation:
                document = ANIMATION_DOCUMENTS[animation]
            elif video:
                document = VIDEO_DOCUMENT
            elif explicit_file:
                document = FILE_DOCUMENT
            else:
                document = None
            ordinary_file = selected_case.startswith("file-") or explicit_file or video or video_note or voice or bool(music) or bool(animation) or bool(sticker)
            case = selected_case
            if poll:
                case = selected_case.removeprefix(poll + "-")
            elif contact:
                case = selected_case.removeprefix(contact + "-")
            elif sticker:
                case = selected_case.removeprefix(sticker + "-")
            elif video_note:
                case = selected_case.removeprefix("video-note-")
            elif music:
                case = selected_case.removeprefix(music + "-")
            elif voice:
                case = selected_case.removeprefix("voice-")
            elif animation:
                case = selected_case.removeprefix(animation + "-")
            elif video:
                case = selected_case.removeprefix("video-")
            elif explicit_file:
                case = selected_case.removeprefix("as-file-")
            elif ordinary_file:
                case = selected_case.removeprefix("file-")
            folder = evidence / engine / selected_case
            folder.mkdir(parents=True)
            photo = not poll and not contact and not ordinary_file and case in {"photo", "caption", "fragment", "source-gone", "target-edited"}
            comment = case in {"photo", "caption", "fragment", "comment-lost"} or (
                (ordinary_file or bool(contact) or bool(poll)) and case in {"plain", "names", "png", "video"})
            lost = case in {"forward-lost", "comment-lost", "source-gone", "source-revoked",
                            "target-edited", "target-edit-denied", "target-gone", "target-revoked",
                            "voted-replay", "closed-replay", "hidden-replay", "hidden-closed"} or case.startswith("bad-contact-")
            manifest = {"drop_author": case in {"names", "caption", "target-edited"},
                        "drop_captions": case in {"caption", "target-edited"},
                        "with_comment": comment, "expect_rejection": False,
                        "forward_replayed": False, "comment_replayed": False,
                        "document_media": document}
            path = folder / "manifest.json"
            cache = folder / "original-cache.json"
            with tempfile.TemporaryDirectory(prefix="owned-scalar-reference-") as temporary:
                root = Path(temporary)
                storage = {"db_file" if engine == "sqlite" else "state_file": str(root / "state")}
                with service(storage, fault=case if case.startswith("bad-contact-") else "drop" if lost else "",
                             redacted_contact=contact == "redacted-contact") as first:
                    first["evidence"] = folder / "first-service.json"
                    with Peer(("127.0.0.1", first["port"])) as actor:
                        actor.login("alice")
                        source_id = open_chat(actor, actor.actor)["conversation_id"]
                        target_id = "conv_alice_bob"
                        payload = {"conversation_id": source_id, "text": "Original scalar text"}
                        kind = MessageType.MESSAGE_SEND
                        if photo or ordinary_file:
                            if sticker:
                                content, _, mime = sticker_fixture(sticker.removeprefix("sticker-"))
                                filename = "original-" + sticker + "." + sticker.removeprefix("sticker-")
                            elif video_note:
                                content = video_note_fixture()[0]
                                filename = "original-round.mp4"
                                mime = "video/mp4"
                            elif music:
                                content = voice_bytes(3000)
                                filename = "original-" + music + ".wav"
                                mime = "audio/wav"
                            elif voice:
                                content = voice_bytes(3000)
                                filename = "original-voice.wav"
                                mime = "audio/wav"
                            elif animation:
                                content = animation_fixture()[0] if animation == "gifv" else (ROOT / "scripts/fixtures/business-bot-animation.gif").read_bytes()
                                filename = "ordinary-animation.mp4" if animation == "gifv" else "ordinary-animation.gif"
                                mime = "video/mp4" if animation == "gifv" else "image/gif"
                            elif video:
                                content = (ROOT / "scripts/fixtures/business-bot-video.mp4").read_bytes()
                                filename = "ordinary-video.mp4"
                                mime = "video/mp4"
                            elif explicit_file:
                                content = ((ROOT / "scripts/fixtures/story-blue.mp4").read_bytes() if case == "video"
                                           else FILE_BYTES if case == "plain" else PHOTOS[0][1])
                                filename = "as-file.mp4" if case == "video" else "as-file.bin" if case == "plain" else "as-file.png"
                                mime = "video/mp4" if case == "video" else "application/octet-stream" if case == "plain" else "image/png"
                            else:
                                content = FILE_BYTES if ordinary_file else PHOTOS[0][1]
                                filename = "owned.bin" if ordinary_file else "owned.png"
                                mime = "application/octet-stream" if ordinary_file else "image/png"
                            payload = {"conversation_id": source_id, "caption": "Original scalar caption",
                                "filename": filename, "mime_type": mime,
                                "content_b64": base64.b64encode(content).decode("ascii"), "size_bytes": len(content)}
                            kind = MessageType.MESSAGE_SEND_ATTACHMENT
                        def create_source(peer: Peer, conversation_id: str) -> str:
                            if poll:
                                multiple = poll.endswith("multiple")
                                settings = poll_configuration(configuration, multiple,
                                    int(time.time() * 1000) + 3_600_000, option_photos, quiz,
                                    feedback_photo) if configuration or option_photos or feedback_photo else (
                                    {"revoting": False, "correct_options": [0, 1] if multiple else [1],
                                     "explanation": "Original answer feedback"} if quiz else {})
                                message = expect(peer, MessageType.POLL_CREATE_CONFIGURED_REQUEST if settings or question_photo else MessageType.POLL_CREATE_REQUEST, {
                                    "conversation_id": conversation_id, "question": "Original scalar poll",
                                    "options": ["A", "B"], "multiple_choice": multiple,
                                    **({"photo_b64": base64.b64encode(PHOTOS[0][1]).decode("ascii")} if question_photo else {}),
                                    **({"settings": settings} if settings or question_photo else {})}, "poll_updated")
                                manifest["question_media"] = {name: message[name] for name in
                                    ("attachment_id", "filename", "mime_type", "size_bytes")}
                                manifest["feedback_photo_id"] = message["poll"]["explanation_photo_id"]
                                manifest["poll"] = message["poll"]
                                if peer.actor != actor.actor:
                                    manifest["poll"] = expect(actor, MessageType.POLL_GET_REQUEST, {
                                        "conversation_id": conversation_id, "message_id": message["message_id"]},
                                        "poll_updated")["poll"]
                            elif contact:
                                raw = contact == "raw-vcard"
                                redacted = contact == "redacted-contact"
                                subject = LEGACY_CONTACT_USER_ID if redacted else "u_alice" if peer.actor == "u_bob" else "u_bob"
                                if not raw and not redacted:
                                    expect(peer, MessageType.CONTACT_ADD, {"target_user_id": subject,
                                        "display_name": "Private source alias"}, "contact_list_response")
                                time.sleep(0.21)
                                body = {"conversation_id": conversation_id, "target_user_id": "" if raw else subject}
                                operation = MessageType.MESSAGE_SEND_CONTACT
                                if contact not in {"contact", "redacted-contact"}:
                                    operation = MessageType.MESSAGE_SEND_CONTACT_ONCE
                                    body.update(display_name="Shared Contact", vcard=VCARD, request_id="owned-scalar-contact-source")
                                message = expect(peer, operation, body, "message_deliver")
                                manifest["contact_card"] = message["contact_card"]
                                assert "Private source alias" not in json.dumps(message["contact_card"])
                            elif explicit_file or video or video_note or animation or voice or music or sticker:
                                message = upload_document(peer, conversation_id=conversation_id,
                                    filename=filename, mime_type=mime, contents=content, document=document,
                                    caption="Original scalar caption")
                                assert message["document_media"] == document
                            else:
                                message = expect(peer, kind, {**payload, "conversation_id": conversation_id}, "message_deliver")
                            return message["message_id"]

                        if quiz and case.startswith("hidden"):
                            source_id = "conv_alice_bob"
                            target_id = expect(actor, MessageType.CONVERSATION_CREATE, {
                                "peer_kind": "group", "title": "Owned hidden quiz target",
                                "participant_user_ids": ["u_alice", "u_bob"]}, "conversation_updated")["conversation_id"]
                            with Peer(("127.0.0.1", first["port"])) as creator:
                                creator.login("bob")
                                source_message = create_source(creator, source_id)
                            manifest["poll"] = expect(actor, MessageType.POLL_GET_REQUEST, {
                                "conversation_id": source_id, "message_id": source_message}, "poll_updated")["poll"]
                            assert manifest["poll"]["correct_options"] == [] and not manifest["poll"]["explanation"]
                        elif case == "source-revoked":
                            with Peer(("127.0.0.1", first["port"])) as owner:
                                owner.login("bob")
                                source_id = expect(owner, MessageType.CONVERSATION_CREATE, {
                                    "peer_kind": "group", "title": "Owned scalar source",
                                    "participant_user_ids": ["u_alice", "u_bob"]}, "conversation_updated")["conversation_id"]
                                source_message = create_source(owner, source_id)
                        elif case == "fragment":
                            source_message = send_album(actor, "owned-source-group", conversation_id=source_id)["message_ids"][0]
                        else:
                            source_message = create_source(actor, source_id)
                        if case == "target-revoked":
                            with Peer(("127.0.0.1", first["port"])) as owner:
                                owner.login("bob")
                                target_id = expect(owner, MessageType.CONVERSATION_CREATE, {
                                    "peer_kind": "group", "title": "Owned scalar target",
                                    "participant_user_ids": ["u_alice", "u_bob"]}, "conversation_updated")["conversation_id"]
                    manifest.update(source=source_id, source_message=source_message, target=target_id)
                    path.write_text(json.dumps(manifest), encoding="utf-8")
                    mode = ("forward-corrupt" if case.startswith("bad-contact-") else
                            "comment-drop" if case == "comment-lost" else "forward-drop" if lost else "normal")
                    first_pid = run(engine + "/" + selected_case + "/first", "sdk", first["port"], mode, cache, path)
                state = ServerApplication(**storage)
                original_poll_id = state.state.conversations[source_id].messages[-1].get("poll_id") if poll else ""
                original_cache = json.loads(cache.read_text())
                pending = [m for room in original_cache["conversations"] for m in room["messages"]
                           if m.get("send_forward_source") and not m.get("send_album_size")]
                if lost:
                    assert len(pending) == 1
                    original_key = pending[0]["send_request_id"]
                    original_intent = deepcopy(pending[0]["send_forward_source"])
                    if case.startswith("bad-contact-"):
                        assert first["observed"]["corrupted"] == [case]
                    else:
                        assert len(first["observed"]["dropped"]) == 1
                    if case == "comment-lost":
                        assert not first["observed"]["requests"]
                        assert first["observed"]["dropped"] == [original_intent["comment"]["request_id"]]
                        target_message = ""
                    else:
                        assert len(first["observed"]["requests"]) == 1
                        assert first["observed"]["requests"][0]["request_id"] == original_key
                        target_message = state.state.message_send_receipts[("u_alice", original_key)].message_id
                    with service(storage, first["port"]) as restored:
                        restored["evidence"] = folder / "restore-service.json"
                        with Peer(("127.0.0.1", restored["port"])) as actor:
                            actor.login("alice")
                            if getattr(args, "append_poll_on_loss", False):
                                assert configuration and configuration.startswith("open-") and poll
                                expect(actor, MessageType.POLL_ADD_OPTION_REQUEST, {
                                    "conversation_id": source_id, "message_id": source_message, "text": "C",
                                }, "poll_updated")
                            if case == "source-gone":
                                expect(actor, MessageType.MESSAGE_DELETE, {"conversation_id": source_id,
                                    "message_id": source_message}, "message_deleted")
                            elif case in {"source-revoked", "target-revoked"}:
                                expect(actor, MessageType.CONVERSATION_LEAVE_REQUEST, {
                                    "conversation_id": source_id if case == "source-revoked" else target_id,
                                    "confirmed": True}, "conversation_updated")
                            elif case == "target-edited":
                                expect(actor, MessageType.MESSAGE_EDIT, {"conversation_id": target_id,
                                    "message_id": target_message, "text": "Current scalar target edit"}, "message_edited")
                            elif case == "target-edit-denied":
                                response = actor.request(MessageType.MESSAGE_EDIT, {"conversation_id": target_id,
                                    "message_id": target_message, "text": "Forbidden structured edit"})
                                assert response["type"] == "error" and response["payload"]["code"] == "message_edit_denied"
                                if poll:
                                    for conversation, identifier in ((source_id, source_message), (target_id, target_message)):
                                        response = actor.request(MessageType.MESSAGE_EDIT_FORMATTED, {
                                            "conversation_id": conversation, "message_id": identifier,
                                            "text": "Forbidden formatted poll edit", "formatting": {
                                                "spans": [{"offset": 0, "length": 9, "tags": "**"}], "blocks": []}})
                                        assert response["type"] == "error" and response["payload"]["code"] == "message_edit_denied"
                            elif case == "target-gone":
                                expect(actor, MessageType.MESSAGE_DELETE, {"conversation_id": target_id,
                                    "message_id": target_message}, "message_deleted")
                            elif case in {"voted-replay", "closed-replay", "hidden-replay", "hidden-closed"}:
                                if case != "hidden-closed":
                                    expect(actor, MessageType.POLL_VOTE_REQUEST, {"conversation_id": target_id,
                                        "message_id": target_message, "option_indices": [1]}, "poll_updated")
                                if case == "closed-replay":
                                    expect(actor, MessageType.POLL_CLOSE_REQUEST, {"conversation_id": source_id,
                                        "message_id": source_message}, "poll_updated")
                                elif case == "hidden-closed":
                                    with Peer(("127.0.0.1", restored["port"])) as creator:
                                        creator.login("bob")
                                        expect(creator, MessageType.POLL_CLOSE_REQUEST, {"conversation_id": source_id,
                                            "message_id": source_message}, "poll_updated")
                        manifest.update(expect_rejection=case in {"target-gone", "target-revoked"},
                            forward_replayed=case != "comment-lost", comment_replayed=case == "comment-lost")
                        path.write_text(json.dumps(manifest), encoding="utf-8")
                        second_pid = run(engine + "/" + selected_case + "/resume", "sdk", restored["port"], "resume", cache, path)
                    assert first_pid != second_pid and first["pid"] != restored["pid"]
                    assert len(restored["observed"]["requests"]) == 1
                    assert restored["observed"]["requests"][0]["request_id"] == original_key
                    if manifest["expect_rejection"]:
                        failed_cache = json.loads(cache.read_text())
                        failed = next(m for room in failed_cache["conversations"] for m in room["messages"]
                                      if m.get("send_request_id") == original_key)
                        assert failed["send_forward_source"] == original_intent
                else:
                    assert not pending and len(first["observed"]["requests"]) == 1
                    original_key = first["observed"]["requests"][0]["request_id"]
                state = ServerApplication(**storage)
                receipt = state.state.message_send_receipts[("u_alice", original_key)]
                assert receipt.message_id and not receipt.message_ids
                destination = state.state.conversations[target_id]
                copies = [m for m in destination.messages if m["message_id"] == receipt.message_id]
                assert len(copies) == 1 and not copies[0].get("grouped_id")
                if case == "target-gone":
                    assert copies[0]["deleted"]
                if case == "target-edited":
                    assert copies[0]["text"] == "Current scalar target edit"
                if contact:
                    if case == "target-gone":
                        assert copies[0]["text"] == "" and "contact_card" not in copies[0]
                    else:
                        assert copies[0]["contact_card"] == manifest["contact_card"]
                    assert not copies[0].get("attachment_id")
                    if not manifest["expect_rejection"]:
                        with service(storage) as recipient_service:
                            with Peer(("127.0.0.1", recipient_service["port"])) as recipient:
                                recipient.login("bob")
                                synced = expect(recipient, MessageType.CONVERSATION_SYNC,
                                    {"conversation_ids": [target_id]}, "conversation_sync")
                                delivered = next(message for room in synced["conversations"] for message in room["messages"]
                                                 if message["message_id"] == copies[0]["message_id"])
                                assert delivered["contact_card"] == manifest["contact_card"]
                if poll:
                    if case == "target-gone":
                        assert copies[0]["deleted"] and copies[0]["text"] == ""
                        with service(storage) as deleted_service:
                            with Peer(("127.0.0.1", deleted_service["port"])) as recipient:
                                recipient.login("bob")
                                synced = expect(recipient, MessageType.CONVERSATION_SYNC,
                                    {"conversation_ids": [target_id]}, "conversation_sync")
                                tombstone = next(m for room in synced["conversations"] for m in room["messages"]
                                                 if m["message_id"] == copies[0]["message_id"])
                                assert tombstone["deleted"] and tombstone["text"] == "" and tombstone.get("poll") is None
                                response = recipient.request(MessageType.POLL_GET_REQUEST, {
                                    "conversation_id": target_id, "message_id": copies[0]["message_id"]})
                                assert response["type"] == "error" and response["payload"]["code"] == "unknown_message"
                    else:
                        assert copies[0]["text"] == "Original scalar poll"
                        assert copies[0]["poll_id"] == original_poll_id
                        assert copies[0].get("attachment_id", "") == manifest["question_media"]["attachment_id"]
                    if not manifest["expect_rejection"]:
                        cached = json.loads(cache.read_text())
                        settled = next(m for room in cached["conversations"] for m in room["messages"]
                                       if room["conversation_id"] == target_id and m["message_id"] == copies[0]["message_id"])
                        for field, value in manifest["question_media"].items():
                            assert settled[field] == value, field
                        assert settled["poll"]["can_close"] is False
                        assert settled["poll"]["can_add_option"] is False
                        assert settled["poll"]["multiple_choice"] == poll.endswith("multiple")
                        appended = bool(getattr(args, "append_poll_on_loss", False) and lost)
                        expected_options = ["A", "B", "C"] if appended else ["A", "B"]
                        assert [option["text"] for option in settled["poll"]["options"]] == expected_options
                        for field in ("description", "revoting", "public_votes", "shuffle_options", "option_order", "close_at_ms"):
                            default = [] if field == "option_order" else None
                            actual = settled["poll"].get(field, default)
                            expected = manifest["poll"].get(field, default)
                            if field == "option_order":
                                actual, expected = actual or [], expected or []
                                if appended:
                                    actual = [index for index in actual if index < 2]
                            assert actual == expected, field
                        if case in {"voted-replay", "closed-replay"}:
                            visible = not settled["poll"]["results_hidden"]
                            assert settled["poll"]["total_voters"] == int(visible)
                            assert settled["poll"]["options"][1]["vote_count"] == int(visible)
                            assert settled["poll"]["closed"] == (case == "closed-replay")
                        if quiz:
                            expected_answers = [0, 1] if poll.endswith("multiple") else [1]
                            assert settled["poll"]["quiz"]
                            assert settled["poll"]["revoting"] == manifest["poll"]["revoting"]
                            knows_feedback = bool(manifest["poll"]["correct_options"]) or case in {
                                "voted-replay", "closed-replay", "hidden-replay", "hidden-closed"}
                            assert settled["poll"].get("correct_options", []) == (expected_answers if knows_feedback else [])
                            assert settled["poll"]["explanation"] == ("Original answer feedback" if knows_feedback else "")
                            assert settled["poll"].get("explanation_photo_id", "") == (
                                manifest["feedback_photo_id"] if knows_feedback else "")
                            if case == "hidden-closed":
                                assert settled["poll"]["closed"] and settled["poll"]["total_voters"] == 0
                            elif case == "hidden-replay":
                                visible = not settled["poll"]["results_hidden"]
                                assert settled["poll"]["my_choices"] == [1]
                                assert settled["poll"]["total_voters"] == int(visible)
                                assert settled["poll"]["options"][1]["vote_count"] == int(visible)
                        with service(storage) as recipient_service:
                            with Peer(("127.0.0.1", recipient_service["port"])) as recipient:
                                recipient.login("bob")
                                synced = expect(recipient, MessageType.CONVERSATION_SYNC,
                                    {"conversation_ids": [target_id]}, "conversation_sync")
                                wire = next(message for room in synced["conversations"] for message in room["messages"]
                                    if message["message_id"] == copies[0]["message_id"])
                                for field, value in manifest["question_media"].items():
                                    assert wire.get(field, 0 if field == "size_bytes" else "") == value, field
                                delivered = expect(recipient, MessageType.POLL_GET_REQUEST, {
                                    "conversation_id": target_id, "message_id": copies[0]["message_id"]}, "poll_updated")["poll"]
                                assert delivered["can_close"] is False
                                assert delivered["can_add_option"] is False
                                assert [option["text"] for option in delivered["options"]] == expected_options
                                assert delivered["total_voters"] == settled["poll"]["total_voters"]
                                if appended and not delivered["closed"] and case not in {"source-gone", "source-revoked"}:
                                    voted = expect(recipient, MessageType.POLL_VOTE_REQUEST, {
                                        "conversation_id": target_id, "message_id": copies[0]["message_id"],
                                        "option_indices": [2],
                                    }, "poll_updated")["poll"]
                                    with Peer(("127.0.0.1", recipient_service["port"])) as source_viewer:
                                        source_viewer.login("alice")
                                        shared = expect(source_viewer, MessageType.POLL_GET_REQUEST, {
                                            "conversation_id": source_id, "message_id": source_message,
                                        }, "poll_updated")["poll"]
                                    assert voted["my_choices"] == [2] and shared["revision"] == voted["revision"]
                                    assert voted["options"] == shared["options"]
                                    assert voted["can_add_option"] is False
                                recipient_knows = False
                                if quiz:
                                    recipient_knows = (state.state.poll_records[original_poll_id].creator_user_id == "u_bob"
                                                       or case in {"closed-replay", "hidden-closed"})
                                    assert delivered["correct_options"] == (expected_answers if recipient_knows else [])
                                    assert delivered["explanation_photo_id"] == (
                                        manifest["feedback_photo_id"] if recipient_knows else "")
                                for photo_id, photo_bytes in (
                                    (manifest["question_media"]["attachment_id"], PHOTOS[0][1]),
                                    (manifest["feedback_photo_id"], PHOTOS[1][1]),
                                ):
                                    if not photo_id:
                                        continue
                                    response = recipient.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                        {"attachment_id": photo_id})
                                    if photo_id == manifest["feedback_photo_id"] and not recipient_knows:
                                        assert response["type"] == "error"
                                        assert response["payload"]["code"] == "attachment_access_denied"
                                    else:
                                        assert response["type"] == "attachment_fetch_response"
                                        assert base64.b64decode(response["payload"]["content_b64"], validate=True) == photo_bytes
                            if quiz and not settled["poll"]["revoting"] and case in {"hidden-replay", "voted-replay"}:
                                with Peer(("127.0.0.1", recipient_service["port"])) as actor:
                                    actor.login("alice")
                                    response = actor.request(MessageType.POLL_VOTE_REQUEST, {
                                        "conversation_id": target_id, "message_id": copies[0]["message_id"],
                                        "option_indices": [0]})
                                    assert response["type"] == "error" and response["payload"]["code"] == "invalid_input_payload"
                if comment:
                    comments = [m for m in destination.messages if m["text"] == "One original scalar comment"]
                    assert len(comments) == 1
                if (photo or ordinary_file) and not manifest["expect_rejection"]:
                    with service(storage) as recipient_service:
                        with Peer(("127.0.0.1", recipient_service["port"])) as recipient:
                            recipient.login("bob")
                            fetched = expect(recipient, MessageType.ATTACHMENT_FETCH_REQUEST,
                                {"attachment_id": copies[0]["attachment_id"]}, "attachment_fetch_response")
                            assert base64.b64decode(fetched["content_b64"], validate=True) == content
                            if ordinary_file:
                                assert fetched["filename"] == filename and fetched["mime_type"] == mime
                                assert fetched["size_bytes"] == len(content)
                            if explicit_file or video or animation:
                                synced = expect(recipient, MessageType.CONVERSATION_SYNC,
                                    {"conversation_ids": [target_id]}, "conversation_sync")
                                delivered = next(message for room in synced["conversations"] for message in room["messages"]
                                    if message["message_id"] == copies[0]["message_id"])
                                assert delivered["document_media"] == manifest["document_media"]
                records.append({"storage": engine, "case": selected_case, "passed": True,
                    "request_key": original_key, "service_pid": first["pid"], "sdk_pid": first_pid})
                (evidence / "completed.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
                print("[ok] portable scalar reference", engine, selected_case, flush=True)
    assert digest == sha(binary) and inputs == {n: sha(ROOT / n) for n in SOURCES}
    return {"passed": True, "cases": records, "binary_sha256": digest, "source_sha256": inputs,
        "validation_type": "real-product-path portable Core/accepted account/SDK/authenticated durable Python",
        "fixtures": "Owned data, exact committed reply loss, strict cache mutations and earlier compiled readers",
        "native_mixed_accepted": False, "whole_stages_accepted": False}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--legacy-reader", type=Path)
    parser.add_argument("--forward-reader", type=Path)
    parser.add_argument("--previous-scalar-reader", type=Path)
    parser.add_argument("--previous-file-reader", type=Path)
    parser.add_argument("--previous-document-reader", type=Path)
    parser.add_argument("--previous-video-reader", type=Path)
    parser.add_argument("--previous-animation-reader", type=Path)
    parser.add_argument("--previous-voice-reader", type=Path)
    parser.add_argument("--previous-music-reader", type=Path)
    parser.add_argument("--previous-video-note-reader", type=Path)
    parser.add_argument("--previous-contact-reader", type=Path)
    parser.add_argument("--previous-poll-reader", type=Path)
    parser.add_argument("--storage", action="append", choices=("sqlite", "json"))
    parser.add_argument("--case", action="append", choices=CASES)
    parser.add_argument("--skip-codec", action="store_true")
    parser.add_argument("--poll-configuration", choices=POLL_CONFIGURATIONS)
    parser.add_argument("--poll-option-photos", action="store_true")
    parser.add_argument("--poll-question-photo", action="store_true")
    parser.add_argument("--poll-feedback-photo", action="store_true")
    parser.add_argument("--append-poll-on-loss", action="store_true")
    args = parser.parse_args()
    report = verify(args)
    (args.evidence_dir / "verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
