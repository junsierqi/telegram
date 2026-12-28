"""Run actual voice-template controls with fixture capture and real service/audio."""
from __future__ import annotations

import argparse
from copy import deepcopy
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch
import wave

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))

from scripts._desktop_runtime import require_qt_core
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services.document_media import voice_document_from_wav
from server.server.services.quick_reply_media import MEDIA_FEATURE


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), required=True)
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--case", choices=("normal", "retry", "replay", "close", "retired", "nonpremium"), default="normal")
    args = parser.parse_args()
    assert args.binary.is_file()
    require_qt_core(args.qt_bin)
    output = args.evidence_dir.resolve()
    output.mkdir(parents=True, exist_ok=True)
    identifier = "local:30100000-0000-4000-8000-000000000101"
    (output / "template-voice-input.json").write_text(json.dumps({
        "case": args.case, "id": identifier, "theme": args.theme, "scale": args.scale,
    }) + "\n", newline="\n")
    binary_hash = hashlib.sha256(args.binary.read_bytes()).hexdigest()
    with tempfile.TemporaryDirectory(prefix="native-template-voice-", dir=REPO / "artifacts") as directory:
        root = Path(directory)
        storage = {"db_file": str(root / "state.sqlite"), "attachment_dir": str(root / "blobs")}
        app = ServerApplication(**storage)
        app.state.account_features["u_alice"] = {"premium": args.case != "nonpremium", "preserved": "voice owner marker"}
        app.state.save_runtime_state()
        original_messages = {key: len(value.messages) for key, value in app.state.conversations.items()}
        media_reads = []
        mark_media_read = app.chat_service.mark_message_media_read

        def record_media_read(*values, **options):
            media_reads.append((values, options))
            return mark_media_read(*values, **options)

        app.chat_service.mark_message_media_read = record_media_read
        complete = app.quick_replies.complete_media_upload
        attempts = []

        def controlled(*values, **options):
            if options.get("kind") != "voice":
                return complete(*values, **options)
            content = values[4]
            document = voice_document_from_wav(content)
            with wave.open(io.BytesIO(content), "rb") as audio:
                actual_ms = audio.getnframes() * 1000 // audio.getframerate()
            assert document["duration_ms"] == actual_ms and actual_ms >= 1000
            attempt = {"key_sha256": hashlib.sha256(values[2].encode()).hexdigest(),
                       "size_bytes": len(content), "sha256": hashlib.sha256(content).hexdigest(),
                       "document": document, "committed": False}
            attempts.append(attempt)
            if args.case == "retry" and len(attempts) == 1:
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned native voice save fault")):
                    return complete(*values, **options)
            result = complete(*values, **options)
            attempt["committed"] = True
            attempt["uploaded_voice_id"] = result["uploaded_voice_id"]
            attempt["replayed"] = result["replayed"]
            if args.case in ("close", "retired") and len(attempts) == 1:
                (output / "voice-committed").write_text("ready", newline="\n")
                deadline = time.monotonic() + 20
                while not (output / "voice-release").is_file() and time.monotonic() < deadline:
                    time.sleep(0.01)
                assert (output / "voice-release").read_text() == "release", "Native voice release barrier timed out"
            return result

        app.quick_replies.complete_media_upload = controlled
        dropped = []

        def configure(server):
            if args.case == "replay":
                dropped.append(drop_first_reply(server, lambda message:
                    message.get("type") == "quick_reply_response"
                    and bool(message.get("payload", {}).get("uploaded_voice_id")), "uploaded_voice_id"))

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
        screen.write_text(json.dumps({"screens": [{"name": "Template voice acceptance",
            "width": 1920 * args.scale, "height": 1080 * args.scale,
            "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}), encoding="utf-8")
        env["QT_QPA_PLATFORM"] = "offscreen:configfile=" + screen.relative_to(REPO).as_posix()
        env["QT_SCALE_FACTOR"] = str(args.scale)
        env.pop("QT_SCREEN_SCALE_FACTORS", None)
        with local_server(app, configure) as endpoint:
            command = [str(args.binary.resolve()), "--ui-template-voice-smoke", "--host", "127.0.0.1",
                       "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "template-voice-native", "--cache-file", "", "--smoke-save-dir", str(output)]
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
            assert process.returncode == 0, "Actual native voice-template workflow failed"
            assert "compile=6.11.3 runtime=6.11.3" in transcript
            assert f"[voice-template] theme={args.theme} scale={args.scale}" in transcript
            assert {key: len(value.messages) for key, value in app.state.conversations.items()} == original_messages
            assert not media_reads, "Private template playback wrote ordinary-message media receipts"
            assert app.state.account_features["u_alice"]["preserved"] == "voice owner marker"
            assets = app.state.account_features["u_alice"].get(MEDIA_FEATURE, {})
            if args.case == "nonpremium":
                assert not attempts and not assets
            elif args.case in ("close", "retired"):
                assert len(attempts) == 1 and len(assets) == 1
                assert attempts[0]["committed"] and not attempts[0]["replayed"]
            else:
                assert len(attempts) == (2 if args.case in ("retry", "replay") else 1)
                assert not assets, "Native confirmed delete retained private voice assets"
                assert attempts[-1]["committed"]
                if args.case in ("retry", "replay"):
                    assert attempts[0]["key_sha256"] == attempts[1]["key_sha256"]
                    assert attempts[0]["sha256"] == attempts[1]["sha256"]
                if args.case == "replay":
                    assert len(dropped) == 1 and len(dropped[0]) == 1 and attempts[-1]["replayed"]
                    assert attempts[0]["uploaded_voice_id"] == attempts[1]["uploaded_voice_id"]
            saved = deepcopy(app.state.account_features["u_alice"])
        restored = ServerApplication(**storage)
        assert restored.state.account_features["u_alice"] == saved
        proof = {"passed": True, "case": args.case, "theme": args.theme, "scale": args.scale,
                 "binary_sha256": binary_hash, "qt": ["6.11.3", "6.11.3"],
                 "actual_theme_and_scale_asserted": True,
                 "process_timeout_seconds": 60, "process_elapsed_seconds": elapsed,
                 "capture": "explicit deterministic existing VoiceCapture fixture; no microphone hardware claim",
                 "actual_decode_playback": args.case not in ("close", "retired", "nonpremium"),
                 "attempts": attempts, "no_ordinary_message_written": True,
                 "no_ordinary_media_read_receipt": True,
                 "sqlite_reconstruction": True, "remaining_private_voices": len(assets),
                 "manual_confirmation_delete": args.case not in ("close", "retired", "nonpremium")}
        (output / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", newline="\n")
        print("[ok ] native voice template", args.case, "real service/audio, scoped fixture capture and SQLite")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
