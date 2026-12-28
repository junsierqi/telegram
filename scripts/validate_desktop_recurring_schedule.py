"""Exercise native recurring controls with the production SDK/push/Python/SQLite path."""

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

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.state import InMemoryState


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--platform", choices=("windows", "offscreen"), default="windows")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    assert not any(evidence.iterdir()), "Use fresh evidence; existing records are preserved"
    database = evidence / "service.sqlite3"
    blobs = evidence / "blobs"
    app = ServerApplication(db_file=str(database), attachment_dir=str(blobs))
    with app.state.account_settings_lock, app.state.persistence_guard():
        app.state.account_features["u_alice"] = {"premium": True}
        app.state.save_runtime_state()
    dispatch = app.dispatch
    wire: list[dict] = []
    legacy_capability = [False]
    capability_faults = [0]
    operations: list[str] = []
    fixture_errors: list[str] = []
    stopped = threading.Event()
    recorded = {
        MessageType.MESSAGE_SEND,
        MessageType.MESSAGE_SEND_FORMATTED,
        MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST,
        MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST,
        MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST,
        MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
        MessageType.MESSAGE_DELETE,
    }

    def observe(message: dict, **kwargs) -> dict:
        kind = message.get("type")
        session = app.state.sessions.get(message.get("session_id", ""))
        device = session.device_id if session else ""
        record = None
        if kind in recorded:
            record = {
                "type": kind,
                "actor": message.get("actor_user_id"),
                "device": device,
                "payload": deepcopy(message.get("payload", {})),
            }
            wire.append(record)
        response = dispatch(message, **kwargs)
        if record is not None:
            record["response_type"] = response.get("type")
            record["error_code"] = response.get("payload", {}).get("code", "")
        if (
            kind == MessageType.ACCOUNT_FEATURES_GET_REQUEST
            and device == "recurring-ui-primary"
            and legacy_capability[0]
        ):
            response["payload"].pop("scheduled_repeats_supported", None)
            capability_faults[0] += 1
        return response

    def control_owned_fixture() -> None:
        commands = [
            "revoke",
            "restore",
            "capability-off",
            "capability-on",
            "revoke-file",
            "restore-file",
        ]
        while not stopped.wait(0.01):
            for operation in commands:
                request = evidence / (operation + ".request")
                answer = evidence / (operation + ".ack")
                if not request.exists() or answer.exists():
                    continue
                try:
                    try:
                        assert request.read_text() == "owned-test-fixture\n"
                    except PermissionError:
                        continue
                    if operation in ("revoke", "restore", "revoke-file", "restore-file"):
                        with (
                            app.state.account_settings_lock,
                            app.state.persistence_guard(),
                        ):
                            app.state.account_features["u_alice"]["premium"] = operation in (
                                "restore",
                                "restore-file",
                            )
                            app.state.save_runtime_state()
                    else:
                        legacy_capability[0] = operation == "capability-off"
                    operations.append(operation)
                    answer.write_text(operation + "\n", encoding="utf-8")
                except Exception as error:
                    fixture_errors.append(repr(error))
                    stopped.set()

    app.dispatch = observe
    control = threading.Thread(target=control_owned_fixture, daemon=True)
    preferences = evidence / "Telegram-like"
    preferences.mkdir()
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
        encoding="utf-8",
    )
    env = os.environ.copy()
    env["PATH"] = str(args.qt_bin) + os.pathsep + env.get("PATH", "")
    env["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
    env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
    env["QT_QPA_PLATFORM"] = args.platform
    env["QT_FORCE_STDERR_LOGGING"] = "1"
    env["QT_SCALE_FACTOR"] = "1"
    env["TELEGRAM_LIKE_THEME"] = args.theme
    env.pop("QT_SCREEN_SCALE_FACTORS", None)
    control.start()
    try:
        with local_server(app) as address:
            command = [
                str(args.binary.resolve()),
                "--ui-recurring-schedule-smoke",
                "--host",
                str(address[0]),
                "--port",
                str(address[1]),
                "--user",
                "alice",
                "--password",
                "alice_pw",
                "--device",
                "recurring-ui-primary",
                "--conversation",
                "conv_alice_bob",
                "--cache-file",
                "",
                "--smoke-save-dir",
                str(evidence),
            ]
            try:
                result = subprocess.run(
                    command,
                    cwd=ROOT,
                    env=env,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                    timeout=120,
                )
            except subprocess.TimeoutExpired as error:
                partial = error.output or ""
                if isinstance(partial, bytes):
                    partial = partial.decode("utf-8", errors="replace")
                (evidence / "desktop.log").write_text(partial, encoding="utf-8")
                raise
            (evidence / "desktop.log").write_text(result.stdout, encoding="utf-8")
    finally:
        stopped.set()
        control.join(3)
        (evidence / "wire.json").write_text(json.dumps(wire, indent=2) + "\n", encoding="utf-8")
        (evidence / "fixture.json").write_text(
            json.dumps(
                {
                    "operations": operations,
                    "errors": fixture_errors,
                    "old_capability_responses": capability_faults[0],
                },
                indent=2,
            )
            + "\n",
            encoding="utf-8",
        )
    assert result.returncode == 0, result.stdout[-9000:]
    assert not fixture_errors and not control.is_alive()
    assert operations == [
        "revoke",
        "restore",
        "capability-off",
        "capability-on",
        "revoke-file",
        "restore-file",
    ]
    assert capability_faults[0] > 0
    qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout)
    assert qt and qt.groups() == (args.expected_qt_version, args.expected_qt_version)
    trace = json.loads((evidence / "recurring-ui-trace.json").read_text())
    assert len(trace["created"]) == 5 and len({row["id"] for row in trace["created"]}) == 5
    assert trace["production_push"] and trace["entitlement_failure_kept"]
    assert (
        trace["legacy_capability_kept"]
        and trace["batch_preserved_periods"]
        and trace["stashed_file_failure_kept"]
    )
    assert trace["unchanged_period_preserved"]
    assert trace["final_queue"] == 0 and trace["footer_labels"] == 7
    rejected = [row for row in wire if row["error_code"] == "schedule_repeat_premium_required"]
    assert len(rejected) == 2
    assert rejected[0]["payload"]["text"] == "Recurring UI text"
    assert rejected[1]["type"] == MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST
    assert not any(row["payload"].get("text") == "Recurring UI old server" for row in wire)
    init = [
        row for row in wire if row["type"] == MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST
    ]
    assert len(init) == 3 and sum(not row["error_code"] for row in init) == 2
    assert all(row["payload"]["options"]["schedule_repeat_period"] == 2592000 for row in init)
    edits = [
        row["payload"]
        for row in wire
        if row["type"] == MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST
    ]
    assert len(edits) == 5
    assert sum("schedule_repeat_period" not in row for row in edits) == 3
    assert sorted(
        row["schedule_repeat_period"] for row in edits if "schedule_repeat_period" in row
    ) == [0, 604800]
    assert (
        len([row for row in wire if row["type"] == MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST])
        == 2
    )
    restored = InMemoryState(db_file=str(database), seed_defaults=False)
    messages = restored.conversations["conv_alice_bob"].messages
    assert not any(row.get("scheduled") and not row.get("deleted") for row in messages)
    delivered = [
        row for row in messages if row.get("text") == "Recurring UI text" and not row.get("deleted")
    ]
    assert len(delivered) == 2 and all(
        not row.get("scheduled") and not row.get("schedule_repeat_period") for row in delivered
    )
    assert any(
        path.is_file() and path.read_bytes() == b"Actual recurring UI file bytes"
        for path in blobs.rglob("*")
    )
    (evidence / "verification.json").write_text(
        json.dumps(
            {
                "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
                "platform": args.platform,
                "theme": args.theme,
                "created_series": 5,
                "durable_reload": True,
                "production_push": True,
                "permission_denial": True,
                "stashed_file_failure_kept": True,
                "old_server_preflight": True,
                "batch_periods_preserved": True,
                "native_edits": 2,
                "time_only_edits": 3,
                "native_delete": True,
                "final_queue": 0,
                "footer_labels": 7,
            },
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )
    print(
        "Real native recurring text/reply/stash/files/push/edit/disable/Send Now/delete/SQLite checks passed"
    )


if __name__ == "__main__":
    main()
