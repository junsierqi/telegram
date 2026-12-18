"""Owned SQLite/TCP Bot SDK replies delivered to the actual native desktop."""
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
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_chats import CHAT, connect, get
from scripts.validate_business_bot_execution import connections, events, incoming, reply_intent
from scripts.validate_business_bots import registered_fixture
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.services.business_bots import BusinessBotRegistration


def run_case(args, *, media_kind: str | None = None) -> dict:
    if media_kind is not None:
        from scripts.validate_business_bot_media_deletion_events import MEDIA_KINDS, observe_media
        from scripts.validate_business_bot_read import read_target
        assert media_kind in MEDIA_KINDS and args.case == "mark-read"
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    options = {"db_file": str(evidence / "service.sqlite3"), "attachment_dir": str(evidence / "blobs")}
    seed = ServerApplication(**options)
    registrations, identities = registered_fixture(seed)
    font_file = None
    username = "studio"
    name = "Studio exact"
    if args.case == "long-name":
        username = "long_native_bot"
        name = "工作室智能助手" * 8
        font_file = Path(os.environ.get("WINDIR", "C:/Windows")) / "Fonts/msyh.ttc"
        assert font_file.is_file(), "Named installed Windows CJK font fixture missing"
        created = seed.auth_service.register(username=username, password=username + "_pw",
            display_name=name, device_id="owned-execution-long-name")
        registrations += (BusinessBotRegistration(created["user_id"]),)
        identities["studio"] = created["user_id"]
    if args.case == "reconnect":
        # Actual persisted default-disabled configuration, then a fresh opted-in factory.
        legacy = ServerApplication(**options, business_bot_registrations=registrations)
        with local_server(legacy) as bootstrap, Peer(bootstrap) as owner:
            owner.login("alice")
            assert not connect(owner, identities["studio"])["execution_available"]
    app = ServerApplication(**options, business_bot_registrations=registrations,
                            business_bot_execution_enabled=True)
    if args.case == "read-upgrade":
        with local_server(app) as bootstrap, Peer(bootstrap) as owner:
            owner.login("alice")
            connect(owner, identities["studio"], permissions=7)
        app.state.account_features["u_alice"]["business_bot_runtime"].pop("activation_permissions")
        app.state.account_features["u_alice"]["business_bot_runtime"].pop("deletions", None)
        app.state.save_runtime_state()
    if args.case == "reconnect":
        assert app.business_bots.get("u_alice")["execution_reconnect_required"]
    (evidence / "business-bot-execution-input.json").write_text(json.dumps({
        "case": args.case, "theme": args.theme, "scale": args.scale,
        "bot_id": identities["studio"], "bot_name": name, "cjk_font": str(font_file) if font_file else ""}, ensure_ascii=False), encoding="utf-8")
    settings = evidence / "Telegram-like"
    settings.mkdir()
    (settings / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n", encoding="utf-8")
    environment = dict(os.environ)
    environment.update({"XDG_CONFIG_HOME": str(evidence),
        "PATH": str(args.qt_bin.resolve()) + os.pathsep + environment.get("PATH", ""),
        "QT_PLUGIN_PATH": str(args.qt_bin.parent / "plugins"),
        "QT_QPA_PLATFORM_PLUGIN_PATH": str(args.qt_bin.parent / "plugins/platforms"),
        "QT_SCALE_FACTOR": str(args.scale)})
    environment.pop("QT_SCREEN_SCALE_FACTORS", None)
    screen = evidence / "screen.json"
    screen.write_text(json.dumps({"screens": [{"name": "Owned actual Bot execution", "width": 1920 * args.scale,
        "height": 1080 * args.scale, "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}), encoding="utf-8")
    environment["QT_QPA_PLATFORM"] = "offscreen:configfile=" + Path(os.path.relpath(screen, ROOT)).as_posix()
    worker_errors, sdk_runs, trace = [], [], []
    original = app.dispatch

    def dispatch(message, **kwargs):
        result = original(message, **kwargs)
        if message.get("type", "").startswith("business_bot"):
            trace.append({"type": message["type"], "request": deepcopy(message.get("payload", {})),
                          "response_type": result.get("type"), "response": deepcopy(result.get("payload", {}))})
        return result

    def barrier(name: str) -> None:
        deadline = time.monotonic() + 25
        while not (evidence / name).exists() and time.monotonic() < deadline:
            time.sleep(0.01)
        assert (evidence / name).exists(), "Missing actual native barrier " + name

    def sdk(endpoint: tuple, scenario: dict, stem: str) -> None:
        source = evidence / (stem + ".json")
        source.write_text(json.dumps(scenario), encoding="utf-8")
        result = subprocess.run([str(args.sdk_binary.resolve()), str(endpoint[1]), str(source)],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
        (evidence / (stem + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (stem, result.stderr[-1200:])
        sdk_runs.append(stem)

    def bot_device(endpoint: tuple) -> None:
        try:
            if args.case in ("reconnect", "read-upgrade"):
                barrier("execution-legacy-ready")
                sdk(endpoint, {"mode": "connections", "username": username, "expected_count": 1 if args.case == "read-upgrade" else 0}, "sdk-legacy-inactive")
                if args.case == "reconnect":
                    sdk(endpoint, {"mode": "events", "username": username, "owner_user_id": "u_alice",
                        "connection_id": "business:u_alice:1", "expected_error": "conversation_permission_denied"},
                        "sdk-legacy-events-denied")
                else:
                    assert app.business_bots.get("u_alice")["pending_execution_permissions"] == 4
                    assert app.business_bots.get("u_alice")["execution_permissions"] == 3
                    with Peer(endpoint) as bot:
                        bot.login(username)
                        legacy_connection = connections(bot)["connections"][0]
                        legacy_target = events(bot, legacy_connection)["events"][-1]["message"]["message_id"]
                    sdk(endpoint, {"mode": "mark-read", "username": username, "owner_user_id": "u_alice",
                        "connection_id": legacy_connection["connection_id"], "pause_revision": legacy_connection["pause_revision"],
                        "conversation_id": CHAT, "message_id": legacy_target,
                        "expected_error": "conversation_permission_denied"}, "sdk-legacy-read-denied")
                (evidence / "execution-legacy-checked").write_text("ready", encoding="utf-8")
            if args.case in ("mark-read", "read-upgrade"):
                barrier("execution-read-unselected")
                with Peer(endpoint) as bob, Peer(endpoint) as bot:
                    bob.login("bob")
                    bot.login(username)
                    text = "Incoming to unselected native chat for Bot mark-read"
                    target = (read_target(bob, text, media_kind) if media_kind is not None
                              else incoming(bob, text))
                    connection = connections(bot)["connections"][0]
                    if media_kind is not None:
                        observed = observe_media(bot, connection, media_kind)
                        assert any(row["message"]["message_id"] == target["message_id"]
                                   for row in observed["events"])
                    before_marker = app.state.conversations[CHAT].read_markers.get("u_alice")
                    barrier("execution-read-observed")
                    assert app.state.conversations[CHAT].read_markers.get("u_alice") == before_marker
                    request = {"mode": "mark-read", "username": username, "owner_user_id": "u_alice",
                        "connection_id": connection["connection_id"], "pause_revision": connection["pause_revision"],
                        "conversation_id": CHAT, "message_id": target["message_id"],
                        "expected_last_read_message_id": target["message_id"], "expected_changed": 1}
                    sdk(endpoint, request, "sdk-native-mark-read")
                    sdk(endpoint, {**request, "expected_changed": 0}, "sdk-native-read-replay")
                    assert app.state.conversations[CHAT].read_markers["u_alice"] == target["message_id"]
                    assert app.state.conversations[CHAT].messages[-1]["private_read_at_ms"] > 0
                    (evidence / "execution-read-checked").write_text("ready", encoding="utf-8")
                    barrier("execution-read-rendered")
            barrier("execution-ready")
            with Peer(endpoint) as bot:
                bot.login(username)
                connection = connections(bot)["connections"][0]
                if args.case == "reconnect":
                    assert connection["configuration_revision"] == 3 and not events(bot, connection)["events"]
                    with Peer(endpoint) as bob:
                        bob.login("bob")
                        incoming(bob, "Actual new incoming after native reconnect")
                    assert len(events(bot, connection)["events"]) == 1
                request = reply_intent(connection, request_id="native-sdk-reply", text="Actual SDK native Bot reply")
                sdk(endpoint, {"mode": "reply", "username": username, **request}, "sdk-real-reply")
                sdk(endpoint, {"mode": "reply", "username": username, **request, "expected_replayed": 1}, "sdk-replay")
                (evidence / "execution-reply-checked").write_text("ready", encoding="utf-8")
                barrier("execution-paused-ready")
                with Peer(endpoint) as owner:
                    owner.login("alice")
                    paused = get(owner)
                assert not events(bot, connection)["events"]
                sdk(endpoint, {"mode": "reply", "username": username, **request,
                    "request_id": "native-paused-reply", "pause_revision": paused["pause_revision"],
                    "expected_error": "conversation_permission_denied"}, "sdk-paused-denied")
                if args.case in ("mark-read", "read-upgrade"):
                    sdk(endpoint, {"mode": "mark-read", "username": username, "owner_user_id": "u_alice",
                        "connection_id": connection["connection_id"], "pause_revision": paused["pause_revision"],
                        "conversation_id": CHAT, "message_id": target["message_id"],
                        "expected_error": "conversation_permission_denied"}, "sdk-native-paused-read-denied")
                (evidence / "execution-paused-checked").write_text("ready", encoding="utf-8")
                barrier("execution-removed-ready")
                sdk(endpoint, {"mode": "events", "username": username, "owner_user_id": "u_alice",
                    "connection_id": connection["connection_id"],
                    "expected_error": "conversation_permission_denied"}, "sdk-removed-events-denied")
                sdk(endpoint, {"mode": "reply", "username": username, **request,
                    "request_id": "native-removed-reply", "pause_revision": 2,
                    "expected_error": "conversation_permission_denied"}, "sdk-removed-reply-denied")
                if args.case in ("mark-read", "read-upgrade"):
                    sdk(endpoint, {"mode": "mark-read", "username": username, "owner_user_id": "u_alice",
                        "connection_id": connection["connection_id"], "pause_revision": 2,
                        "conversation_id": CHAT, "message_id": target["message_id"],
                        "expected_error": "conversation_permission_denied"}, "sdk-native-removed-read-denied")
                (evidence / "execution-removed-checked").write_text("ready", encoding="utf-8")
                barrier("execution-native-done")
        except BaseException as exception:
            worker_errors.append(repr(exception))

    with local_server(app) as endpoint:
        with Peer(endpoint) as owner, Peer(endpoint) as bob:
            owner.login("alice")
            bob.login("bob")
            connect(owner, identities["studio"], permissions=7 if args.case in ("mark-read", "read-upgrade") else 3)
            if args.case == "read-upgrade":
                app.state.account_features["u_alice"]["business_bot_runtime"].pop("activation_permissions", None)
                app.state.account_features["u_alice"]["business_bot_runtime"].pop("deletions", None)
                app.state.save_runtime_state()
            incoming(bob, "Actual incoming request for native Bot reply")
        before = len(app.state.conversations[CHAT].messages)
        worker = threading.Thread(target=bot_device, args=(endpoint,))
        worker.start()
        with patch.object(app, "dispatch", side_effect=dispatch):
            result = subprocess.run([str(args.binary.resolve()), "--ui-business-bots-smoke", "--host", endpoint[0],
                "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw", "--device", "native-bot-execution",
                "--cache-file", "", "--smoke-save-dir", str(evidence)], cwd=ROOT, env=environment,
                capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=90)
        worker.join(30)
        assert not worker.is_alive(), "Owned Bot device did not exit"
    log = result.stdout + result.stderr
    (evidence / "desktop.log").write_text(log, encoding="utf-8")
    (evidence / "trace.json").write_text(json.dumps(trace, indent=2), encoding="utf-8")
    assert result.returncode == 0 and not worker_errors, (result.returncode, worker_errors, log[-2000:])
    assert "[bots-execution]" in log and re.search(r"\[qt-version\] compile=6\.11\.3 runtime=6\.11\.3", log)
    assert len(app.state.conversations[CHAT].messages) == before + (2 if args.case in ("reconnect", "mark-read", "read-upgrade") else 1)
    assert app.state.conversations[CHAT].messages[-1]["business_bot"]["id"] == identities["studio"]
    assert not app.business_bot_chats.get("u_alice", CHAT)["paused"]
    assert [item["request"]["action"] for item in trace if item["type"] == "business_bot_chat_update_request"] == ["pause", "resume", "remove"]
    images = [{"name": path.name, "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
              for path in sorted(evidence.glob("*.png"))]
    assert "u_bob" in app.business_bots.get("u_alice")["configuration"]["recipients"]["exclude_users"]
    assert len(images) == (11 if args.case == "read-upgrade" else 9 if args.case in ("reconnect", "mark-read") else 7)
    geometry = []
    for image in images:
        witness = json.loads((evidence / (Path(image["name"]).stem + "-geometry.json")).read_text(encoding="utf-8"))
        assert witness["ready"] and witness["image"] == image["name"]
        assert witness["image_sha256"] == image["sha256"]
        assert witness["coordinate_space"] == "common-parent-logical-pixels"
        if image["name"] == "execution-settings.png":
            assert witness["sections"], "Actual settings recipient geometry witness missing"
        for section in witness["sections"]:
            selector, help_text = section["selector"], section["help"]
            assert selector["width"] > 0 and selector["height"] > 0
            assert selector["y"] + selector["height"] <= help_text["y"]
            for row in section["rows"]:
                assert selector["x"] <= row["x"] and selector["y"] <= row["y"]
                assert row["x"] + row["width"] <= selector["x"] + selector["width"]
                assert row["y"] + row["height"] <= selector["y"] + selector["height"]
                assert row["y"] + row["height"] <= help_text["y"]
        geometry.append(witness)
    font_fixture = None
    if font_file:
        font_fixture = json.loads((evidence / "execution-font.json").read_text(encoding="utf-8"))
        assert font_fixture["han_fallback_fixture"] and font_fixture["actual_name_glyphs_present"]
        font_fixture["file_sha256"] = hashlib.sha256(font_file.read_bytes()).hexdigest()
    proof = {"font_fixture": font_fixture, "case": args.case, "media_kind": media_kind, "theme": args.theme, "scale": args.scale, "sdk_runs": sdk_runs, "geometry": geometry,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "sdk_sha256": hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest(), "images": images,
        "boundary": "Actual native Qt6.11.3 and Bot-session SDK over owned TCP/SQLite; named trusted registry/Premium and installed CJK offscreen font fixtures. Other Bot rights/media/edit/delete and hardware acceptance remain open."}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual native Bot execution", args.case, args.theme, args.scale, flush=True)
    return proof


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--case", choices=("normal", "long-name", "reconnect", "mark-read", "read-upgrade"), default="normal")
    run_case(parser.parse_args())


if __name__ == "__main__":
    main()
