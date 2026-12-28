"""Actual native Edit composer through Core, durable Python and the Bot's own SDK session."""
from __future__ import annotations

import argparse
from copy import deepcopy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import threading
import time
import traceback
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_chats import CHAT, connect
from scripts.validate_business_bot_edits import EDIT_EVENTS, EDIT_FIELDS, edit_events, runtime, settings
from scripts.validate_business_bot_execution import connections, events, fixture, incoming
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def run_case(args) -> dict:
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    options = {"db_file": str(evidence / "service.sqlite3")}
    seed, registrations, identities = fixture(options)
    seed.state.conversations[CHAT].messages.clear()
    with local_server(seed) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        connect(owner, identities["studio"], permissions=3 if args.case == "read-only" else 1)
    if args.case == "legacy":
        for field in EDIT_FIELDS:
            runtime(seed).pop(field)
        seed.state.save_runtime_state()
    app = ServerApplication(**options, business_bot_registrations=registrations, business_bot_execution_enabled=True)
    draft = "Preserved ordinary text edit draft"
    original_text = "Original native edit target"
    edited_text = "Actual native text edit Ω🙂\nSecond line"
    (evidence / "business-bot-edit-input.json").write_text(json.dumps({
        "case": args.case, "theme": args.theme, "scale": args.scale,
        "draft": draft, "edited_text": edited_text}), encoding="utf-8")
    preferences = evidence / "Telegram-like"
    preferences.mkdir()
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n", encoding="utf-8")
    failures, trace = [], []
    original_dispatch = app.dispatch
    fault_seen = False
    canonical = {}
    sdk_trace = []
    sdk_actor = ""

    def signal(name: str) -> None:
        (evidence / name).write_text("ready", encoding="utf-8")

    def barrier(name: str) -> None:
        deadline = time.monotonic() + 25
        while not (evidence / name).exists() and time.monotonic() < deadline:
            time.sleep(.01)
        assert (evidence / name).exists(), "Missing actual edit checkpoint " + name

    def dispatch(message, **kwargs):
        nonlocal fault_seen
        operation = message.get("type", "")
        if (args.case == "save-failure" and not fault_seen
                and operation == MessageType.BUSINESS_BOTS_UPDATE_REQUEST.value):
            before = deepcopy(app.state.account_features)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned native edit consent fault")):
                response = original_dispatch(message, **kwargs)
            assert response["type"] == "error" and response["payload"]["code"] == "unknown"
            assert app.state.account_features == before
            fault_seen = True
        else:
            response = original_dispatch(message, **kwargs)
        trace.append({"type": operation, "actor": message.get("actor_user_id"), "response_type": response["type"]})
        return response

    def worker(endpoint: tuple) -> None:
        nonlocal sdk_actor
        try:
            with Peer(endpoint) as bot, Peer(endpoint) as owner:
                bot.login("studio")
                sdk_actor = bot.actor
                owner.login("alice")
                if args.case == "legacy":
                    barrier("edit-legacy-ready")
                    connection = connections(bot)["connections"][0]
                    before = deepcopy(app.state.account_features)
                    with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
                        current = connect(owner, identities["studio"], permissions=1)
                        assert current["edit_access_pending"] and save.call_count == 0
                    assert app.state.account_features == before
                    sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "edit-events", "owner_user_id": "u_alice",
                        "connection_id": connection["connection_id"], "expected_error": "conversation_permission_denied"},
                        "legacy-edit-denied")
                    signal("edit-legacy-checked")
                barrier("edit-active-ready")
                connection = connections(bot)["connections"][0]
                current = settings(owner)
                assert sdk_actor == current["configuration"]["bot_id"]
                assert current["edit_access_available"] and not current["edit_access_pending"]
                assert current["execution_permissions"] == (1 if args.case == "read-only" else 3)
                message = incoming(owner, original_text)
                created = events(bot, connection)
                assert len(created["events"]) == 1 and created["events"][0]["message"]["message_id"] == message["message_id"]
                cursor = created["next_event_id"]
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_count": 1,
                    "message_id": message["message_id"], "expected_text": original_text}, "consume-original")
                (evidence / "edit-target.json").write_text(json.dumps({
                    "message_id": message["message_id"], "original_text": original_text}), encoding="utf-8")
                signal("edit-target-ready")
                barrier("edit-ui-submitted")
                with app.chat_service.message_mutation():
                    row = next(value for value in app.state.conversations[CHAT].messages
                               if value["message_id"] == message["message_id"])
                    assert row["text"] == edited_text and row.get("edited") is True and not row.get("deleted")
                    canonical.update(deepcopy(row))
                actual = edit_events(bot, connection)
                assert len(actual["events"]) == 1 and actual["next_event_id"] == 1
                assert actual["events"][0]["message"]["message_id"] == message["message_id"]
                assert actual["events"][0]["message"]["text"] == edited_text
                assert not events(bot, connection, after=cursor)["events"]
                assert runtime(app)["next_event_id"] == cursor
                start = len(trace)
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "edit-events", "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_count": 1,
                    "message_id": message["message_id"], "expected_text": edited_text,
                    "expected_next_event_id": 1, "expected_has_more": 0}, "actual-native-edit-events")
                sdk_trace.extend(trace[start:])
                bot_calls = [row["type"] for row in sdk_trace if row["actor"] == sdk_actor]
                (evidence / "sdk-trace.json").write_text(json.dumps({
                    "bot_user_id": sdk_actor, "calls": sdk_trace, "bot_operations": bot_calls}, indent=2), encoding="utf-8")
                assert [operation for operation in bot_calls if operation.startswith("business_bot")] == [EDIT_EVENTS.value], (
                    "Unexpected Bot SDK operations", sdk_actor, bot_calls)
                assert not any(operation.startswith("attachment_fetch") for operation in bot_calls)
                signal("edit-sdk-checked")
        except BaseException:
            failures.append(traceback.format_exc())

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
    screen.write_text(json.dumps({"screens": [{"name": "Owned actual Bot edit", "width": 1920 * args.scale,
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
                    "--device", "native-bot-edit", "--cache-file", "", "--smoke-save-dir", str(evidence)],
                    cwd=ROOT, env=environment, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=90)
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
        assert not device.is_alive(), "Owned edit device did not finish"
    assert result and result.returncode == 0 and not failures, (
        result.returncode if result else None, failures, (result.stdout + result.stderr)[-2500:] if result else "")
    assert fault_seen == (args.case == "save-failure")
    assert "[bots-edits]" in result.stdout and canonical
    assert "compile=" + args.expected_qt_version + " runtime=" + args.expected_qt_version in result.stdout
    edited_calls = [row for row in trace if row["type"] in (
        MessageType.MESSAGE_EDIT.value, MessageType.MESSAGE_EDIT_FORMATTED.value)]
    assert len(edited_calls) == 1 and edited_calls[0]["actor"] == "u_alice"
    assert edited_calls[0]["response_type"] == "message_edited"
    restored = ServerApplication(**options, business_bot_registrations=registrations, business_bot_execution_enabled=True)
    row = next(value for value in restored.state.conversations[CHAT].messages if value["message_id"] == canonical["message_id"])
    assert row["text"] == edited_text and row.get("edited") is True
    assert restored.business_bots.get("u_alice")["edit_access_available"]
    assert runtime(restored)["next_edit_event_id"] == 1
    frame = json.loads((evidence / "edit-frame.json").read_text(encoding="utf-8"))
    assert frame["message_id"] == row["message_id"] and frame["edited_text"] == row["text"]
    assert all(frame[key] for key in ("draft_preserved", "edited_role", "actual_ui_submit"))
    images = {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in evidence.glob("*.png")}
    assert len(images) == (5 if args.case == "save-failure" else 4), images
    proof = {"case": args.case, "theme": args.theme, "scale": args.scale,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "sdk_sha256": hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest(), "images": images,
        "canonical_message": canonical, "actual_ui_edit": True, "sdk_exact_current_text": True,
        "bot_user_id": sdk_actor,
        "old_created_cursor_unchanged": True, "sdk_no_fallback": True, "sdk_trace": sdk_trace,
        "configuration_fault": fault_seen, "production_object_reload": True, "frame": frame,
        "boundary": "Actual native/Core/Python SQLite/TCP and Bot SDK. Named registry/Premium/legacy/fault/text fixtures. Object reload is not a service PID restart; separate process durability belongs to the API driver. Offscreen Qt-factor fixture, not physical DPR. Original images require actual inspection. No rich entity/attachment caption/deletion event/fullpage/platform/system integration or stage acceptance."}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
    print("[ok] actual native Bot text edit observations", args.case, args.theme, args.scale, flush=True)
    return proof


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--case", choices=("normal", "read-only", "legacy", "save-failure"), default="normal")
    run_case(parser.parse_args())


if __name__ == "__main__":
    main()
