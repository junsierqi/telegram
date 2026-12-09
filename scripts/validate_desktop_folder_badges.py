"""Verify actual desktop folder counters with an owned durable TCP service."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_conversation_unread_state import login
from server.server.app import ServerApplication
from server.server.protocol import MessageType

INPUTS = (
    "client/src/app_desktop/main.cpp",
    "client/cmake/DesktopApplication.cmake",
    "client/src/app_desktop/folders/native_folder_tab.h",
    "client/src/app_desktop/folders/native_folder_tab.cpp",
    "client/src/app_desktop/tests/folder_badges_smoke.h",
    "client/src/app_desktop/tests/folder_badges_smoke.cpp",
    "scripts/validate_desktop_folder_badges.py",
)


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify(
    binary: Path,
    qt_bin: Path,
    expected_qt: str,
    evidence: Path,
    storage_kind: str,
    theme: str,
) -> None:
    evidence.mkdir(parents=True, exist_ok=True)
    before = {name: digest(ROOT / name) for name in INPUTS}
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns for name in INPUTS), (
        "Rebuild the actual folder badge inputs"
    )
    binary_before = digest(binary)
    with tempfile.TemporaryDirectory(prefix="desktop-folder-badges-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        capture.mkdir()
        storage = (
            {"db_file": str(folder / "service.sqlite3")}
            if storage_kind == "sqlite"
            else {"state_file": str(folder / "service.json")}
        )
        app = ServerApplication(**storage)
        environment = dict(os.environ)
        environment.update(
            QT_QPA_PLATFORM="offscreen",
            QT_QPA_FONTDIR="C:/Windows/Fonts",
            QT_SCALE_FACTOR="1",
            TELEGRAM_LIKE_THEME=theme,
            PATH=str(qt_bin) + os.pathsep + environment.get("PATH", ""),
            QT_PLUGIN_PATH=str(qt_bin.parent / "plugins"),
            QT_QPA_PLATFORM_PLUGIN_PATH=str(qt_bin.parent / "plugins/platforms"),
        )
        with local_server(app) as endpoint:
            with Peer(endpoint) as registration:
                registered = registration.request(MessageType.REGISTER_REQUEST, {
                    "username": "carol", "password": "carol_pw", "display_name": "Carol",
                    "device_id": "folder-badges-carol-fixture",
                })
                assert registered["type"] == "register_response", "Owned fixture registration failed"
                source_user_id = registered["payload"]["user_id"]
            (capture / "folder-badges-input.json").write_text(
                json.dumps({"source_user_id": source_user_id}) + "\n", encoding="utf-8"
            )
            command = [
                str(binary.resolve()), "--ui-folder-badges-smoke", "--host", endpoint[0],
                "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw",
                "--device", "folder-badges-desktop", "--conversation", "conv_alice_bob",
                "--cache-file", "", "--smoke-save-dir", str(capture),
            ]
            try:
                result = subprocess.run(
                    command, cwd=ROOT, env=environment, stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace",
                    timeout=120, check=False,
                )
                output = result.stdout
            except subprocess.TimeoutExpired as error:
                raw = error.stdout or b""
                output = raw.decode("utf-8", errors="replace") if isinstance(raw, bytes) else raw
                (evidence / "workflow-output.log").write_text(
                    re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", output), encoding="utf-8"
                )
                for path in capture.iterdir():
                    if path.is_file():
                        shutil.copy2(path, evidence / path.name)
                raise AssertionError("Actual folder counter process did not exit within120seconds") from error
        output = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", output)
        (evidence / "workflow-output.log").write_text(output, encoding="utf-8")
        for path in capture.iterdir():
            if path.is_file():
                shutil.copy2(path, evidence / path.name)
        assert before == {name: digest(ROOT / name) for name in INPUTS}, "Folder counter source changed"
        assert binary_before == digest(binary), "Folder counter binary changed"
        if result.returncode:
            print(output)
        assert result.returncode == 0, "Actual desktop folder counter workflow failed"
        assert "[ok] actual desktop custom folder unread badges" in output
        version = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", output)
        assert version and version.group(1) == version.group(2) == expected_qt
        report = json.loads((evidence / "folder-badges-result.json").read_text(encoding="utf-8"))
        assert report["actor"] == "u_alice" and report["source"] == "conv_alice_bob"
        assert report["source_unread"] >= 3 and report["source_marked"]
        assert report["mixed_count"] == report["muted_count"] == 1 and report["all_muted"]
        assert report["clock_expiry_without_manual_refresh"] and report["in_place_tabs"]
        restored = ServerApplication(**storage)
        with local_server(restored) as endpoint, Peer(endpoint) as reader:
            login(reader, "alice", "folder-badges-reload")
            conversations = reader.request(MessageType.CONVERSATION_SYNC, {})["payload"]["conversations"]
            rows = {row["conversation_id"]: row for row in conversations}
            source = rows[report["source"]]
            marked_source = rows[report["marked_source"]]
            assert source["unread_count"] >= 3 and source["preferences_state"]["unread_mark"]
            assert source["preferences_state"]["muted_until_ms"] == -1
            assert not marked_source["preferences_state"]["unread_mark"]
            assert rows[report["neutral"]]["participant_user_ids"] == [reader.actor]
            sent = [
                row for row in restored.state.conversations[report["source"]].messages
                if row.get("text", "").startswith("Folder badge incoming ")
            ]
            assert len(sent) == 3 and all(row["sender_user_id"] == "u_bob" for row in sent)
            folders = reader.request(MessageType.CHAT_FOLDERS_GET_REQUEST, {})["payload"]
            assert folders["revision"] == report["folder_revision"]
            assert [row["folder_id"] for row in folders["folders"]] == ["badge-mixed", "badge-muted"]
            assert folders["folders"][0]["included_conversation_ids"] == [
                report["source"], report["marked_source"]
            ]
            assert folders["folders"][1]["included_conversation_ids"] == [report["source"]]
        manifest = {
            "validation_type": "real-product-path; explicit widget/old-owner fixtures separately named",
            "storage": storage_kind, "theme": theme, "expected_qt": expected_qt,
            "binary_sha256": binary_before, "source_sha256": before, "result": "PASS",
            "boundary": (
                "Actual native controls and service/Core data, fresh service instance durable reload; "
                "not a physical OS tray, full folder strip, independent process restart or mobile acceptance. "
                "Original120s process and10s native waits remain; no notification-audio claim in this feature."
            ),
        }
        (evidence / "manifest.json").write_text(
            json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
        )
    print(f"[ok] {storage_kind}/{theme} actual folder badges, independent preference and durable source data")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--storage", choices=("sqlite", "json", "both"), default="both")
    parser.add_argument("--theme", choices=("light", "dark"))
    arguments = parser.parse_args()
    if not arguments.binary.is_file() or not (arguments.qt_bin / "Qt6Core.dll").is_file():
        parser.error("An existing desktop binary and Qt bin directory are required")
    kinds = ("sqlite", "json") if arguments.storage == "both" else (arguments.storage,)
    for kind in kinds:
        theme = arguments.theme or ("light" if kind == "sqlite" else "dark")
        verify(
            arguments.binary, arguments.qt_bin, arguments.expected_qt_version,
            arguments.evidence_dir / f"{kind}-{theme}", kind, theme,
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
