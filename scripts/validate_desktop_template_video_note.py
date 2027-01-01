"""Run actual video-note-template controls with fixture capture and real service/video."""
from __future__ import annotations

import argparse
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))

from scripts._desktop_runtime import require_qt_core
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.services.document_media import video_note_document_from_mp4
from server.server.services.quick_reply_media import MEDIA_FEATURE


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), required=True)
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--case", choices=("normal", "retry", "replay", "close", "retired", "nonpremium"), default="normal")
    parser.add_argument("--fail-media-fetch", action="store_true")
    args = parser.parse_args()
    assert not args.fail_media_fetch or args.case == "normal"
    assert args.binary.is_file()
    require_qt_core(args.qt_bin)
    output = args.evidence_dir.resolve()
    output.mkdir(parents=True, exist_ok=True)
    identifier = "local:30200000-0000-4000-8000-000000000101"
    (output / "template-video-note-input.json").write_text(json.dumps({
        "case": args.case, "id": identifier, "theme": args.theme, "scale": args.scale,
        "fail_media_fetch": args.fail_media_fetch,
    }) + "\n", newline="\n")
    binary_hash = hashlib.sha256(args.binary.read_bytes()).hexdigest()
    with tempfile.TemporaryDirectory(prefix="native-template-video-note-", dir=REPO / "artifacts") as directory:
        root = Path(directory)
        storage = {"db_file": str(root / "state.sqlite"), "attachment_dir": str(root / "blobs")}
        app = ServerApplication(**storage)
        app.state.account_features["u_alice"] = {"premium": args.case != "nonpremium", "preserved": "round video owner marker"}
        app.state.save_runtime_state()
        original_messages = {key: len(value.messages) for key, value in app.state.conversations.items()}
        media_reads = []
        mark_media_read = app.chat_service.mark_message_media_read

        def record_media_read(*values, **options):
            media_reads.append((values, options))
            return mark_media_read(*values, **options)

        app.chat_service.mark_message_media_read = record_media_read
        fetch_media = app.quick_reply_media.fetch
        media_fetches = []

        def controlled_fetch(actor, attachment_id):
            result = fetch_media(actor, attachment_id)
            if result is not None:
                failed = args.fail_media_fetch and len(media_fetches) == 1
                media_fetches.append({"actor": actor, "attachment_id": attachment_id, "failed": failed})
                if failed:
                    raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
            return result

        app.quick_reply_media.fetch = controlled_fetch
        complete = app.quick_replies.complete_media_upload
        attempts = []

        def controlled(*values, **options):
            if options.get("kind") != "video_note":
                return complete(*values, **options)
            content = values[4]
            document = video_note_document_from_mp4(content)
            (output / "actual-template-recording-metadata.json").write_text(
                json.dumps(document, indent=2) + "\n", encoding="utf-8")
            assert document["width"] == document["height"] == 320
            assert 1000 <= document["duration_ms"] <= 60000
            assert document["duration_ms"] >= 1800, "Encoded video is shorter than its native two-second clock"
            (output / "actual-template-recording.mp4").write_bytes(content)
            attempt = {"key_sha256": hashlib.sha256(values[2].encode()).hexdigest(),
                       "size_bytes": len(content), "sha256": hashlib.sha256(content).hexdigest(),
                       "document": document, "committed": False}
            attempts.append(attempt)
            if args.case == "retry" and len(attempts) == 1:
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned native round video save fault")):
                    return complete(*values, **options)
            result = complete(*values, **options)
            attempt["committed"] = True
            attempt["uploaded_video_note_id"] = result["uploaded_video_note_id"]
            attempt["replayed"] = result["replayed"]
            if args.case in ("close", "retired") and len(attempts) == 1:
                (output / "video-note-committed").write_text("ready", newline="\n")
                deadline = time.monotonic() + 20
                while not (output / "video-note-release").is_file() and time.monotonic() < deadline:
                    time.sleep(0.01)
                assert (output / "video-note-release").read_text() == "release", "Native round video release barrier timed out"
            return result

        app.quick_replies.complete_media_upload = controlled
        dropped = []

        def configure(server):
            if args.case == "replay":
                dropped.append(drop_first_reply(server, lambda message:
                    message.get("type") == "quick_reply_response"
                    and bool(message.get("payload", {}).get("uploaded_video_note_id")), "uploaded_video_note_id"))

        preferences = output / "Telegram-like"
        preferences.mkdir()
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n", encoding="utf-8")
        env = os.environ.copy()
        env["XDG_CONFIG_HOME"] = env["APPDATA"] = env["LOCALAPPDATA"] = str(root)
        env["PATH"] = str(args.qt_bin.resolve()) + os.pathsep + env.get("PATH", "")
        env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
        env["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
        screen = root / "screens.json"
        screen.write_text(json.dumps({"screens": [{"name": "Template round video acceptance",
            "width": 1920 * args.scale, "height": 1080 * args.scale,
            "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}), encoding="utf-8")
        env["QT_QPA_PLATFORM"] = "offscreen:configfile=" + screen.relative_to(REPO).as_posix()
        env["QT_SCALE_FACTOR"] = str(args.scale)
        env.pop("QT_SCREEN_SCALE_FACTORS", None)
        with local_server(app, configure) as endpoint:
            command = [str(args.binary.resolve()), "--ui-template-video-note-smoke", "--host", "127.0.0.1",
                       "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "template-video-note-native", "--cache-file", "", "--smoke-save-dir", str(output)]
            start = time.monotonic()
            try:
                process = subprocess.run(command, cwd=REPO, env=env, text=True, capture_output=True, timeout=60)
            except subprocess.TimeoutExpired as error:
                text = error.stdout or b""
                if isinstance(text, bytes):
                    text = text.decode("utf-8", errors="replace")
                errors = error.stderr or b""
                if isinstance(errors, bytes):
                    errors = errors.decode("utf-8", errors="replace")
                text += errors
                (output / "native-timeout.log").write_text(text, encoding="utf-8")
                (output / "attempts.json").write_text(json.dumps(attempts, indent=2) + "\n", newline="\n")
                print(text, end="")
                raise
            elapsed = time.monotonic() - start
            transcript = process.stdout + process.stderr
            (output / "native.log").write_text(transcript, encoding="utf-8")
            (output / "attempts.json").write_text(json.dumps(attempts, indent=2) + "\n", newline="\n")
            print(transcript, end="")
            (output / "media-fetches.json").write_text(json.dumps(media_fetches, indent=2) + "\n", newline="\n")
            assert process.returncode == 0, "Actual native video-note-template workflow failed"
            if args.fail_media_fetch:
                assert len(media_fetches) >= 3 and sum(item["failed"] for item in media_fetches) == 1
                assert media_fetches[1]["failed"] and not media_fetches[2]["failed"]
                assert len({item["attachment_id"] for item in media_fetches[:3]}) == 1
                assert all(item["actor"] == "u_alice" for item in media_fetches)
            assert "compile=6.11.3 runtime=6.11.3" in transcript
            assert f"[video-note-template] theme={args.theme} scale={args.scale}" in transcript
            assert {key: len(value.messages) for key, value in app.state.conversations.items()} == original_messages
            assert not media_reads, "Private template playback wrote ordinary-message media receipts"
            assert app.state.account_features["u_alice"]["preserved"] == "round video owner marker"
            assets = app.state.account_features["u_alice"].get(MEDIA_FEATURE, {})
            if args.case == "nonpremium":
                assert not attempts and not assets
            elif args.case in ("close", "retired"):
                assert len(attempts) == 1 and len(assets) == 1
                assert attempts[0]["committed"] and not attempts[0]["replayed"]
            else:
                assert len(attempts) == (2 if args.case in ("retry", "replay") else 1)
                assert not assets, "Native confirmed delete retained private round video assets"
                assert attempts[-1]["committed"]
                if args.case in ("retry", "replay"):
                    assert attempts[0]["key_sha256"] == attempts[1]["key_sha256"]
                    assert attempts[0]["sha256"] == attempts[1]["sha256"]
                if args.case == "replay":
                    assert len(dropped) == 1 and len(dropped[0]) == 1 and attempts[-1]["replayed"]
                    assert attempts[0]["uploaded_video_note_id"] == attempts[1]["uploaded_video_note_id"]
            saved = deepcopy(app.state.account_features["u_alice"])
        restored = ServerApplication(**storage)
        assert restored.state.account_features["u_alice"] == saved
        recorded_duration_ms = None
        if args.case != "nonpremium":
            streams = json.loads(subprocess.check_output([
                "ffprobe", "-v", "error", "-show_streams", "-of", "json",
                str(output / "actual-template-recording.mp4"),
            ], timeout=15))["streams"]
            assert len(streams) == 1 and streams[0]["codec_name"] == "h264"
            assert streams[0]["width"] == streams[0]["height"] == 320
            recorded_duration_ms = round(float(streams[0]["duration"]) * 1000)
            assert 1800 <= recorded_duration_ms <= 60000
        proof = {"passed": True, "case": args.case, "theme": args.theme, "scale": args.scale,
                 "binary_sha256": binary_hash, "qt": ["6.11.3", "6.11.3"],
                 "actual_theme_and_scale_asserted": True,
                 "recorded_video_duration_ms": recorded_duration_ms,
                 "recording_clock_minimum_ms": 1800,
                 "process_timeout_seconds": 60, "process_elapsed_seconds": elapsed,
                 "capture": "explicit deterministic existing VideoNoteCapture fixture with real MP4 encoding; no camera/microphone hardware claim",
                 "actual_decode_playback": args.case not in ("close", "retired", "nonpremium"),
                 "attempts": attempts, "media_fetches": media_fetches,
                 "single_click_media_retry": args.fail_media_fetch,
                 "no_ordinary_message_written": True,
                 "no_ordinary_media_read_receipt": True,
                 "sqlite_reconstruction": True, "remaining_private_video_notes": len(assets),
                 "manual_confirmation_delete": args.case not in ("close", "retired", "nonpremium")}
        (output / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", newline="\n")
        print("[ok ] native round video template", args.case, "real service/video, scoped fixture capture and SQLite")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
