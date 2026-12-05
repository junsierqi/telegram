"""Real scheduled upload UI/SDK/service under explicitly gated snapshot delivery."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import local_server
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.state import InMemoryState


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--platform", choices=("windows", "offscreen"), default="windows")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--read-failure", action="store_true")
    parser.add_argument("--switch-peer", action="store_true")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    if args.switch_peer and not args.read_failure:
        parser.error("--switch-peer requires --read-failure")
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    database = evidence / "service.sqlite3"
    assert not database.exists(), "Use fresh evidence; existing records are preserved"
    app = ServerApplication(db_file=str(database))
    dispatch = app.dispatch
    failed_reads = [0]
    wire = []
    sent_now = []

    def observe(message: dict, **kwargs) -> dict:
        kind = message.get("type")
        if (
            kind == MessageType.SCHEDULED_MESSAGES_LIST_REQUEST
            and args.read_failure
            and not failed_reads[0]
        ):
            session = next(
                (
                    entry
                    for entry in app.state.sessions_for_user("u_alice")
                    if entry.session_id == message.get("session_id")
                ),
                None,
            )
            if session and session.device_id == "scheduled-snapshot-native":
                failed_reads[0] += 1
                return app._error_response(
                    correlation_id=message["correlation_id"],
                    session_id=message["session_id"],
                    actor_user_id=message["actor_user_id"],
                    message=ServiceError(
                        ErrorCode.UNKNOWN, "Owned initial scheduled snapshot read failure"
                    ),
                )
        response = dispatch(message, **kwargs)
        if kind in (
            MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST,
            MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST,
        ):
            wire.append(
                {
                    "type": kind,
                    "actor": message.get("actor_user_id"),
                    "request": message.get("payload"),
                    "response": response.get("payload"),
                }
            )
        if kind == MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST:
            assert response["type"] == MessageType.MESSAGE_DELIVER
            sent_now.append(message["payload"]["message_id"])
        return response

    (evidence / "scheduled-snapshot-input.json").write_text(
        json.dumps({"read_failure": args.read_failure, "switch_peer": args.switch_peer}),
        encoding="utf-8",
    )
    preferences = evidence / "Telegram-like"
    preferences.mkdir(exist_ok=True)
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
        encoding="utf-8",
    )
    env = os.environ.copy()
    env["PATH"] = str(args.qt_bin) + os.pathsep + env.get("PATH", "")
    env["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
    env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
    env["QML_IMPORT_PATH"] = str(args.qt_bin.parent / "qml")
    env["QT_QPA_PLATFORM"] = args.platform
    env["QT_FORCE_STDERR_LOGGING"] = "1"
    env["QT_SCALE_FACTOR"] = "1"
    env.pop("QT_SCREEN_SCALE_FACTORS", None)
    with local_server(app) as address, patch.object(app, "dispatch", side_effect=observe):
        command = [
            str(args.binary.resolve()),
            "--ui-scheduled-snapshot-smoke",
            "--host",
            str(address[0]),
            "--port",
            str(address[1]),
            "--user",
            "alice",
            "--password",
            "alice_pw",
            "--device",
            "scheduled-snapshot-bootstrap",
            "--conversation",
            "conv_alice_bob",
            "--cache-file",
            "",
            "--smoke-save-dir",
            str(evidence),
        ]
        result = subprocess.run(
            command,
            cwd=ROOT,
            env=env,
            text=True,
            encoding="utf-8",
            errors="replace",
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=120,
        )
        (evidence / "desktop.log").write_text(result.stdout, encoding="utf-8")
        (evidence / "upload-wire.json").write_text(
            json.dumps(wire, indent=2) + "\n", encoding="utf-8"
        )
        assert result.returncode == 0, result.stdout[-7000:]
        qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout)
        assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
        assert failed_reads[0] == int(args.read_failure)
        if args.switch_peer:
            navigation = json.loads((evidence / "scheduled-retry-navigation.json").read_text())
            assert navigation["stage"] == "recovered-on-normal-return"
            assert navigation["reads"] == 3 and navigation["ready"] and not navigation["pending"]
        trace = json.loads((evidence / "scheduled-snapshot-trace.json").read_text())
        assert trace["actor"] == "u_alice" and len(trace["cases"]) == 3
        assert [case["mode"] for case in trace["cases"]] == ["text", "animation", "video-file"]
        assert all(case["held_empty"] and case["race_reads"] == 2 for case in trace["cases"])
        assert sent_now == [case["message_id"] for case in trace["cases"]]
        initializations = [
            row
            for row in wire
            if row["type"] == MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST
        ]
        assert len(initializations) == 3
        assert all(
            row["actor"] == "u_alice"
            and row["request"]["options"]["silent"]
            and row["request"]["options"]["scheduled_at_ms"] == case["due_ms"]
            for row, case in zip(initializations, trace["cases"])
        )
    restored = InMemoryState(db_file=str(database), seed_defaults=False)
    messages = [
        row
        for row in restored.conversations["conv_alice_bob"].messages
        if row["message_id"] in sent_now
    ]
    assert len(messages) == 3 and all(not row.get("scheduled") for row in messages)
    assert len({row["attachment_id"] for row in messages}) == 3
    for row in messages:
        attachment = restored.attachments[row["attachment_id"]]
        assert attachment.filename.startswith("scheduled-snapshot-")
        assert attachment.size_bytes > 0 and row["silent"]
    assert not any(
        row.get("scheduled") for row in restored.conversations["conv_alice_bob"].messages
    )
    (evidence / "verification.json").write_text(
        json.dumps(
            {
                "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
                "platform": args.platform,
                "theme": args.theme,
                "gated_cases": 3,
                "read_failure_injected": bool(failed_reads[0]),
                "navigation_recovery": args.switch_peer,
                "durable_reload": True,
                "unique_attachments": 3,
                "native_send_now": 3,
            },
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )
    print(
        "Real scheduled snapshot pending-force/attachment queue/native Send Now/SQLite checks passed"
    )


if __name__ == "__main__":
    main()
