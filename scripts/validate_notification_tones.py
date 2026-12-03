"""Verify real owned notification audio, policy references and durable catalogue data."""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.notification_tones import NotificationToneLimits
from server.server.protocol import ErrorCode, ServiceError
from server.server.protocol import MessageType as T
from server.server.services.notification_audio import NotificationAudioDecoder
from server.server.services.push_dispatch import FCMHttpTransport


def audio_fixture(frequency: int = 880, duration: float = .3, *, voice: bool = False) -> bytes:
    executable = shutil.which("ffmpeg")
    assert executable, "Real notification audio validation requires FFmpeg on PATH"
    return subprocess.run([
        executable, "-v", "error", "-f", "lavfi", "-i",
        f"sine=frequency={frequency}:sample_rate=16000:duration={duration}",
        "-ac", "1", "-c:a", "libopus" if voice else "libmp3lame", "-b:a", "16k",
        "-f", "ogg" if voice else "mp3", "pipe:1",
    ], capture_output=True, timeout=15, check=True).stdout


def upload(peer: Peer, content: bytes, file_name: str = "owned.mp3") -> dict:
    result = peer.request(T.NOTIFICATION_TONE_UPLOAD_REQUEST, {
        "file_name": file_name, "mime_type": "audio/mpeg", "content_b64": base64.b64encode(content).decode(),
    })
    assert result["type"] == "notification_tone_response", result["payload"].get("code")
    return result["payload"]


def reject(peer: Peer, kind: T, payload: dict, code: str) -> None:
    result = peer.request(kind, payload)
    assert result["type"] == "error" and result["payload"]["code"] == code, result["type"]


def flush(peer: Peer) -> list[dict]:
    response = peer.request(T.NOTIFICATION_TONES_LIST_REQUEST, {})
    assert response["type"] == "notification_tones_response"
    events = [item for item in peer.pending
              if item["type"] in ("notification_tones_changed", "notification_rules_changed")]
    peer.pending.clear()
    return events


def send_voice(peer: Peer, content: bytes) -> dict:
    result = peer.request(T.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST, {
        "conversation_id": "conv_alice_bob", "filename": "voice.ogg", "mime_type": "audio/ogg",
        "total_size_bytes": len(content),
        "options": {"document_media": {"kind": "voice", "width": 0, "height": 0, "duration_ms": 400}},
    })
    assert result["type"] == "attachment_upload_init_response"
    identifier = result["payload"]["upload_id"]
    assert peer.request(T.ATTACHMENT_UPLOAD_CHUNK_REQUEST, {
        "upload_id": identifier, "sequence": 0, "content_b64": base64.b64encode(content).decode(),
    })["type"] == "attachment_upload_chunk_ack"
    result = peer.request(T.ATTACHMENT_UPLOAD_COMPLETE_REQUEST, {"upload_id": identifier, "caption": "Owned voice"})
    assert result["type"] == "message_deliver"
    return result["payload"]


