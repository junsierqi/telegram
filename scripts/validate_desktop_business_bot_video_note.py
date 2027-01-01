"""Actual native video_note send/viewer through Core, durable Python and a Bot SDK."""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_chats import CHAT, connect
from scripts.validate_business_bot_execution import connections, fixture, reply_intent
from scripts.validate_business_bot_video_note import (
    VIDEO_NOTE_CHUNK, VIDEO_NOTE_EVENTS, media_state, attachment_intent as video_note_intent,
)
from scripts.validate_business_bot_files import document_expectation
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.document_media import video_note_document_from_mp4


def run_case(args) -> dict:
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    assets = evidence / "fixtures"
    assets.mkdir()
    picture = evidence / "round-native-source.mp4"
    caption = ""
    options = {"db_file": str(evidence / "service.sqlite3"), "attachment_dir": str(evidence / "blobs")}
    seed, registrations, identities = fixture(options)
    seed.state.conversations[CHAT].messages.clear()
    with local_server(seed) as bootstrap, Peer(bootstrap) as owner:
        owner.login("alice")
        connect(owner, identities["studio"], permissions=3 if args.case == "read-only" else 1)
    if args.case == "legacy":
        seed.state.account_features["u_alice"]["business_bot_runtime"].pop("video_note_access")
        assert all(seed.state.account_features["u_alice"]["business_bot_runtime"][key]
                   for key in ("photo_access", "file_access", "voice_access", "music_access", "video_access"))
        seed.state.save_runtime_state()
    app = ServerApplication(**options, business_bot_registrations=registrations,
                            business_bot_execution_enabled=True)
    if args.case == "legacy":
        restored_settings = app.business_bots.get("u_alice")
        assert restored_settings["video_note_access_pending"] and not restored_settings["video_note_access_available"]
        assert all(restored_settings[key] for key in (
            "photo_access_available", "file_access_available", "voice_access_available", "music_access_available", "video_access_available"))
    (evidence / "business-bot-video-note-input.json").write_text(json.dumps({
        "case": args.case, "theme": args.theme, "scale": args.scale,
        "caption": caption,
    }), encoding="utf-8")
    preferences = evidence / "Telegram-like"
    preferences.mkdir()
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
        encoding="utf-8")
    failures, trace = [], []
    original = app.dispatch
    fault_seen = False

    def signal(name: str) -> None:
        (evidence / name).write_text("ready", encoding="utf-8")

    def barrier(name: str) -> None:
        deadline = time.monotonic() + 25
        while not (evidence / name).exists() and time.monotonic() < deadline:
            time.sleep(.01)
        assert (evidence / name).exists(), "Missing actual media checkpoint " + name

    def dispatch(message, **kwargs):
        nonlocal fault_seen
        operation = message.get("type", "")
        if (args.case == "save-failure" and not fault_seen
                and operation == MessageType.BUSINESS_BOTS_UPDATE_REQUEST.value):
            before = media_state(app)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned native media config fault")):
                response = original(message, **kwargs)
            assert response["type"] == "error" and response["payload"]["code"] == "unknown"
            assert media_state(app) == before
            fault_seen = True
        else:
            response = original(message, **kwargs)
        if (operation.startswith("business_bot") or operation.startswith("attachment_")
                or operation.startswith("message_send")):
            trace.append({"type": operation, "actor": message.get("actor_user_id"),
                          "response_type": response["type"]})
        return response

    canonical_video_note = {}

    def worker(endpoint: tuple) -> None:
        try:
            with Peer(endpoint) as bot, Peer(endpoint) as owner:
                bot.login("studio")
                owner.login("alice")
                if args.case == "legacy":
                    barrier("round-legacy-ready")
                    connection = connections(bot)["connections"][0]
                    before = media_state(app)
                    with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saved:
                        unchanged = connect(owner, identities["studio"], permissions=1)
                        assert unchanged["video_note_access_pending"] and saved.call_count == 0
                    assert media_state(app) == before
                    sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "video-note-events", "owner_user_id": "u_alice",
                        "connection_id": connection["connection_id"], "expected_error": "conversation_permission_denied"},
                        "sdk-legacy-denied")
                    signal("round-legacy-checked")
                barrier("round-desktop-sent")
                deadline = time.monotonic() + 15
                rows = []
                while time.monotonic() < deadline:
                    rows = [row for row in app.state.conversations[CHAT].messages
                            if row.get("sender_user_id") == "u_alice" and row.get("attachment_id")
                            and not row.get("scheduled")]
                    if rows:
                        break
                    time.sleep(.01)
                assert len(rows) == 1 and rows[0]["text"] == caption
                row = rows[0]
                fetched = payload(owner.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                    {"attachment_id": row["attachment_id"]}), "attachment_fetch_response")
                canonical_video_note.update({"document_media": row.get("document_media"), "message_id": row["message_id"], "attachment_id": row["attachment_id"],
                    "filename": fetched["filename"], "mime_type": fetched["mime_type"], "size_bytes": fetched["size_bytes"]})
                expected = assets / "canonical-video_note.bin"
                expected.write_bytes(base64.b64decode(fetched["content_b64"], validate=True))
                assert expected.read_bytes() == picture.read_bytes()
                assert canonical_video_note["mime_type"] == "video/mp4"
                assert canonical_video_note["document_media"] == {
                    "kind": "video_note", "width": 0, "height": 0, "duration_ms": 0,
                }
                decoded_metadata = video_note_document_from_mp4(expected.read_bytes())
                assert decoded_metadata["width"] == decoded_metadata["height"] == 320
                assert 1000 <= decoded_metadata["duration_ms"] <= 60000
                connection = connections(bot)["connections"][0]
                assert connection["execution_permissions"] == (1 if args.case == "read-only" else 3)
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "video-note-settings", "username": "alice",
                    "expected_video_note_available": 1, "expected_photo_available": 1, "expected_file_available": 1,
                    "expected_voice_available": 1, "expected_music_available": 1, "expected_video_available": 1}, "sdk-current-capability")
                general_reads = lambda: sum(item["actor"] == identities["studio"]
                    and item["type"] in ("attachment_fetch_request", "attachment_fetch_chunk_request") for item in trace)
                before_reads = general_reads()
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "video-note-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_count": 1,
                    "expected_text": caption, **canonical_video_note, **document_expectation(canonical_video_note)}, "sdk-video_note-event")
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "video-note-download",
                    **video_note_intent(connection, canonical_video_note), "peer_user_id": "u_bob",
                    "filename": canonical_video_note["filename"], "mime_type": canonical_video_note["mime_type"],
                    "expected_attachment_file": str(expected), **document_expectation(canonical_video_note)}, "sdk-video_note-bytes")
                assert general_reads() == before_reads
                if args.case == "read-only":
                    error(bot.request(MessageType.BUSINESS_BOT_REPLY_REQUEST, reply_intent(connection)),
                          "conversation_permission_denied")
                error(bot.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                    {"attachment_id": canonical_video_note["attachment_id"]}), "attachment_access_denied")
                (evidence / "round-canonical-message.json").write_text(json.dumps(canonical_video_note), encoding="utf-8")
                signal("round-read-checked")
                barrier("round-revoked-ready")
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "video-note-chunk",
                    **video_note_intent(connection, canonical_video_note), "expected_error": "conversation_permission_denied"},
                    "sdk-revoked-bytes")
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "video-note-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_error": "conversation_permission_denied"},
                    "sdk-revoked-events")
                signal("round-revoked-checked")
        except BaseException as exception:
            failures.append(repr(exception))

    environment = dict(os.environ)
    environment.update({"XDG_CONFIG_HOME": str(evidence),
        "PATH": str(args.qt_bin.resolve()) + os.pathsep + environment.get("PATH", ""),
        "QT_PLUGIN_PATH": str(args.qt_bin.parent / "plugins"),
        "QT_QPA_PLATFORM_PLUGIN_PATH": str(args.qt_bin.parent / "plugins/platforms"),
        "QT_SCALE_FACTOR": str(args.scale)})
    environment.pop("QT_SCREEN_SCALE_FACTORS", None)
    if os.name == "nt":
        environment.setdefault("QT_QPA_FONTDIR", str(Path(environment.get("SystemRoot", "C:/Windows")) / "Fonts"))
    screen = evidence / "screen.json"
    screen.write_text(json.dumps({"screens": [{"name": "Owned actual Bot media", "width": 1920 * args.scale,
        "height": 1080 * args.scale, "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}), encoding="utf-8")
    environment["QT_QPA_PLATFORM"] = "offscreen:configfile=" + Path(os.path.relpath(screen, ROOT)).as_posix()
    result = None
    with local_server(app) as endpoint:
        device = threading.Thread(target=worker, args=(endpoint,))
        device.start()
        try:
            with patch.object(app, "dispatch", dispatch):
                result = subprocess.run([str(args.binary.resolve()), "--ui-business-bots-smoke", "--host", endpoint[0],
                    "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw",
                    "--device", "native-bot-video_note", "--cache-file", "", "--smoke-save-dir", str(evidence)],
                    cwd=ROOT, env=environment, capture_output=True, text=True,
                    encoding="utf-8", errors="replace", timeout=90)
        except subprocess.TimeoutExpired as exception:
            def decoded(value):
                return value.decode("utf-8", errors="replace") if isinstance(value, bytes) else value or ""
            (evidence / "desktop.log").write_text(decoded(exception.stdout) + decoded(exception.stderr), encoding="utf-8")
            raise
        finally:
            device.join(30)
            (evidence / "trace.json").write_text(json.dumps(trace, indent=2), encoding="utf-8")
            (evidence / "worker-errors.json").write_text(json.dumps(failures), encoding="utf-8")
            if result is not None:
                (evidence / "desktop.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        assert not device.is_alive(), "Owned media device did not finish"
    assert result and result.returncode == 0 and not failures, (
        result.returncode if result else None, failures, (result.stdout + result.stderr)[-2500:] if result else "")
    assert fault_seen == (args.case == "save-failure")
    assert "[bots-video-note]" in result.stdout and canonical_video_note
    restored = ServerApplication(**options, business_bot_registrations=registrations,
                                 business_bot_execution_enabled=True)
    restored_message = next(row for row in restored.state.conversations[CHAT].messages
                            if row["message_id"] == canonical_video_note["message_id"])
    assert restored_message["attachment_id"] == canonical_video_note["attachment_id"]
    restored_bytes = restored.chat_service.fetch_attachment(
        attachment_id=canonical_video_note["attachment_id"], requester_user_id="u_alice")
    assert base64.b64decode(restored_bytes.content_b64) == (assets / "canonical-video_note.bin").read_bytes()
    assert not restored.business_bots.get("u_alice")["configuration"]["bot_id"]
    frame = json.loads((evidence / "round-video-frame.json").read_text(encoding="utf-8"))
    assert frame["visible"] and frame["filename"] == canonical_video_note["filename"]
    assert frame["message_id"] == canonical_video_note["message_id"] and frame["attachment_id"] == canonical_video_note["attachment_id"]
    assert frame["mime_type"] == "video/mp4"
    assert not any(frame[key] for key in ("animated_document", "voice_document", "music_document"))
    assert frame["video_note_document"]
    assert restored_message.get("document_media") == canonical_video_note["document_media"]
    source = picture.read_bytes()
    decoded_metadata = video_note_document_from_mp4(source)
    assert decoded_metadata["width"] == decoded_metadata["height"] == 320
    assert 1000 <= decoded_metadata["duration_ms"] <= 60000
    assert decoded_metadata["duration_ms"] >= 1800, "Encoded video is shorter than its native two-second clock"
    probe = json.loads(subprocess.check_output([
        "ffprobe", "-v", "error", "-show_streams", "-of", "json", str(picture),
    ]))["streams"]
    assert len(probe) == 1 and probe[0]["codec_name"] == "h264"
    assert probe[0]["width"] == probe[0]["height"] == 320
    assert 1800 <= round(float(probe[0]["duration"]) * 1000) <= 60000
    decoded_frame = subprocess.check_output([
        "ffmpeg", "-v", "error", "-i", str(picture), "-frames:v", "1", "-f", "rawvideo",
        "-pix_fmt", "rgb24", "-",
    ])
    assert len(decoded_frame) == 320 * 320 * 3
    assert abs(decoded_frame[0] - 45) <= 8 and 102 <= decoded_frame[1] <= 197
    assert abs(decoded_frame[2] - 195) <= 8
    assert picture.read_bytes() == (assets / "canonical-video_note.bin").read_bytes() == source
    images = {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in evidence.glob("*.png")}
    assert len(images) == (8 if args.case == "save-failure" else 7), images
    proof = {"case": args.case, "theme": args.theme, "scale": args.scale,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "sdk_sha256": hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest(), "images": images,
        "canonical_video_note": canonical_video_note, "canonical_video_note_sha256": hashlib.sha256((assets / "canonical-video_note.bin").read_bytes()).hexdigest(),
        "actual_ui_send": True, "source_matches_canonical": True,
        "recording_clock_minimum_ms": 1800,
        "source_sha256": hashlib.sha256(source).hexdigest(), "decoded_metadata": decoded_metadata, "streams": probe,
        "external_decoded_frame_sha256": hashlib.sha256(decoded_frame).hexdigest(),
        "round_video_frame": frame, "sdk_exact_canonical_bytes": True, "ordinary_bot_fetch_denied": True,
        "sdk_no_general_attachment_fallback": True, "configuration_fault": fault_seen,
        "production_object_reload": True, "font_directory": environment.get("QT_QPA_FONTDIR"),
        "boundary": "Actual existing composer context action/recorder/Cancel/Send/shared Core/Python SQLite/TCP/SDK. Controlled synthetic silent320x320 frames and registry/Premium/legacy/fault fixtures explicit, no camera/microphone/physical output/playback/fullformats acceptance. Recorded finished bytes==canonical owner==SDK; original document VideoNote unknown0 retained independently from parsed MP4 and ffprobe/ffmpeg decoded dimensions/duration/frame. Existing circular message bubble and real viewer decoded pixels, preserved compose draft, revoke and object reconstruction checked. Object reconstruction is not new service PID; API separately verifies process durability. Candidate Python/SDK may use actualApp explicitly. Current images need actual viewing, fullpages/platforms/systemintegration/whole stages1/2 stayopen."}

    (evidence / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
    print("[ok] actual native Bot video_note reads", args.case, args.theme, args.scale, flush=True)
    return proof


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--case", choices=("normal", "read-only", "legacy", "save-failure"), default="normal")
    run_case(parser.parse_args())


if __name__ == "__main__":
    main()
