"""REQ-58 project-native-test: actual independent photo templates/TCP/SQLite.

The selected local file paths, image data, Premium flag and named failures are
owned fixtures. Preparation, editor, upload, receipt, history and viewer are real.
"""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import threading
import time
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_template_photo_batch import png
from server.server.app import ServerApplication
from server.server.protocol import MessageType


CASES = ("normal", "retry", "replay", "close", "retired", "nonpremium", "capacity", "invalid", "single")


def patterned_png(width: int, height: int) -> bytes:
    def chunk(kind: bytes, content: bytes) -> bytes:
        return (struct.pack(">I", len(content)) + kind + content
                + struct.pack(">I", zlib.crc32(kind + content) & 0xFFFFFFFF))
    rows = []
    for y in range(height):
        pixels = bytearray()
        for x in range(width):
            pixels.extend((220 if x < width // 2 else 30,
                           180 if y < height // 2 else 45, 90, 255))
        rows.append(b"\0" + pixels)
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


def run_case(args: argparse.Namespace) -> dict:
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    database = evidence / "service.sqlite3"
    blobs = evidence / "blobs"
    app = ServerApplication(db_file=str(database), attachment_dir=str(blobs))
    app.state.account_features["u_alice"] = {"premium": args.case != "nonpremium"}
    identifier = "local:30400000-0000-4000-8000-000000000088"
    first = evidence / "first.png"
    second = evidence / "second.png"
    first.write_bytes(patterned_png(320, 240))
    second.write_bytes(png(240, 320, bytes((25, 110, 200, 255))))
    paths = [first, evidence / "missing-second.png" if args.case == "invalid" else second]
    initial_files = {path.name: hashlib.sha256(path.read_bytes()).hexdigest()
                     for path in (first, second)}
    (evidence / "photo-batch-input.json").write_text(json.dumps({
        "id": identifier, "case": args.case, "theme": args.theme, "scale": args.scale,
        "paths": [str(path) for path in paths],
    }), encoding="utf-8")
    settings = evidence / "Telegram-like"
    settings.mkdir()
    (settings / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
        encoding="utf-8")
    environment = dict(os.environ)
    environment["XDG_CONFIG_HOME"] = str(evidence)
    environment["PATH"] = str(args.qt_bin.resolve()) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
    environment["QT_QPA_PLATFORM"] = args.platform
    environment["QT_SCALE_FACTOR"] = str(args.scale)
    environment.pop("QT_SCREEN_SCALE_FACTORS", None)
    if args.platform == "offscreen":
        screen = evidence / "screen.json"
        screen.write_text(json.dumps({"screens": [{"name": "Owned independent photo batch",
            "width": 1920 * args.scale, "height": 1080 * args.scale,
            "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}))
        environment["QT_QPA_PLATFORM"] = "offscreen:configfile=" + Path(os.path.relpath(screen, ROOT)).as_posix()
    original_dispatch = app.dispatch
    original_save = app.state.save_runtime_state
    initializations = []
    completions = []
    chunks = {}
    media_reads = []
    save_failed = []
    dropped = []
    file_mutated = []
    init_types = {"quick_reply_photo_batch_upload_init_request", "quick_reply_photo_upload_init_request"}
    complete_types = {"quick_reply_photo_batch_upload_complete_request", "quick_reply_photo_upload_complete_request"}

    def fail_save_once() -> None:
        receipts = app.state.account_features.get("u_alice", {}).get("quick_reply_upload_receipts", {})
        keys = {item["request_id"] for item in initializations}
        if args.case == "retry" and not save_failed and keys.intersection(receipts):
            save_failed.append(True)
            raise OSError("Owned native photo-batch durable save failure")
        original_save()

    def dispatch(message: dict, **keywords) -> dict:
        operation = message.get("type", "")
        payload = message.get("payload", {})
        if operation.startswith("message_media_read"):
            media_reads.append(operation)
        result = original_dispatch(message, **keywords)
        if operation in init_types:
            record = {"type": operation, "request_id": payload.get("request_id"),
                      "payload": deepcopy(payload), "response_type": result.get("type")}
            if result.get("type") == "attachment_upload_init_response":
                record["upload_id"] = result["payload"]["upload_id"]
                chunks[record["upload_id"]] = bytearray()
            initializations.append(record)
        elif operation in {MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST.value,
                            MessageType.ATTACHMENT_UPLOAD_CHUNK_ONCE_REQUEST.value}:
            upload_id = payload.get("upload_id")
            if upload_id in chunks and result.get("type") != "error":
                chunks[upload_id].extend(base64.b64decode(payload["content_b64"], validate=True))
        elif operation in complete_types:
            body = bytes(chunks.get(payload.get("upload_id"), b""))
            completions.append({"type": operation, "request_id": payload.get("request_id"),
                "sha256": hashlib.sha256(body).hexdigest(), "size_bytes": len(body),
                "response_type": result.get("type"), "code": result.get("payload", {}).get("code"),
                "replayed": result.get("payload", {}).get("replayed")})
            if args.case in {"close", "retired"} and result.get("type") == "quick_reply_response":
                (evidence / "photo-batch-committed").write_text("ready")
                deadline = time.monotonic() + 5
                while not (evidence / "photo-batch-release").exists() and time.monotonic() < deadline:
                    time.sleep(0.01)
                assert (evidence / "photo-batch-release").exists(), "Owned close barrier timed out"
                (evidence / "photo-batch-returned").write_text("ready")
        return result

    def configure(server) -> None:
        def matches(frame: dict) -> bool:
            match = (args.case == "replay" and frame.get("type") == "quick_reply_response"
                     and "uploaded_photo_ids" in frame.get("payload", {})
                     and frame["payload"].get("replayed") is False)
            if match and not file_mutated:
                first.write_bytes(png(320, 240, bytes((210, 20, 180, 255))))
                file_mutated.append(True)
            return match
        dropped.append(drop_first_reply(server, matches, "upload_request_id"))

    with local_server(app, configure) as endpoint:
        if args.case == "capacity":
            with Peer(endpoint) as owner:
                owner.login("alice")
                revision = 1
                for index in range(19):
                    response = owner.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
                        "id": identifier, "operation": "create" if index == 0 else "append",
                        "revision": revision, "name": "photo_batch_native" if index == 0 else "",
                        "text": f"Capacity row {index}",
                    })
                    assert response["type"] == "quick_reply_response", response
                    revision = response["payload"]["revision"]
        before_rows = {key: len(chat.messages) for key, chat in app.state.conversations.items()}
        before_attachments = set(app.state.attachments)
        before_features = deepcopy(app.state.account_features["u_alice"])
        with (patch.object(app, "dispatch", side_effect=dispatch),
              patch.object(app.state, "save_runtime_state", side_effect=fail_save_once)):
            try:
                native = subprocess.run([str(args.binary.resolve()), "--ui-template-photo-batch-smoke",
                    "--host", endpoint[0], "--port", str(endpoint[1]),
                    "--user", "alice", "--password", "alice_pw", "--device", "native-photo-batch",
                    "--cache-file", "", "--smoke-save-dir", str(evidence)],
                    cwd=ROOT, env=environment, capture_output=True, text=True,
                    encoding="utf-8", errors="replace", timeout=60, check=False)
            except subprocess.TimeoutExpired as error:
                output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                    else value or "" for value in (error.stdout, error.stderr))
                (evidence / "desktop.log").write_text(output, encoding="utf-8")
                raise
        output = native.stdout + native.stderr
        (evidence / "desktop.log").write_text(output, encoding="utf-8")
        (evidence / "private-upload-trace.json").write_text(json.dumps({
            "initializations": initializations, "completions": completions,
            "actual_media_reads": media_reads, "save_failures": len(save_failed),
            "dropped": dropped, "physical_input_changed": bool(file_mutated),
        }, indent=2) + "\n", encoding="utf-8")
        assert native.returncode == 0, (native.returncode, output[-1500:])
        assert re.search(r"\[qt-version\] compile=6\.11\.3 runtime=6\.11\.3", output)
        assert before_rows == {key: len(chat.messages) for key, chat in app.state.conversations.items()}
        assert before_attachments == set(app.state.attachments) and not media_reads
        assert not app.attachment_uploads.sessions
        features = app.state.account_features["u_alice"]
        reply = features.get("quick_replies", {}).get(identifier)
        if args.case in {"nonpremium", "invalid"}:
            assert not reply and not initializations and not completions
            assert features == before_features
        elif args.case == "capacity":
            assert reply and len(reply["messages"]) == 19 and features == before_features
            assert len(initializations) == 1 and not completions
            assert initializations[0]["response_type"] == "error"
        else:
            count = 1 if args.case == "single" else 2
            assert reply and len(reply["messages"]) == count and reply["revision"] == 2
            assert len(features["quick_reply_media"]) == count
            assert len(features["quick_reply_upload_receipts"]) == 1
            assert [row["text"] for row in reply["messages"]] == [""] * (count - 1) + ["Batch caption"]
            assert reply["messages"][-1]["formatting"]["spans"] == [
                {"offset": 6, "length": 7, "tags": "**"}]
            for row in reply["messages"]:
                photo = row["photo"]
                contents = (blobs / (photo["attachment_id"] + ".bin")).read_bytes()
                assert hashlib.sha256(contents).hexdigest() == photo["sha256"]
                assert len(contents) == photo["size_bytes"]
            assert all(item["size_bytes"] > 0 for item in completions)
            if args.case in {"retry", "replay"}:
                assert len(initializations) == len(completions) == 2
                assert completions[0]["sha256"] == completions[1]["sha256"]
                assert completions[0]["size_bytes"] == completions[1]["size_bytes"] > 0
                if args.case == "replay":
                    assert completions[1]["replayed"] and dropped == [[initializations[0]["request_id"]]]
                    assert initializations[0]["request_id"] == initializations[1]["request_id"]
                    assert file_mutated and initial_files[first.name] != hashlib.sha256(first.read_bytes()).hexdigest()
                else:
                    assert save_failed and completions[0]["code"] == "unknown"
                    assert completions[1]["response_type"] == "quick_reply_response"
            else:
                assert len(initializations) == len(completions) == 1
            expected_operation = ("quick_reply_photo_upload_init_request" if args.case == "single"
                                  else "quick_reply_photo_batch_upload_init_request")
            assert all(item["type"] == expected_operation for item in initializations)
            if args.case not in {"close", "retired"}:
                proof = json.loads((evidence / "photo-batch-native-proof.json").read_text())
                assert proof["count"] == count and proof["revision"] == 2
                assert proof["actual_edit_bytes_verified"] and proof["actual_private_history_decode"]
                assert proof["actual_shared_viewer"] and proof["cancel_preserved_draft"]
    restored = ServerApplication(db_file=str(database), attachment_dir=str(blobs))
    assert restored.state.account_features["u_alice"] == app.state.account_features["u_alice"]
    result = {"verified": True, "case": args.case, "theme": args.theme, "scale": args.scale,
              "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
              "native_timeout_seconds": 60, "ordinary_rows_and_attachments_unchanged": True,
              "sqlite_reconstructed_exact_features": True, "private_uploads_only": True,
              "boundary": "Owned file-picker result/PNG/Premium/fault fixtures; actual shared product preparation/editor/SDK/TCP/private bytes/history/viewer. Independent photos, no grouped album/full page/platform acceptance."}
    (evidence / "verification.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual native independent photo batch", args.case, args.theme, args.scale, flush=True)
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=Path("C:/Qt/6.11.3/msvc2022_64/bin"))
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--case", choices=CASES, default="normal")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--platform", choices=("windows", "offscreen"), default="offscreen")
    args = parser.parse_args()
    run_case(args)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
