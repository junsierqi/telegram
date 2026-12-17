"""Actual native file cards through Core, durable Python and a scoped Bot SDK."""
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
from scripts.validate_business_bot_media import media_state, photo_intent as attachment_intent
from scripts.validate_business_bot_files import FILE_CHUNK, FILE_EVENTS, document_expectation
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_business_bot_photo import photo_png
from scripts.validate_business_bots import error, payload
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def run_case(args) -> dict:
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    assets = evidence / "fixtures"
    assets.mkdir()
    picture = assets / ("sent-as-file.png" if args.case == "image-as-file" else "actual-file.txt")
    picture.write_bytes(photo_png() if args.case == "image-as-file" else b"Actual native file bytes")
    caption = "Actual native file read"
    options = {"db_file": str(evidence / "service.sqlite3"), "attachment_dir": str(evidence / "blobs")}
    seed, registrations, identities = fixture(options)
    seed.state.conversations[CHAT].messages.clear()
    with local_server(seed) as bootstrap, Peer(bootstrap) as owner:
        owner.login("alice")
        connect(owner, identities["studio"], permissions=3 if args.case == "read-only" else 1)
    if args.case == "legacy":
        seed.state.account_features["u_alice"]["business_bot_runtime"].pop("file_access")
        seed.state.save_runtime_state()
    app = ServerApplication(**options, business_bot_registrations=registrations,
                            business_bot_execution_enabled=True)
    (evidence / "business-bot-files-input.json").write_text(json.dumps({
        "case": args.case, "theme": args.theme, "scale": args.scale,
        "file": str(picture), "caption": caption,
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

    canonical_file = {}

    def worker(endpoint: tuple) -> None:
        try:
            with Peer(endpoint) as bot, Peer(endpoint) as owner:
                bot.login("studio")
                owner.login("alice")
                if args.case == "legacy":
                    barrier("files-legacy-ready")
                    connection = connections(bot)["connections"][0]
                    before = media_state(app)
                    with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as saved:
                        unchanged = connect(owner, identities["studio"], permissions=1)
                        assert unchanged["file_access_pending"] and saved.call_count == 0
                    assert media_state(app) == before
                    sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "file-events", "owner_user_id": "u_alice",
                        "connection_id": connection["connection_id"], "expected_error": "conversation_permission_denied"},
                        "sdk-legacy-denied")
                    signal("files-legacy-checked")
                barrier("files-desktop-sent")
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
                canonical_file.update({"document_media": row.get("document_media"),
                    "message_id": row["message_id"], "attachment_id": row["attachment_id"],
                    "filename": fetched["filename"], "mime_type": fetched["mime_type"], "size_bytes": fetched["size_bytes"]})
                expected = assets / "canonical-file.bin"
                expected.write_bytes(base64.b64decode(fetched["content_b64"], validate=True))
                connection = connections(bot)["connections"][0]
                assert connection["execution_permissions"] == (1 if args.case == "read-only" else 3)
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "file-settings", "username": "alice",
                    "expected_file_available": 1, "expected_photo_available": 1}, "sdk-current-capability")
                general_reads = lambda: sum(item["actor"] == identities["studio"]
                    and item["type"] in ("attachment_fetch_request", "attachment_fetch_chunk_request") for item in trace)
                before_reads = general_reads()
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "file-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_count": 1,
                    "expected_text": caption, **canonical_file, **document_expectation(canonical_file)}, "sdk-file-event")
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "file-download",
                    **attachment_intent(connection, canonical_file), "peer_user_id": "u_bob",
                    "filename": canonical_file["filename"], "mime_type": canonical_file["mime_type"],
                    "expected_attachment_file": str(expected), **document_expectation(canonical_file)}, "sdk-file-bytes")
                assert general_reads() == before_reads
                if args.case == "read-only":
                    error(bot.request(MessageType.BUSINESS_BOT_REPLY_REQUEST, reply_intent(connection)),
                          "conversation_permission_denied")
                error(bot.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                    {"attachment_id": canonical_file["attachment_id"]}), "attachment_access_denied")
                (evidence / "files-canonical-message.json").write_text(json.dumps(canonical_file), encoding="utf-8")
                signal("files-read-checked")
                barrier("files-revoked-ready")
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "file-chunk",
                    **attachment_intent(connection, canonical_file), "expected_error": "conversation_permission_denied"},
                    "sdk-revoked-bytes")
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "file-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_error": "conversation_permission_denied"},
                    "sdk-revoked-events")
                signal("files-revoked-checked")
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
                    "--device", "native-bot-files", "--cache-file", "", "--smoke-save-dir", str(evidence)],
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
    assert "[bots-files]" in result.stdout and canonical_file
    restored = ServerApplication(**options, business_bot_registrations=registrations,
                                 business_bot_execution_enabled=True)
    restored_message = next(row for row in restored.state.conversations[CHAT].messages
                            if row["message_id"] == canonical_file["message_id"])
    assert restored_message["attachment_id"] == canonical_file["attachment_id"]
    restored_bytes = restored.chat_service.fetch_attachment(
        attachment_id=canonical_file["attachment_id"], requester_user_id="u_alice")
    assert base64.b64decode(restored_bytes.content_b64) == (assets / "canonical-file.bin").read_bytes()
    assert not restored.business_bots.get("u_alice")["configuration"]["bot_id"]
    card = json.loads((evidence / "files-file-card.json").read_text(encoding="utf-8"))
    assert card["visible"] and card["filename"] == canonical_file["filename"]
    assert card["message_id"] == canonical_file["message_id"] and card["caption"] == caption
    assert restored_message.get("document_media") == canonical_file["document_media"]
    document = canonical_file["document_media"]
    if args.case == "image-as-file":
        assert document is not None and document["kind"] == "file"
    else:
        assert document is None or document["kind"] in ("regular", "file")
    images = {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in evidence.glob("*.png")}
    assert len(images) == (6 if args.case == "save-failure" else 5), images
    proof = {"case": args.case, "theme": args.theme, "scale": args.scale,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "sdk_sha256": hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest(), "images": images,
        "canonical_file": canonical_file, "canonical_file_sha256": hashlib.sha256((assets / "canonical-file.bin").read_bytes()).hexdigest(),
        "actual_ui_send": True, "sdk_exact_canonical_bytes": True, "ordinary_bot_fetch_denied": True,
        "sdk_no_general_attachment_fallback": True, "configuration_fault": fault_seen,
        "production_object_reload": True, "font_directory": environment.get("QT_QPA_FONTDIR"),
        "boundary": "Actual native/Core/Python SQLite/TCP and SDK. Trusted registry/Premium/legacy/fault/image inputs are named fixtures. Timeline checks the actual filename/caption/card geometry; original images still require inspection. Object reload is not a service PID restart; process durability is the API driver's separate case. OS chooser/external opening, all media/full-page/platform/system integration and both stage checkpoints remain open."}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
    print("[ok] actual native Bot file reads", args.case, args.theme, args.scale, flush=True)
    return proof


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--case", choices=("normal", "read-only", "legacy", "save-failure", "image-as-file"), default="normal")
    run_case(parser.parse_args())


if __name__ == "__main__":
    main()
