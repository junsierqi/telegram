"""Run real native document-status controls against a disposable SQLite service."""
from __future__ import annotations

import argparse
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_emoji_status import publish_status_documents
from server.server.app import ServerApplication


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), required=True)
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    args = parser.parse_args()
    assert args.binary.is_file() and (args.qt_bin / "Qt6Core.dll").is_file()
    output = args.evidence_dir.resolve()
    output.mkdir(parents=True, exist_ok=True)
    binary_hash = hashlib.sha256(args.binary.read_bytes()).hexdigest()
    with tempfile.TemporaryDirectory(prefix="native-document-status-", dir=REPO / "artifacts") as directory:
        root = Path(directory)
        storage = {"db_file": str(root / "service.sqlite"), "attachment_dir": str(root / "blobs")}
        app = ServerApplication(**storage)
        # Explicit entitlement fixture; all document writes use the real service.
        app.state.account_features["u_alice"] = {"premium": True, "preserved": "Owner preference"}
        app.state.account_features["u_bob"] = {"premium": True, "foreign": "Peer preference"}
        with local_server(app) as endpoint, Peer(endpoint) as publisher, Peer(endpoint) as reader:
            publisher.login("bob")
            reader.login("alice")
            items = publish_status_documents(publisher, reader, "native_document_status")
            app.state.save_runtime_state()
            original_update = app.emoji_status.update
            original_save = app.state.save_runtime_state
            attempts: list[dict] = []
            failed = False

            def update(viewer: str, text: str, duration_seconds: int, revision: int, now_ms: int,
                       document_id: str = "") -> dict:
                entry = {"actor": viewer, "document_id": document_id, "duration": duration_seconds,
                         "revision": revision, "before": deepcopy(app.state.account_features[viewer])}
                attempts.append(entry)
                try:
                    result = original_update(viewer, text, duration_seconds, revision, now_ms,
                                             document_id=document_id)
                    entry["result"] = result
                    return result
                finally:
                    entry["after"] = deepcopy(app.state.account_features[viewer])

            def save() -> None:
                nonlocal failed
                status = app.state.account_features["u_alice"].get("emoji_status_v2", {})
                if status.get("document_id") and not failed:
                    failed = True
                    raise OSError("Owned native document persistence interruption")
                original_save()

            app.emoji_status.update = update
            app.state.save_runtime_state = save
            preferences = output / "Telegram-like"
            preferences.mkdir(exist_ok=True)
            (preferences / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
                encoding="utf-8",
            )
            env = os.environ.copy()
            env["XDG_CONFIG_HOME"] = str(root)
            env["APPDATA"] = str(root)
            env["LOCALAPPDATA"] = str(root)
            env["PATH"] = str(args.qt_bin.resolve()) + os.pathsep + env.get("PATH", "")
            env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
            env["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
            screen = root / "screens.json"
            screen.write_text(json.dumps({"screens": [{"name": "Document status acceptance",
                "width": 1920 * args.scale, "height": 1080 * args.scale,
                "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}), encoding="utf-8")
            env["QT_QPA_PLATFORM"] = "offscreen:configfile=" + screen.relative_to(REPO).as_posix()
            env["QT_SCALE_FACTOR"] = str(args.scale)
            env.pop("QT_SCREEN_SCALE_FACTORS", None)
            command = [str(args.binary.resolve()), "--ui-emoji-status-documents-smoke",
                       "--host", "127.0.0.1", "--port", str(endpoint[1]),
                       "--user", "alice", "--password", "alice_pw", "--device", "document-status-native",
                       "--cache-file", "", "--smoke-save-dir", str(output)]
            started = time.monotonic()
            started_ns = time.time_ns()
            try:
                result = subprocess.run(command, cwd=REPO, env=env, text=True, capture_output=True, timeout=60)
            except subprocess.TimeoutExpired as expired:
                transcript = expired.stdout or ""
                if isinstance(transcript, bytes):
                    transcript = transcript.decode("utf-8", errors="replace")
                (output / "native-timeout.log").write_text(transcript, encoding="utf-8")
                (output / "attempts.json").write_text(json.dumps(attempts, indent=2), encoding="utf-8")
                print(transcript, end="")
                raise
            transcript = result.stdout + result.stderr
            elapsed = time.monotonic() - started
            (output / "native.log").write_text(transcript, encoding="utf-8")
            (output / "attempts.json").write_text(json.dumps(attempts, indent=2), encoding="utf-8")
            print(transcript, end="")
            assert result.returncode == 0, "Actual native document workflow failed"
            required_images = ["document-status-picker", "document-status-draft", "document-status-save-error",
                               "document-status-recent", "document-status-peer-clear",
                               "document-status-peer-expired", "document-status-self-clear"]
            required_images += [f"document-status-{owner}-{index}"
                                for owner in ("self", "peer") for index in range(3)]
            for name in required_images:
                image = output / (name + "-host.png")
                assert image.is_file() and image.stat().st_mtime_ns >= started_ns, image
            version = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", transcript)
            assert version and version.group(1) == version.group(2) == "6.11.3"
            own = [entry for entry in attempts if entry["actor"] == "u_alice"]
            assert len(own) == 5 and failed, own
            assert own[0]["before"] == own[0]["after"] and "result" not in own[0]
            assert own[0]["document_id"] == own[1]["document_id"] == items[0]["id"]
            assert own[0]["revision"] == own[1]["revision"] == 0
            assert own[0]["duration"] == own[1]["duration"] == 7200
            assert [entry["result"]["revision"] for entry in own[1:]] == [1, 2, 3, 4]
            assert [entry["document_id"] for entry in own[1:4]] == [item["id"] for item in items]
        restored = ServerApplication(**storage)
        features = restored.state.account_features["u_alice"]
        assert features["emoji_status_v2"]["revision"] == 4
        assert not features["emoji_status_v2"].get("document_id")
        assert features["emoji_status_recent"] == [item["id"] for item in reversed(items)]
        library = restored.state.sticker_libraries.get("u_alice")
        assert library is None or not library.recent_ids
        assert features["preserved"] == "Owner preference"
        assert restored.state.account_features["u_bob"]["foreign"] == "Peer preference"
    assert hashlib.sha256(args.binary.read_bytes()).hexdigest() == binary_hash
    (output / "proof.json").write_text(json.dumps({
        "passed": True, "binary_sha256": binary_hash, "theme": args.theme, "scale": args.scale,
        "compiled_qt": version.group(1), "runtime_qt": version.group(2),
        "process_timeout_seconds": 60, "process_elapsed_seconds": elapsed,
        "owner_failed_revision": 0, "owner_retry_revision": 1, "owner_clear_revision": 4,
        "recent_documents": 3, "storage": "SQLite", "surface": "Windows offscreen",
        "peer_real_expiry_seconds": 3,
        "images": sorted(name + "-host.png" for name in required_images),
    }, indent=2) + "\n", encoding="utf-8")
    print("[ok ] actual native documents and SQLite reload; failed0/retry1/clear4, independent recent and preferences")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
