"""Actual native deletion confirmation through Core, durable Python and the Bot's own SDK."""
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
from scripts.validate_business_bot_deletion_events import DELETION_EVENTS, DELETION_FIELDS, deletion_events
from scripts.validate_business_bot_edits import edit_events, runtime, settings
from scripts.validate_business_bot_execution import connections, events, fixture, incoming
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def run_case(args, *, media_kind: str | None = None) -> dict:
    read_events = deletion_events
    fields = DELETION_FIELDS
    operation = DELETION_EVENTS
    sdk_mode = "deletion-events"
    capability = "deletion_events"
    counter = "next_deletion_event_id"
    if media_kind is not None:
        from scripts.validate_business_bot_media_deletion_events import (
            MEDIA_DELETION_EVENTS, MEDIA_FIELDS, MEDIA_KINDS, media_deletion_events, observe_media, post_media,
        )
        assert media_kind in MEDIA_KINDS
        read_events, fields, operation = media_deletion_events, MEDIA_FIELDS, MEDIA_DELETION_EVENTS
        sdk_mode, capability, counter = (
            "media-deletion-events", "media_deletion_events", "next_media_deletion_event_id")
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    options = {"db_file": str(evidence / "service.sqlite3")}
    if media_kind is not None:
        options["attachment_dir"] = str(evidence / "blobs")
    seed, registrations, identities = fixture(options)
    seed.state.conversations[CHAT].messages.clear()
    with local_server(seed) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        connect(owner, identities["studio"], permissions=3 if args.case == "read-only" else 1)
    if args.case == "legacy":
        for field in fields:
            runtime(seed).pop(field)
        seed.state.save_runtime_state()
    app = ServerApplication(**options, business_bot_registrations=registrations, business_bot_execution_enabled=True)
    draft = "Preserved ordinary deletion draft"
    original_text = "Actual native ordinary deletion target Ω🙂"
    (evidence / "business-bot-deletion-events-input.json").write_text(json.dumps({
        "case": args.case, "theme": args.theme, "scale": args.scale, "draft": draft,
        "media_feed": media_kind is not None}), encoding="utf-8")
    preferences = evidence / "Telegram-like"
    preferences.mkdir()
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n", encoding="utf-8")
    failures, trace, sdk_trace = [], [], []
    original_dispatch = app.dispatch
    config_fault = False
    deletion_fault = False
    canonical = {}
    sdk_actor = ""
    target_attachment_id = ""
    owner_hidden = False
    cancellation_checked = False

    def signal(name: str) -> None:
        (evidence / name).write_text("ready", encoding="utf-8")

    def barrier(name: str) -> None:
        deadline = time.monotonic() + 25
        while not (evidence / name).exists() and time.monotonic() < deadline:
            time.sleep(.01)
        assert (evidence / name).exists(), "Missing actual deletion checkpoint " + name

    def dispatch(message, **kwargs):
        nonlocal config_fault, deletion_fault
        operation = message.get("type", "")
        if (args.case == "config-save-failure" and not config_fault
                and operation == MessageType.BUSINESS_BOTS_UPDATE_REQUEST.value):
            before = deepcopy(app.state.account_features)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned native deletion consent fault")):
                response = original_dispatch(message, **kwargs)
            assert response["type"] == "error" and response["payload"]["code"] == "unknown"
            assert app.state.account_features == before
            config_fault = True
        elif (args.case == "delete-save-failure" and not deletion_fault
                and operation == MessageType.MESSAGE_DELETE_BATCH_REQUEST.value):
            features = deepcopy(app.state.account_features)
            rows = deepcopy(app.state.conversations[CHAT].messages)
            changes = deepcopy(app.state.conversations[CHAT].changes)
            views = deepcopy(app.state.history_views)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned native canonical deletion fault")):
                response = original_dispatch(message, **kwargs)
            assert response["type"] == "error" and response["payload"]["code"] == "unknown"
            assert app.state.account_features == features and app.state.history_views == views
            assert app.state.conversations[CHAT].messages == rows and app.state.conversations[CHAT].changes == changes
            deletion_fault = True
        else:
            response = original_dispatch(message, **kwargs)
        row = {"type": operation, "actor": message.get("actor_user_id"), "response_type": response["type"]}
        if operation == MessageType.MESSAGE_DELETE_BATCH_REQUEST.value:
            row["payload"] = deepcopy(message["payload"])
        trace.append(row)
        return response

    def worker(endpoint: tuple) -> None:
        nonlocal sdk_actor, owner_hidden, cancellation_checked, target_attachment_id
        try:
            with Peer(endpoint) as bot, Peer(endpoint) as owner:
                bot.login("studio")
                sdk_actor = bot.actor
                owner.login("alice")
                if args.case == "legacy":
                    barrier("deletion-events-legacy-ready")
                    connection = connections(bot)["connections"][0]
                    before = deepcopy(app.state.account_features)
                    with patch.object(app.state, "save_runtime_state", wraps=app.state.save_runtime_state) as save:
                        current = connect(owner, identities["studio"], permissions=1)
                        assert current[capability + "_pending"] and save.call_count == 0
                    assert app.state.account_features == before
                    sdk_run(args.sdk_binary, endpoint, evidence, {"mode": sdk_mode, "owner_user_id": "u_alice",
                        "connection_id": connection["connection_id"], "expected_error": "conversation_permission_denied"},
                        "legacy-deletion-events-denied")
                    signal("deletion-events-legacy-checked")
                barrier("deletion-events-active-ready")
                connection = connections(bot)["connections"][0]
                current = settings(owner)
                assert sdk_actor == current["configuration"]["bot_id"]
                assert current[capability + "_available"] and not current[capability + "_pending"]
                assert current["execution_permissions"] == (1 if args.case == "read-only" else 3)
                if media_kind is None:
                    message = incoming(owner, original_text)
                    created = events(bot, connection)
                else:
                    message = post_media(owner, media_kind, caption=original_text)
                    created = observe_media(bot, connection, media_kind)
                assert len(created["events"]) == 1 and created["events"][0]["message"]["message_id"] == message["message_id"]
                target_attachment_id = message.get("attachment_id", "")
                assert media_kind is None or target_attachment_id
                cursor = created["next_event_id"]
                if media_kind is None:
                    sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "events", "owner_user_id": "u_alice",
                        "connection_id": connection["connection_id"], "expected_count": 1,
                        "message_id": message["message_id"], "expected_text": original_text}, "consume-original")
                (evidence / "deletion-events-target.json").write_text(json.dumps({
                    "message_id": message["message_id"], "original_text": original_text,
                    "attachment_id": target_attachment_id}), encoding="utf-8")
                signal("deletion-events-target-ready")
                if args.case == "normal":
                    barrier("deletion-events-cancel-ready")
                    assert not read_events(bot, connection)["events"]
                    target = next(row for row in app.state.conversations[CHAT].messages
                                  if row["message_id"] == message["message_id"])
                    assert target["text"] == original_text and not target.get("deleted")
                    cancellation_checked = True
                    signal("deletion-events-cancel-checked")
                if args.case == "delete-save-failure":
                    barrier("deletion-events-failure-ready")
                    assert deletion_fault and not read_events(bot, connection)["events"]
                    target = next(row for row in app.state.conversations[CHAT].messages
                                  if row["message_id"] == message["message_id"])
                    assert target["text"] == original_text and not target.get("deleted")
                    assert message["message_id"] not in app.chat_service.hidden_message_ids(CHAT, "u_alice")
                    signal("deletion-events-failure-checked")
                barrier("deletion-events-ui-submitted")
                with app.chat_service.message_mutation():
                    row = next(value for value in app.state.conversations[CHAT].messages
                               if value["message_id"] == message["message_id"])
                    owner_hidden = message["message_id"] in app.chat_service.hidden_message_ids(CHAT, "u_alice")
                    if args.case == "own-only":
                        assert owner_hidden and not row.get("deleted") and row["text"] == original_text
                        assert message["message_id"] not in app.chat_service.hidden_message_ids(CHAT, "u_bob")
                    else:
                        assert row.get("deleted") is True and not row["text"] and not owner_hidden
                    canonical.update(deepcopy(row))
                actual = read_events(bot, connection)
                assert len(actual["events"]) == 1 and actual["next_event_id"] == 1
                assert actual["events"][0] == {"event_id": 1, "conversation_id": CHAT,
                    "peer_user_id": "u_bob", "message_id": message["message_id"]}
                assert not events(bot, connection, after=cursor)["events"] and not edit_events(bot, connection)["events"]
                assert runtime(app)["next_event_id"] == cursor and runtime(app)["next_edit_event_id"] == 0
                if media_kind is not None:
                    assert not deletion_events(bot, connection)["events"]
                    assert runtime(app)["next_deletion_event_id"] == 0
                start = len(trace)
                sdk_run(args.sdk_binary, endpoint, evidence, {"mode": sdk_mode, "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"], "expected_count": 1,
                    "message_id": message["message_id"], "conversation_id": CHAT, "peer_user_id": "u_bob",
                    "expected_next_event_id": 1, "expected_has_more": 0}, "actual-native-deletion-events")
                sdk_trace.extend(trace[start:])
                bot_calls = [row["type"] for row in sdk_trace if row["actor"] == sdk_actor]
                (evidence / "sdk-trace.json").write_text(json.dumps({
                    "bot_user_id": sdk_actor, "calls": sdk_trace, "bot_operations": bot_calls}, indent=2), encoding="utf-8")
                assert [value for value in bot_calls if value.startswith("business_bot")] == [operation.value]
                assert not any(value.startswith("attachment_fetch") for value in bot_calls)
                signal("deletion-events-sdk-checked")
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
    screen.write_text(json.dumps({"screens": [{"name": "Owned actual Bot deletion", "width": 1920 * args.scale,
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
                    "--device", "native-bot-deletion-events", "--cache-file", "", "--smoke-save-dir", str(evidence)],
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
        assert not device.is_alive(), "Owned deletion device did not finish"
    assert result and result.returncode == 0 and not failures, (
        result.returncode if result else None, failures, (result.stdout + result.stderr)[-2500:] if result else "")
    assert config_fault == (args.case == "config-save-failure")
    assert deletion_fault == (args.case == "delete-save-failure")
    assert cancellation_checked == (args.case == "normal")
    assert "[bots-deletion-events]" in result.stdout and canonical
    assert "compile=" + args.expected_qt_version + " runtime=" + args.expected_qt_version in result.stdout
    ordinary_calls = [row for row in trace if row["type"] == MessageType.MESSAGE_DELETE_BATCH_REQUEST.value]
    assert len(ordinary_calls) == (2 if deletion_fault else 1)
    assert all(row["actor"] == "u_alice" and row["payload"]["message_ids"] == [canonical["message_id"]]
               and row["payload"]["for_everyone"] == (args.case != "own-only") for row in ordinary_calls)
    assert ordinary_calls[-1]["response_type"] == "message_delete_batch_response"
    restored = ServerApplication(**options, business_bot_registrations=registrations, business_bot_execution_enabled=True)
    row = next(value for value in restored.state.conversations[CHAT].messages
               if value["message_id"] == canonical["message_id"])
    assert row == canonical
    assert (canonical["message_id"] in restored.chat_service.hidden_message_ids(CHAT, "u_alice")) == owner_hidden
    assert restored.business_bots.get("u_alice")[capability + "_available"]
    assert runtime(restored)[counter] == 1
    frame = json.loads((evidence / "deletion-events-frame.json").read_text())
    assert frame["message_id"] == canonical["message_id"] and frame["for_everyone"] == (args.case != "own-only")
    assert all(frame[key] for key in (
        "draft_preserved", "row_removed", "actual_ui_submit", "scope_controls_fully_visible"))
    if media_kind is not None:
        assert frame["original_attachment_id"] == target_attachment_id
    body_probe = None
    if media_kind in ("sticker", "video_note"):
        probe_dir = evidence / ("sticker-body-probe" if media_kind == "sticker" else "round-video-body-probe")
        body_probe = json.loads((probe_dir / "proof.json").read_text())
        assert body_probe["raw_text"] == original_text
        assert body_probe["attachment_id"] == target_attachment_id
        assert all(body_probe[key] for key in ("raw_text_preserved", "same_size", "same_pixels"))
        body_probe["images"] = {
            name: hashlib.sha256((probe_dir / name).read_bytes()).hexdigest()
            for name in ("actual.png", "empty-control.png")
        }
    images = {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in evidence.glob("*.png")}
    assert len(images) == (5 if args.case in ("config-save-failure", "delete-save-failure") else 4), images
    proof = {"case": args.case, "theme": args.theme, "scale": args.scale, "media_kind": media_kind,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "sdk_sha256": hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest(), "images": images,
        "canonical_message": canonical, "original_attachment_id": target_attachment_id,
        "sticker_body_probe": body_probe if media_kind == "sticker" else None,
        "round_video_body_probe": body_probe if media_kind == "video_note" else None,
        "owner_hidden": owner_hidden, "actual_ui_deletion": True,
        "sdk_exact_ID_only_notice": True, "bot_user_id": sdk_actor, "old_cursors_unchanged": True,
        "sdk_no_fallback": True, "configuration_fault": config_fault, "deletion_fault": deletion_fault,
        "cancel_preserved_message": cancellation_checked, "production_object_reload": True, "frame": frame,
        "boundary": "Actual native confirmation/checkbox/Delete/Core/Python SQLite/TCP and Bot SDK. Named registry/Premium/legacy/fault/text or supported-media fixtures; object reload is not new service PID. Offscreen Qt-factor fixture, not physical DPR/context-menu gesture/fullpage/platform/system integration/stage acceptance. Current original images require actual inspection."}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
    print("[ok] actual native Bot deletion observations", args.case, args.theme, args.scale, flush=True)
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
    parser.add_argument("--case", choices=("normal", "read-only", "legacy", "config-save-failure", "own-only", "delete-save-failure"), default="normal")
    run_case(parser.parse_args())


if __name__ == "__main__":
    main()