def verify(**storage) -> None:
    content = (ROOT / "scripts/fixtures/notification-tone-short.mp3").read_bytes()
    alternative = (ROOT / "client/src/app_desktop/assets/application/notifications/msg_incoming.mp3").read_bytes()
    with tempfile.TemporaryDirectory(prefix="owned-notification-tone-blobs-") as temporary:
        folder = Path(temporary)
        config = {**storage, "attachment_dir": str(folder), "notification_tone_limits": NotificationToneLimits(max_saved_count=2)}
        app = ServerApplication(**config)
        with local_server(app) as address, Peer(address) as alice, Peer(address) as bob, Peer(address) as companion:
            alice.login("alice")
            bob.login("bob")
            signed = companion.request(T.LOGIN_REQUEST, {
                "username": "alice", "password": "alice_pw", "device_id": "owned-tone-companion",
            })["payload"]
            companion.credential, companion.actor = signed["session_id"], signed["user_id"]
            initial = alice.request(T.NOTIFICATION_TONES_LIST_REQUEST, {})["payload"]
            assert initial == {"revision": 0, "tones": [], "upload_available": True,
                               "limits": {"max_size_bytes": 102400, "max_duration_ms": 5000, "max_saved_count": 2}}
            first = upload(alice, content)
            tone = first["tone"]["tone_id"]
            assert first["catalog"]["revision"] == 1 and first["tone"]["sha256"] == hashlib.sha256(content).hexdigest()
            assert 0 < first["tone"]["duration_ms"] <= 5000
            assert first["tone"]["size_bytes"] == len(content)
            fetched = alice.request(T.NOTIFICATION_TONE_GET_REQUEST, {"tone_id": tone})["payload"]
            assert base64.b64decode(fetched["content_b64"]) == content
            blob = folder / app.state.notification_tones[tone].storage_key
            blob.write_bytes(b"corrupt owned media")
            reject(alice, T.NOTIFICATION_TONE_GET_REQUEST, {"tone_id": tone}, "notification_tone_not_found")
            blob.write_bytes(content)
            assert alice.request(T.NOTIFICATION_TONE_GET_REQUEST, {"tone_id": tone})["payload"] == fetched
            assert companion.request(T.NOTIFICATION_TONES_LIST_REQUEST, {})["payload"] == first["catalog"]
            assert len(flush(companion)) == 1
            assert not flush(bob), "Owned catalogue update leaked to another account"
            reject(bob, T.NOTIFICATION_TONE_GET_REQUEST, {"tone_id": tone}, "notification_tone_not_found")
            absent = bob.request(T.NOTIFICATION_TONE_DELETE_REQUEST, {"tone_id": tone})
            assert absent["payload"]["revision"] == 0 and tone in app.state.notification_tones
            assert upload(alice, content)["tone"]["tone_id"] == tone and not flush(companion)

            before = deepcopy(app.state.notification_tones), deepcopy(app.state.account_settings), set(folder.iterdir())

            def fail_added_tone():
                assert len(app.state.notification_tones) == len(before[0]) + 1
                raise OSError("Owned changed-state catalogue write failure")

            with patch.object(app.state, "save_runtime_state", side_effect=fail_added_tone):
                reject(alice, T.NOTIFICATION_TONE_UPLOAD_REQUEST, {
                    "file_name": "alternative.mp3", "mime_type": "audio/mpeg",
                    "content_b64": base64.b64encode(alternative).decode(),
                }, "notification_tone_unavailable")
            assert (app.state.notification_tones, app.state.account_settings, set(folder.iterdir())) == before
            assert not flush(companion)
            second = upload(alice, alternative, "alternative.mp3")
            assert second["catalog"]["revision"] == 2
            reject(alice, T.NOTIFICATION_TONE_UPLOAD_REQUEST, {
                "file_name": "third.mp3", "mime_type": "audio/mpeg",
                "content_b64": base64.b64encode(audio_fixture()).decode(),
            }, "notification_tone_limit")
            for file_name, mime, encoded, code in [
                ("../escape.mp3", "audio/mpeg", base64.b64encode(content).decode(), "notification_tone_invalid"),
                ("invalid.mp3", "audio/mpeg", "not base64", "notification_tone_invalid"),
                ("invalid.mp3", "image/png", base64.b64encode(content).decode(), "notification_tone_invalid"),
                ("invalid.mp3", "audio/mpeg", base64.b64encode(b"invalid media").decode(), "notification_tone_invalid"),
                ("large.mp3", "audio/mpeg", base64.b64encode(b"x" * 102401).decode(), "notification_tone_too_big"),
                ("long.mp3", "audio/mpeg", base64.b64encode(audio_fixture(duration=6)).decode(), "notification_tone_too_long"),
            ]:
                reject(alice, T.NOTIFICATION_TONE_UPLOAD_REQUEST, {
                    "file_name": file_name, "mime_type": mime, "content_b64": encoded,
                }, code)

            rules = alice.request(T.NOTIFICATION_RULES_UPDATE_REQUEST, {
                "revision": 0, "category": "private", "category_sound_enabled": True, "category_tone_id": tone,
            })["payload"]
            assert rules["category_tones"] == {"private": tone}
            entry = {"conversation_id": "conv_alice_bob", "muted_until_ms": 0, "sound_enabled": True,
                     "inherit_sound": False, "preview_enabled": True, "tone_id": tone}
            rules = alice.request(T.NOTIFICATION_RULES_UPDATE_REQUEST, {"revision": 1, "exceptions": [entry]})["payload"]
            assert rules["exceptions"][0]["tone_id"] == tone
            legacy = {key: value for key, value in entry.items() if key != "tone_id"}
            legacy["preview_enabled"] = False
            rules = alice.request(T.NOTIFICATION_RULES_UPDATE_REQUEST, {"revision": 2, "exceptions": [legacy]})["payload"]
            assert rules["exceptions"][0]["tone_id"] == tone, "Unrelated legacy edit discarded selected sound"
            app.push_token_service.register("u_alice", "owned-tone-queue", "fcm", "owned-tone-token")
            with patch.object(app.presence_service, "is_user_online", return_value=False):
                app._enqueue_mock_pushes_for_offline_recipients(
                    conversation_id="conv_alice_bob", sender_user_id="u_bob", body_summary="Private audio text")
            delivery, = app.push_token_service.drain_pending()
            assert delivery.sound_enabled and delivery.tone_id == tone and delivery.body_summary == "New message"
            transport = FCMHttpTransport(dry_run=True)
            assert transport.send([delivery])[0].success
            assert transport.dry_run_payloads[0]["message"]["data"]["tone_id"] == tone
            reject(bob, T.NOTIFICATION_RULES_UPDATE_REQUEST, {
                "revision": 0, "category": "private", "category_tone_id": tone,
            }, "notification_tone_not_found")
            flush(companion)
            before = deepcopy(app.state.notification_tones), deepcopy(app.state.account_settings), set(folder.iterdir())

            def fail_removed_tone():
                assert tone not in app.state.notification_tones
                assert "private" not in app.state.account_settings["u_alice"]["notification_rules"]["category_tones"]
                raise OSError("Owned coupled tone deletion failure")

            with patch.object(app.state, "save_runtime_state", side_effect=fail_removed_tone):
                reject(alice, T.NOTIFICATION_TONE_DELETE_REQUEST, {"tone_id": tone}, "notification_tone_unavailable")
            assert (app.state.notification_tones, app.state.account_settings, set(folder.iterdir())) == before
            assert not flush(companion)
            assert alice.request(T.NOTIFICATION_TONE_DELETE_REQUEST, {"tone_id": tone})["payload"]["revision"] == 3
            reset = alice.request(T.NOTIFICATION_RULES_GET_REQUEST, {})["payload"]
            assert reset["revision"] == 4 and "category_tones" not in reset
            assert "tone_id" not in reset["exceptions"][0] and reset["exceptions"][0]["sound_enabled"]
            with patch.object(app.presence_service, "is_user_online", return_value=False):
                app._enqueue_mock_pushes_for_offline_recipients(
                    conversation_id="conv_alice_bob", sender_user_id="u_bob", body_summary="Private audio text")
            delivery, = app.push_token_service.drain_pending()
            assert delivery.sound_enabled and delivery.tone_id == ""
            transport.send([delivery])
            assert "tone_id" not in transport.dry_run_payloads[-1]["message"]["data"]
            assert {item["type"] for item in flush(companion)} == {"notification_tones_changed", "notification_rules_changed"}
            assert alice.request(T.NOTIFICATION_TONE_DELETE_REQUEST, {"tone_id": tone})["payload"]["revision"] == 3

            voice = send_voice(alice, audio_fixture(duration=.4, voice=True))
            source = {"conversation_id": "conv_alice_bob", "message_id": voice["message_id"]}
            saved = alice.request(T.NOTIFICATION_TONE_SAVE_REQUEST, source)
            assert saved["type"] == "notification_tone_response", saved["payload"].get("code")
            voice_tone = saved["payload"]["tone"]["tone_id"]
            assert saved["payload"]["tone"]["mime_type"] == "audio/ogg"
            assert alice.request(T.NOTIFICATION_TONE_SAVE_REQUEST, source)["payload"]["tone"]["tone_id"] == voice_tone
            other = bob.request(T.NOTIFICATION_TONE_SAVE_REQUEST, source)
            assert other["type"] == "notification_tone_response" and other["payload"]["tone"]["tone_id"] != voice_tone
            record = next(row for row in app.state.conversations["conv_alice_bob"].messages if row["message_id"] == voice["message_id"])
            record["expires_at_ms"] = 9_000_000_000_000
            assert alice.request(T.NOTIFICATION_TONE_SAVE_REQUEST, source)["payload"]["tone"]["tone_id"] == voice_tone
            record["expires_at_ms"] = 1
            reject(alice, T.NOTIFICATION_TONE_SAVE_REQUEST, source, "notification_tone_invalid")
            record.pop("expires_at_ms")
            record["ttl_seconds"] = 5
            reject(alice, T.NOTIFICATION_TONE_SAVE_REQUEST, source, "notification_tone_invalid")
            record.pop("ttl_seconds")
            exported = alice.request(T.ACCOUNT_EXPORT_REQUEST, {})
            assert exported["type"] == "account_export_response"
            assert {item["tone_id"] for item in exported["payload"]["notification_tones"]} == {
                item.tone_id for item in app.state.notification_tones.values() if item.user_id == "u_alice"}

        restored = ServerApplication(**config)
        assert restored.state.notification_tones == app.state.notification_tones
        assert restored.notification_rules.get("u_alice") == app.notification_rules.get("u_alice")
        with local_server(restored) as address, Peer(address) as alice:
            alice.login("alice")
            own_keys = {item.storage_key for item in restored.state.notification_tones.values() if item.user_id == "u_alice"}
            bob_tones = {key: item for key, item in restored.state.notification_tones.items() if item.user_id == "u_bob"}
            before_tones = dict(restored.state.notification_tones)
            with patch.object(restored.state, "save_runtime_state", side_effect=OSError("Owned account deletion failure")):
                reject(alice, T.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"}, "unknown")
            assert "u_alice" in restored.state.users and restored.state.notification_tones == before_tones
            assert all((folder / key).is_file() for key in own_keys)
            assert ServerApplication(**config).state.notification_tones == before_tones
            deleted = alice.request(T.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
            assert deleted["type"] == "account_delete_response"
            assert restored.state.notification_tones == bob_tones
            assert all(not (folder / key).exists() for key in own_keys)
            assert all((folder / item.storage_key).exists() for item in bob_tones.values())
        assert ServerApplication(**config).state.notification_tones == bob_tones
    print("[ok] actual custom tone TCP/audio/blob/owner/limits/policy/rollback/voice/lifecycle/reload")


def verify_sdk(binary: Path, **storage) -> None:
    with tempfile.TemporaryDirectory(prefix="owned-sdk-tone-blobs-") as temporary:
        config = {**storage, "attachment_dir": temporary}
        app = ServerApplication(**config)
        with local_server(app) as address, Peer(address) as owner:
            owner.login("alice")
            voice = send_voice(owner, audio_fixture(duration=.4, voice=True))
            result = subprocess.run([
                str(binary.resolve()), address[0], str(address[1]),
                str(ROOT / "scripts/fixtures/notification-tone-short.mp3"), voice["message_id"],
            ], capture_output=True, text=True, timeout=60)
            assert result.returncode == 0, result.stdout + result.stderr
            assert "actual Qt-free custom tone catalogue/RPC/bytes/push/owner/rules/voice ok" in result.stdout
        restored = ServerApplication(**config)
        assert not restored.state.notification_tones
        assert restored.notification_tones.list("u_alice")["revision"] == 4
        rules = restored.notification_rules.get("u_alice")
        assert rules["revision"] == 6 and "category_tones" not in rules
        assert "tone_id" not in rules["exceptions"][0]
    print("[ok] actual Qt-free custom tone catalogue/RPC/bytes/push/owner/rules/voice and reload")


def verify_decoder_failures() -> None:
    limits = NotificationToneLimits()
    content = (ROOT / "scripts/fixtures/notification-tone-short.mp3").read_bytes()
    decoder = NotificationAudioDecoder()
    assert decoder.available
    for failure in (subprocess.TimeoutExpired("owned-decoder", 1), OSError("owned decoder unavailable")):
        with patch("server.server.services.notification_audio.subprocess.run", side_effect=failure) as run:
            try:
                decoder.duration_ms(content, "audio/mpeg", limits)
                raise AssertionError("Failed audio decoding reported success")
            except ServiceError as error:
                assert error.code == ErrorCode.NOTIFICATION_TONE_UNAVAILABLE
            command = run.call_args.args[0]
            assert command[command.index("-protocol_whitelist") + 1] == "pipe"
            assert run.call_args.kwargs["timeout"] == 5.0
            assert "shell" not in run.call_args.kwargs
    unavailable = NotificationAudioDecoder("owned-notification-decoder-does-not-exist")
    assert not unavailable.available
    try:
        unavailable.duration_ms(content, "audio/mpeg", limits)
        raise AssertionError("Missing decoder reported success")
    except ServiceError as error:
        assert error.code == ErrorCode.NOTIFICATION_TONE_UNAVAILABLE
    app = ServerApplication()
    assert not app.notification_tones.list("u_alice")["upload_available"]
    with tempfile.TemporaryDirectory(prefix="tone-decoder-unavailable-") as temporary:
        app = ServerApplication(attachment_dir=temporary,
                                notification_audio_decoder="owned-notification-decoder-does-not-exist")
        assert not app.notification_tones.list("u_alice")["upload_available"]
    print("[ok] decoder timeout/unavailable/no-shell/pipe-only and missing blob-store capability")


def verify_concurrent_uploads() -> None:
    content = (ROOT / "scripts/fixtures/notification-tone-short.mp3").read_bytes()
    encoded = base64.b64encode(content).decode("ascii")
    with tempfile.TemporaryDirectory(prefix="tone-concurrent-uploads-") as temporary:
        config = {"db_file": str(Path(temporary) / "state.sqlite3"),
                  "attachment_dir": str(Path(temporary) / "blobs"),
                  "notification_tone_limits": NotificationToneLimits(max_saved_count=1)}
        app = ServerApplication(**config)
        with ThreadPoolExecutor(max_workers=3) as pool:
            results = list(pool.map(lambda _: app.notification_tones.upload(
                "u_alice", "same.mp3", "audio/mpeg", encoded), range(3)))
        assert len({result[0]["tone"]["tone_id"] for result in results}) == 1
        assert sum(changed for _, changed in results) == 1
        assert app.notification_tones.list("u_alice")["revision"] == 1
        assert len(list((Path(temporary) / "blobs").iterdir())) == 1
        restored = ServerApplication(**config)
        assert restored.state.notification_tones == app.state.notification_tones
    print("[ok] concurrent actual decoder uploads deduplicate once at the quota boundary and survive reload")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_NOTIFICATION_TONES_TEST_BINARY"))
    args = parser.parse_args()
    verify_decoder_failures()
    verify_concurrent_uploads()
    with tempfile.TemporaryDirectory(prefix="notification-tone-state-") as temporary:
        for name, key, suffix in (("JSON", "state_file", ".json"), ("SQLite", "db_file", ".sqlite3")):
            verify(**{key: str(Path(temporary) / ("tones" + suffix))})
            print("[ok]", name, "owned custom tone chain")
            if args.binary:
                verify_sdk(args.binary, **{key: str(Path(temporary) / ("sdk-tones" + suffix))})
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
