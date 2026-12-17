"""Actual native sticker picker and inline decoder through Core, Python and Bot SDK."""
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
from scripts.validate_business_bot_sticker import (
    STICKER_CHUNK, STICKER_EVENTS, media_state, attachment_intent as sticker_intent,
    sticker_fixture, sticker_expectation,
)
from scripts.validate_direct_conversations import open_chat
from scripts.validation_media import upload_document
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def run_case(args) -> dict:
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    assets = evidence / "fixtures"
    assets.mkdir()
    format = args.case if args.case in ("tgs", "webm") else "webp"
    source, attributes, mime = sticker_fixture(format)
    manifest = {"format": format, "width": 64, "height": 64,
                "sha256": hashlib.sha256(source).hexdigest(), "bytes": len(source)}
    picture = assets / ("actual-native-sticker." + format)
    picture.write_bytes(source)
    caption = ""
    draft = "Preserved ordinary sticker draft"
    pack_title = "Business sticker acceptance"
    options = {"db_file": str(evidence / "service.sqlite3"), "attachment_dir": str(evidence / "blobs")}
    seed, registrations, identities = fixture(options)
    seed.state.conversations[CHAT].messages.clear()
    with local_server(seed) as bootstrap, Peer(bootstrap) as owner, Peer(bootstrap) as peer:
        owner.login("alice")
        peer.login("bob")
        saved = open_chat(peer, peer.actor)["conversation_id"]
        uploaded = upload_document(peer, conversation_id=saved, filename="catalogue-source." + format,
                                   mime_type=mime, contents=source, document=attributes)
        published = seed.sticker_library.publish_set("u_bob", pack_title, "business_sticker_acceptance",
                                                      [uploaded["attachment_id"]])
        groups = seed.sticker_library.query("u_alice", pack_title)["groups"]
        item, = [item for group in groups if group["kind"] == "pack" for item in group["items"]]
        sticker_id = item["id"]
        connect(owner, identities["studio"], permissions=3 if args.case == "read-only" else 1)
    if args.case == "legacy":
        seed.state.account_features["u_alice"]["business_bot_runtime"].pop("sticker_access")
        assert all(seed.state.account_features["u_alice"]["business_bot_runtime"][key]
                   for key in ("photo_access", "file_access", "voice_access", "music_access", "video_access", "video_note_access", "animation_access"))
        seed.state.save_runtime_state()
    app = ServerApplication(**options, business_bot_registrations=registrations,
                            business_bot_execution_enabled=True)
    if args.case == "legacy":
        restored_settings = app.business_bots.get("u_alice")
        assert restored_settings["sticker_access_pending"] and not restored_settings["sticker_access_available"]
        assert all(restored_settings[key] for key in (
            "photo_access_available", "file_access_available", "voice_access_available", "music_access_available", "video_access_available", "video_note_access_available", "animation_access_available"))
    (evidence / "business-bot-sticker-input.json").write_text(json.dumps({
        "case": args.case, "theme": args.theme, "scale": args.scale,
        "caption": caption, "draft": draft, "pack_title": pack_title, "sticker_id": sticker_id,
        "webm_reference": str(ROOT / "client/src/animation/tests/fixtures/transparent_reference.bgra"),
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

    canonical_sticker = {}

    def worker(endpoint: tuple) -> None:
        try:
            with Peer(endpoint) as bot, Peer(endpoint) as owner:
                bot.login("studio")
                owner.login("alice")
                if args.case == "legacy":
                    barrier("sticker-legacy-ready")
                    connection = connections(bot)["connections"][0]
                    before = media_state(app)
                    with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saved:
                        unchanged = connect(owner, identities["studio"], permissions=1)
                        assert unchanged["sticker_access_pending"] and saved.call_count == 0
                    assert media_state(app) == before
                    sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "sticker-events", "owner_user_id": "u_alice",
                        "connection_id": connection["connection_id"], "expected_error": "conversation_permission_denied"},
                        "sdk-legacy-denied")
                    signal("sticker-legacy-checked")
                barrier("sticker-desktop-sent")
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
                canonical_sticker.update({"document_media": row.get("document_media"), "message_id": row["message_id"], "attachment_id": row["attachment_id"],
                    "filename": fetched["filename"], "mime_type": fetched["mime_type"], "size_bytes": fetched["size_bytes"]})
                expected = assets / "canonical-sticker.bin"
                expected.write_bytes(base64.b64decode(fetched["content_b64"], validate=True))
                assert expected.read_bytes() == picture.read_bytes()
                assert canonical_sticker["mime_type"] == mime
                assert canonical_sticker["attachment_id"] != item["attachment_id"]
                document = canonical_sticker["document_media"]
                assert document["kind"] == "sticker" and document["width"] == 64 and document["height"] == 64
                assert document["sticker"] == item["document_media"]["sticker"]
                assert document["sticker"]["set_id"] == published["set_id"]
                connection = connections(bot)["connections"][0]
                assert connection["execution_permissions"] == (1 if args.case == "read-only" else 3)
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "sticker-settings", "username": "alice",
                    "expected_sticker_available": 1, "expected_photo_available": 1, "expected_file_available": 1,
                    "expected_voice_available": 1, "expected_music_available": 1}, "sdk-current-capability")
                general_reads = lambda: sum(item["actor"] == identities["studio"]
                    and item["type"] in ("attachment_fetch_request", "attachment_fetch_chunk_request") for item in trace)
                before_reads = general_reads()
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "sticker-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_count": 1,
                    "expected_text": caption, **canonical_sticker, **sticker_expectation(canonical_sticker)}, "sdk-sticker-event")
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "sticker-download",
                    **sticker_intent(connection, canonical_sticker), "peer_user_id": "u_bob",
                    "filename": canonical_sticker["filename"], "mime_type": canonical_sticker["mime_type"],
                    "expected_attachment_file": str(expected), **sticker_expectation(canonical_sticker)}, "sdk-sticker-bytes")
                assert general_reads() == before_reads
                error(bot.request(STICKER_CHUNK, {**sticker_intent(connection, canonical_sticker),
                    "attachment_id": item["attachment_id"]}), "conversation_permission_denied")
                if args.case == "read-only":
                    error(bot.request(MessageType.BUSINESS_BOT_REPLY_REQUEST, reply_intent(connection)),
                          "conversation_permission_denied")
                error(bot.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                    {"attachment_id": canonical_sticker["attachment_id"]}), "attachment_access_denied")
                (evidence / "sticker-canonical-message.json").write_text(json.dumps(canonical_sticker), encoding="utf-8")
                signal("sticker-read-checked")
                barrier("sticker-revoked-ready")
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "sticker-chunk",
                    **sticker_intent(connection, canonical_sticker), "expected_error": "conversation_permission_denied"},
                    "sdk-revoked-bytes")
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "sticker-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_error": "conversation_permission_denied"},
                    "sdk-revoked-events")
                signal("sticker-revoked-checked")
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
                    "--device", "native-bot-sticker", "--cache-file", "", "--smoke-save-dir", str(evidence)],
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
    assert "[bots-sticker]" in result.stdout and canonical_sticker
    restored = ServerApplication(**options, business_bot_registrations=registrations,
                                 business_bot_execution_enabled=True)
    restored_message = next(row for row in restored.state.conversations[CHAT].messages
                            if row["message_id"] == canonical_sticker["message_id"])
    assert restored_message["attachment_id"] == canonical_sticker["attachment_id"]
    restored_bytes = restored.chat_service.fetch_attachment(
        attachment_id=canonical_sticker["attachment_id"], requester_user_id="u_alice")
    assert base64.b64decode(restored_bytes.content_b64) == (assets / "canonical-sticker.bin").read_bytes()
    assert not restored.business_bots.get("u_alice")["configuration"]["bot_id"]
    frame = json.loads((evidence / "sticker-frame.json").read_text(encoding="utf-8"))
    assert frame["visible"] and frame["filename"] == canonical_sticker["filename"]
    assert frame["message_id"] == canonical_sticker["message_id"] and frame["attachment_id"] == canonical_sticker["attachment_id"]
    assert frame["sticker_document"] and frame["canonical_pixels"] and frame["draft_preserved"]
    assert frame["decoded_width"] == frame["decoded_height"] == 64
    assert restored_message.get("document_media") == canonical_sticker["document_media"]
    assert picture.read_bytes() == (assets / "canonical-sticker.bin").read_bytes() == source
    images = {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in evidence.glob("*.png")}
    assert len(images) == (7 if args.case == "save-failure" else 6), images
    proof = {"case": args.case, "theme": args.theme, "scale": args.scale,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "sdk_sha256": hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest(), "images": images,
        "canonical_sticker": canonical_sticker, "canonical_sticker_sha256": hashlib.sha256((assets / "canonical-sticker.bin").read_bytes()).hexdigest(),
        "actual_ui_send": True, "source_matches_canonical": True,
        "source_sha256": hashlib.sha256(source).hexdigest(), "fixture_manifest": manifest,
        "ordinary_sticker_frame": frame, "sdk_exact_canonical_bytes": True, "ordinary_bot_fetch_denied": True,
        "sdk_no_general_attachment_fallback": True, "configuration_fault": fault_seen,
        "production_object_reload": True, "font_directory": environment.get("QT_QPA_FONTDIR"),
        "boundary": "Actual existing catalogue picker/private uploader/ACK/Core/Python SQLite/TCP/SDK and inline decoder. Existing synthetic64x64 WebP/TGS/WebM; frozen pixel references and trusted registry/Premium/legacy/fault fixtures explicit. Source==owner==SDK, all nested attributes, privateAID!=catalogueAID, no generalBotACL/fallback, draft preserved. No gallery viewer, full playback, hardware, masks/customemoji UI or entitlement grant claimed. Object reload is not a PID restart; API separately verifies it. Current originals require actual viewing; fullpages/platforms/systemintegration/stages remain open."}

    (evidence / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
    print("[ok] actual native Bot sticker reads", args.case, args.theme, args.scale, flush=True)
    return proof


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--case", choices=("normal", "read-only", "legacy", "save-failure", "tgs", "webm"), default="normal")
    run_case(parser.parse_args())


if __name__ == "__main__":
    main()
