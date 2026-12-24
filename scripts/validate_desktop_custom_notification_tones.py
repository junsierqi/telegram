"""Exercise native custom sound upload, preview, draft save and account readback."""
from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from scripts.validate_notification_tones import audio_fixture, send_voice


CASES = ("success", "upload-failure", "save-failure", "delete", "delete-failure", "closed", "stale", "covered", "catalog-late")
DESKTOP_INPUTS = (
    "client/src/app_desktop/main.cpp",
    "client/src/app_desktop/notifications/notification_sound_player.cpp",
    "client/src/app_desktop/notifications/notification_sound_player.h",
    "client/src/app_desktop/notifications/notification_volume_settings.cpp",
    "client/src/app_desktop/tests/custom_notification_tones_smoke.cpp",
    "client/src/app_desktop/tests/custom_notification_tones_smoke.h",
    "client/src/backend/backend_models.h",
    "client/src/backend/chat_backend.h",
    "client/src/transport/control_plane_client.cpp",
    "client/src/transport/control_plane_client.h",
    "client/cmake/DesktopApplication.cmake",
    "shared/include/shared/protocol/errors.h",
)
SERVICE_INPUTS = (
    "server/server/app.py", "server/server/protocol.py", "server/server/state.py",
    "server/server/repositories.py", "server/server/notification_tones.py",
    "server/server/services/notification_tones.py", "server/server/services/notification_audio.py",
    "server/server/services/notification_rules.py", "server/server/services/account_lifecycle.py",
)


