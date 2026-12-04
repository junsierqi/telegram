"""Verify the actual composer GIF workflow against a disposable TCP/SQLite service."""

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
import threading

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))

from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument(
        "--platform",
        choices=("windows", "offscreen"),
        default="windows" if sys.platform == "win32" else "offscreen",
    )
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--app-timeout", type=int, default=40)
    args = parser.parse_args()
    assert args.binary.is_file() and (args.qt_bin / "Qt6Core.dll").is_file()
    directory = args.evidence_dir.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    database = directory / "service.sqlite3"
    assert not database.exists(), (
        "Use a fresh evidence directory; old runtime evidence is preserved"
    )
    attachments = directory / "attachments"
    app = ServerApplication(db_file=str(database), attachment_dir=str(attachments))
    server = ThreadedControlPlaneServer(("127.0.0.1", 0), app)
    updates = []
    update_sessions = set()
    operations = []
    original = app.dispatch

    def dispatch(message, **kwargs):
        kind = message.get("type")
        operations.append(kind)
        if kind == MessageType.GIF_LIBRARY_UPDATE_REQUEST:
            updates.append(
                {"actor": message.get("actor_user_id"), "saved": message["payload"].get("saved")}
            )
            update_sessions.add(message.get("session_id"))
        return original(message, **kwargs)

    app.dispatch = dispatch
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    preferences = directory / "Telegram-like"
    preferences.mkdir(exist_ok=True)
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
        encoding="utf-8",
    )
    env = os.environ.copy()
    env["PATH"] = str(args.qt_bin) + os.pathsep + env.get("PATH", "")
    env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
    env["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
    env["QML_IMPORT_PATH"] = str(args.qt_bin.parent / "qml")
    env["QT_QPA_PLATFORM"] = args.platform
    env["QT_SCALE_FACTOR"] = "1"
    env.pop("QT_SCREEN_SCALE_FACTORS", None)
    command = [
        str(args.binary.resolve()),
        "--ui-gif-runtime-smoke",
        "--host",
        "127.0.0.1",
        "--port",
        str(server.server_address[1]),
        "--user",
        "alice",
        "--password",
        "alice_pw",
        "--device",
        "gif-runtime-primary",
        "--cache-file",
        "",
        "--smoke-save-dir",
        str(directory),
    ]
    try:
        try:
            result = subprocess.run(
                command,
                cwd=REPO,
                env=env,
                text=True,
                encoding="utf-8",
                errors="replace",
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                timeout=args.app_timeout,
            )
            output = result.stdout
            code = result.returncode
        except subprocess.TimeoutExpired as error:
            raw = error.output or b""
            output = raw.decode("utf-8", errors="replace") if isinstance(raw, bytes) else raw
            output += (
                f"\nOwned GIF workflow process exceeded {args.app_timeout}s and was terminated.\n"
            )
            code = -1
        (directory / "desktop.log").write_text(output, encoding="utf-8")
        print(output, end="", flush=True)
        qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", output)
        records = [
            message
            for message in app.state.conversations["conv_alice_bob"].messages
            if message.get("attachment_id") in app.state.attachments
            and app.state.attachments[message["attachment_id"]].filename
            == "desktop-library-animation.mp4"
        ]
        observation = {
            "exit_code": code,
            "platform": args.platform,
            "theme": args.theme,
            "qt": list(qt.groups()) if qt else None,
            "operations": operations,
            "library_updates": updates,
            "distinct_update_sessions": len(update_sessions),
            "animation_messages": len(records),
            "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
            "validation_type": "real-product-path",
        }
        (directory / "observation.json").write_text(
            json.dumps(observation, indent=2) + "\n", encoding="utf-8"
        )
        if code:
            print(
                "[FAIL] composer GIF runtime; original trace, process log and SQLite retained",
                flush=True,
            )
            return 1
        assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
        assert (
            "desktop searched, animated, saved, synchronized and sent real service GIFs" in output
        )
        assert updates == [
            {"actor": "u_alice", "saved": True},
            {"actor": "u_alice", "saved": False},
        ], updates
        assert len(update_sessions) == 2, (
            "The remote GIF removal did not use an independent authenticated device"
        )
        assert len(records) == 2 and len({message["attachment_id"] for message in records}) == 2, (
            records
        )
        expected_document = {"kind": "animation", "width": 64, "height": 48, "duration_ms": 1000}
        assert all(
            message["sender_user_id"] == "u_alice"
            and message["document_media"] == expected_document
            for message in records
        )
        before = deepcopy(records)
        assert not app.state.gif_libraries["u_alice"].items
        reloaded = ServerApplication(db_file=str(database), attachment_dir=str(attachments))
        restored = [
            message
            for message in reloaded.state.conversations["conv_alice_bob"].messages
            if message.get("attachment_id") in reloaded.state.attachments
            and reloaded.state.attachments[message["attachment_id"]].filename
            == "desktop-library-animation.mp4"
        ]
        assert restored == before, "SQLite reload lost the actual source/sent GIF messages"
        assert not reloaded.state.gif_libraries["u_alice"].items
        assert (directory / "real-gif-library.png").is_file()
        observation["sqlite_reload"] = True
        (directory / "verification.json").write_text(
            json.dumps(observation, indent=2) + "\n", encoding="utf-8"
        )
        print(
            "[ok] real composer GIF animation/private copy/remote removal/send and SQLite reload",
            flush=True,
        )
        return 0
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=5)


if __name__ == "__main__":
    raise SystemExit(main())
