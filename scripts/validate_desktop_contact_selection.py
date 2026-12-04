"""Run native Contacts selection against an owned TCP service and SQLite database."""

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
import threading
import time
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))

from scripts.validate_contact_batch import Peer, durable_state, seed_users, state_view
from scripts.validate_contact_selection_sdk import seed_contacts
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType


def run_case(args: argparse.Namespace, mode: str) -> dict:
    evidence = args.evidence_dir / (args.theme + "-" + mode)
    evidence.mkdir(parents=True, exist_ok=True)
    database = evidence / "service.sqlite3"
    if database.exists():
        raise RuntimeError("Use a fresh evidence directory; existing service data is preserved")
    app = ServerApplication(db_file=str(database))
    ids = seed_users(app)
    server = ThreadedControlPlaneServer(("127.0.0.1", 0), app)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    calls = []
    commits = []
    original_dispatch = app.dispatch
    original_save = app.contacts_service._save_owner

    def observe_save(owner, contacts, aliases, notes):
        original_save(owner, contacts, aliases, notes)
        commits.append(owner)

    def dispatch(message, **kwargs):
        if message.get("type") != MessageType.CONTACT_REMOVE_MANY:
            return original_dispatch(message, **kwargs)
        calls.append(deepcopy(message["payload"]["target_user_ids"]))
        time.sleep(0.4)  # Owned transport delay exposes the actual pending UI state.
        if mode == "save-failure" and len(calls) == 1:
            with patch.object(
                app.state, "save_runtime_state", side_effect=OSError("Owned SQLite failure fixture")
            ):
                return original_dispatch(message, **kwargs)
        return original_dispatch(message, **kwargs)

    try:
        seed_contacts(app, server.server_address, ids)
        with Peer(server.server_address) as bob:
            bob.login("bob")
            assert (
                bob.request(
                    MessageType.CONTACT_ADD,
                    {
                        "target_user_id": ids["alice"],
                        "display_name": "Foreign private alias",
                        "note": {"text": "Foreign private note"},
                    },
                )["type"]
                == "contact_list_response"
            )
        before = state_view(app)
        (evidence / "contact-selection-input.json").write_text(
            json.dumps(dict(ids, **{"case": mode})), encoding="utf-8"
        )
        preferences = evidence / "Telegram-like"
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
            "--ui-contact-selection-smoke",
            "--host",
            "127.0.0.1",
            "--port",
            str(server.server_address[1]),
            "--user",
            "alice",
            "--password",
            "alice_pw",
            "--device",
            "contact-selection-native",
            "--cache-file",
            "",
            "--smoke-save-dir",
            str(evidence.resolve()),
        ]
        with (
            patch.object(app, "dispatch", side_effect=dispatch),
            patch.object(app.contacts_service, "_save_owner", side_effect=observe_save),
        ):
            result = subprocess.run(
                command,
                cwd=REPO,
                env=env,
                text=True,
                encoding="utf-8",
                errors="replace",
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                timeout=75,
            )
        (evidence / "desktop.log").write_text(result.stdout, encoding="utf-8")
        print(result.stdout, end="", flush=True)
        assert result.returncode == 0, (mode, result.returncode)
        qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout)
        assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
        expected_calls = 2 if mode == "save-failure" else 1
        assert len(calls) == expected_calls and len(commits) == 1, (calls, commits)
        assert all(len(call) == 2 and set(call) == {ids["bob"], ids["carol"]} for call in calls), (
            calls
        )
        after = state_view(app)
        assert after[0][ids["alice"]] == [ids["dana"]], after[0]
        for index in (1, 2):
            assert after[index][ids["alice"]] == {
                ids["dana"]: before[index][ids["alice"]][ids["dana"]]
            }
        for index in range(3):
            assert {k: v for k, v in before[index].items() if k != ids["alice"]} == {
                k: v for k, v in after[index].items() if k != ids["alice"]
            }, "Batch altered another account"
        reloaded = ServerApplication(db_file=str(database))
        assert durable_state(state_view(reloaded)) == durable_state(after), (
            "SQLite reload lost the batch"
        )
        proof = {
            "case": mode,
            "theme": args.theme,
            "platform": args.platform,
            "validation_type": "real-product-path",
            "calls": calls,
            "commits": commits,
            "qt": list(qt.groups()),
            "sqlite_reload": True,
            "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        }
        (evidence / "verification.json").write_text(
            json.dumps(proof, indent=2) + "\n", encoding="utf-8"
        )
        return proof
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=5)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument(
        "--platform",
        choices=("windows", "offscreen"),
        default="windows" if sys.platform == "win32" else "offscreen",
    )
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument(
        "--case",
        choices=("normal", "save-failure", "close-pending", "stale-context"),
        action="append",
    )
    args = parser.parse_args()
    assert args.binary.is_file() and (args.qt_bin / "Qt6Core.dll").is_file()
    results = [
        run_case(args, mode)
        for mode in args.case or ("normal", "save-failure", "close-pending", "stale-context")
    ]
    print(f"[ok] {len(results)} native contact-selection service workflows", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