def verify(binary: Path, qt_bin: Path | None, evidence: Path, theme: str, scenario: str) -> None:
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns for name in DESKTOP_INPUTS), \
        "Rebuild the native custom notification sound inputs"
    source_hashes = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest()
                     for name in (*DESKTOP_INPUTS, *SERVICE_INPUTS)}
    evidence.mkdir(parents=True, exist_ok=True)
    fixture = ROOT / "scripts/fixtures/notification-tone-short.mp3"
    digest = hashlib.sha256(fixture.read_bytes()).hexdigest()
    with tempfile.TemporaryDirectory(prefix="desktop-custom-notification-tones-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        preferences = capture / "Telegram-like"
        preferences.mkdir(parents=True)
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
            encoding="utf-8",
        )
        (capture / "custom-notification-tones-input.json").write_text(
            json.dumps({"fixture": str(fixture), "sha256": digest, "case": scenario}), encoding="utf-8",
        )
        config = {"db_file": str(folder / "service.sqlite3"), "attachment_dir": str(folder / "blobs")}
        app = ServerApplication(**config)
        original_dispatch = app.dispatch
        failed = False
        requests = []
        replacement_metadata_release = threading.Event()
        replacement_metadata: list[dict[str, bool]] = []

        def observed_dispatch(message, **options):
            nonlocal failed
            metadata_failure = (not failed and (
                (scenario == "upload-failure" and message.get("type") == "notification_tone_upload_request") or
                (scenario == "delete-failure" and message.get("type") == "notification_tone_delete_request")))
            is_change = (message.get("type") == "notification_rules_update_request"
                         and bool(message.get("payload", {}).get("category_tone_id")))
            is_peer_change = (message.get("type") == "notification_rules_update_request" and
                              any(entry.get("tone_id") for entry in message.get("payload", {}).get("exceptions", [])))
            if is_change or is_peer_change:
                requests.append(message["payload"])
            if metadata_failure:
                before_tones = dict(app.state.notification_tones)

                def fail_metadata():
                    nonlocal failed
                    assert app.state.notification_tones != before_tones
                    failed = True
                    raise OSError("Owned custom sound catalogue persistence failure")

                with patch.object(app.state, "save_runtime_state", side_effect=fail_metadata):
                    response = original_dispatch(message, **options)
                assert app.state.notification_tones == before_tones
                assert {path.name for path in (folder / "blobs").iterdir()} == {
                    tone.storage_key for tone in before_tones.values()}
            elif is_change and scenario == "save-failure" and not failed:
                original_save = app.state.save_runtime_state

                def fail_changed_tone():
                    nonlocal failed
                    rules = app.state.account_settings.get("u_alice", {}).get("notification_rules", {})
                    if rules.get("category_tones", {}).get("private"):
                        failed = True
                        raise OSError("Owned custom sound selection persistence failure")
                    return original_save()

                with patch.object(app.state, "save_runtime_state", side_effect=fail_changed_tone):
                    response = original_dispatch(message, **options)
            else:
                response = original_dispatch(message, **options)
            if scenario == "catalog-late" and message.get("type") == "notification_tones_list_request":
                (capture / "custom-catalog-held").write_bytes(b"ready")
                deadline = time.monotonic() + 25
                while not (capture / "custom-catalog-release").exists():
                    assert time.monotonic() < deadline, "Late catalogue response was not released"
                    time.sleep(.005)
            if (scenario == "stale" and message.get("type") == "notification_rules_get_request"
                    and message.get("actor_user_id") == "u_bob"):
                stage = {"released_after_ownership": False, "timed_out": False}
                replacement_metadata.append(stage)
                assert response["type"] == "notification_rules_response"
                assert response["payload"]["revision"] == 0
                marker = (
                    "[notification-stale-fixture] distinct_actor=1 source_bound=1 "
                    "source_revision=1 current_uncached=1"
                )
                deadline = time.monotonic() + 25
                # Keep the replacement's own metadata pending through the old-result assertions.
                while not replacement_metadata_release.is_set():
                    if log.is_file() and marker in log.read_text(encoding="utf-8", errors="replace"):
                        stage["released_after_ownership"] = True
                        break
                    if time.monotonic() >= deadline:
                        stage["timed_out"] = True
                        raise AssertionError("Replacement metadata lacked the ownership marker")
                    time.sleep(.005)
            if is_change and scenario in ("closed", "stale", "covered"):
                assert response["type"] == "notification_rules_response"
                (capture / "custom-save-started").write_bytes(b"ready")
                deadline = time.monotonic() + 25
                while not (capture / "custom-response-release").exists():
                    assert time.monotonic() < deadline, "Held custom response was not released"
                    time.sleep(.005)
            return response

        app.dispatch = observed_dispatch
        environment = os.environ.copy()
        environment.update({
            "QT_QPA_PLATFORM": "offscreen", "QT_SCALE_FACTOR": "1",
        })
        if qt_bin is not None:
            environment.update({
                "PATH": str(qt_bin) + os.pathsep + environment.get("PATH", ""),
                "QT_PLUGIN_PATH": str(qt_bin.parent / "plugins"),
                "QT_QPA_PLATFORM_PLUGIN_PATH": str(qt_bin.parent / "plugins/platforms"),
            })
        log = evidence / "workflow-output.log"
        failure = None
        with local_server(app) as address, Peer(address) as owner, Peer(address) as bob:
            owner.login("alice")
            bob.login("bob")
            if scenario in ("success", "save-failure", "upload-failure"):
                voice_bytes = audio_fixture(duration=.4, voice=True)
                voice = send_voice(owner, voice_bytes)
                input_path = capture / "custom-notification-tones-input.json"
                input_value = json.loads(input_path.read_text(encoding="utf-8"))
                input_value["voice_message_id"] = voice["message_id"]
                input_path.write_text(json.dumps(input_value), encoding="utf-8")
            if scenario == "catalog-late":
                seeded = owner.request(MessageType.NOTIFICATION_TONE_UPLOAD_REQUEST, {
                    "file_name": fixture.name, "mime_type": "audio/mpeg",
                    "content_b64": base64.b64encode(fixture.read_bytes()).decode("ascii"),
                })
                assert seeded["type"] == "notification_tone_response"
                selected = owner.request(MessageType.NOTIFICATION_RULES_UPDATE_REQUEST, {
                    "revision": 0, "category": "private",
                    "category_tone_id": seeded["payload"]["tone"]["tone_id"],
                })
                assert selected["type"] == "notification_rules_response"
            command = [
                str(binary.resolve()), "--ui-custom-notification-tones-smoke", "--host", address[0],
                "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                "--device", "custom-notification-tones-desktop", "--conversation", "conv_alice_bob",
                "--cache-file", "", "--smoke-save-dir", str(capture),
            ]
            with log.open("wb") as output:
                child = subprocess.Popen(command, env=environment, stdout=output, stderr=subprocess.STDOUT)
                try:
                    if scenario in ("success", "save-failure", "upload-failure"):
                        deadline = time.monotonic() + 80
                        while not (capture / "custom-incoming-ready").is_file():
                            assert child.poll() is None, "Desktop exited before custom incoming verification"
                            assert time.monotonic() < deadline, "Custom incoming step timed out"
                            time.sleep(.01)
                        sent = bob.request(MessageType.MESSAGE_SEND, {
                            "conversation_id": "conv_alice_bob", "text": "Owned custom incoming sound",
                        })
                        assert sent["type"] == "message_deliver"
                    assert child.wait(timeout=100) == 0, "Native custom sound workflow failed"
                    assert all(
                        item["released_after_ownership"] and not item["timed_out"]
                        for item in replacement_metadata
                    ), "Replacement metadata fixture did not settle cleanly"
                    assert (capture / "custom-ui-complete").is_file(), "Native custom sound completion missing"
                    rules = owner.request(MessageType.NOTIFICATION_RULES_GET_REQUEST, {})["payload"]
                    restored = ServerApplication(**config)
                    if scenario == "stale":
                        assert restored.notification_rules.get("u_bob")["revision"] == 0
                    if scenario in ("delete", "delete-failure"):
                        assert "category_tones" not in rules and not app.state.notification_tones
                        assert not restored.state.notification_tones
                        assert "category_tones" not in restored.notification_rules.get("u_alice")
                        assert not list((folder / "blobs").iterdir())
                    else:
                        tone_id = rules["category_tones"]["private"]
                        assert app.state.notification_tones[tone_id].sha256 == digest
                        assert restored.notification_rules.get("u_alice")["category_tones"]["private"] == tone_id
                        assert restored.notification_tones.get("u_alice", tone_id)["tone"]["sha256"] == digest
                        if scenario in ("success", "save-failure", "upload-failure"):
                            assert len(restored.state.notification_tones) == 2
                            assert any(tone.mime_type == "audio/ogg" and tone.sha256 == hashlib.sha256(voice_bytes).hexdigest()
                                       for tone in restored.state.notification_tones.values())
                    expected_requests = 3 if scenario == "save-failure" else (
                        2 if scenario in ("success", "upload-failure") else 1)
                    assert len(requests) == expected_requests
                    assert failed == (scenario in ("save-failure", "upload-failure", "delete-failure"))
                except Exception as error:
                    failure = error
                finally:
                    replacement_metadata_release.set()
                    if child.poll() is None:
                        child.terminate()
                        child.wait(timeout=15)
            log.write_text(re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>",
                                 log.read_text(encoding="utf-8", errors="replace")), encoding="utf-8")
            for picture in capture.glob("*.png"):
                shutil.copy2(picture, evidence / picture.name)
            (evidence / "workflow-result.json").write_text(json.dumps({
                "theme": theme, "case": scenario, "returncode": child.returncode,
                "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
                "fixture_sha256": digest,
                "source_sha256": source_hashes,
                "replacement_metadata": replacement_metadata,
                "sound_policy_requests": requests,
                "validation_type": "real-product-path Qt/file picker/SDK/TCP/SQLite/blob/audio; owned fixture",
            }, indent=2), encoding="utf-8")
        if failure:
            raise failure
    print("[ok] native custom tone MP3 picker/audio/policy/durable lifecycle", theme, scenario)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", required=True, type=Path)
    parser.add_argument("--qt-bin", type=Path)
    parser.add_argument("--evidence-dir", type=Path,
                        default=ROOT / "artifacts/desktop-custom-notification-tones")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--case", choices=("all", *CASES), default="all")
    args = parser.parse_args()
    for scenario in CASES if args.case == "all" else (args.case,):
        verify(args.binary, args.qt_bin, args.evidence_dir / scenario, args.theme, scenario)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
