"""Actual native username consent, canonical links and Bot-session SDK over SQLite."""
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
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_business_bot_chats import connect, get
from scripts.validate_business_bot_execution import connections, fixture, incoming
from scripts.validate_business_bot_name import sdk_run
from scripts.validate_business_bot_photo import photo_state
from scripts.validate_business_bots import payload
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def run_case(args) -> dict:
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    options = {"db_file": str(evidence / "service.sqlite3")}
    app, registrations, identities = fixture(options)
    if args.case == "restore":
        with local_server(app) as endpoint, Peer(endpoint) as owner:
            owner.login("alice")
            payload(owner.request(MessageType.PROFILE_USERNAME_UPDATE_REQUEST,
                {"username": "restore_username"}), "profile_response")
        app = ServerApplication(**options, business_bot_registrations=registrations,
                                business_bot_execution_enabled=True)
        assert app.state.users["u_alice"].public_username == "restore_username"

    errors, trace = [], []
    original = app.dispatch
    bot_fault_seen = False
    owner_fault_seen = False
    stale_seen = False
    stale_body = None
    release_stale = threading.Event()

    def signal(name: str) -> None:
        (evidence / name).write_text("ready", encoding="utf-8")

    def barrier(name: str) -> None:
        deadline = time.monotonic() + 25
        while not (evidence / name).exists() and time.monotonic() < deadline:
            time.sleep(.01)
        assert (evidence / name).exists(), "Missing actual username checkpoint " + name

    def dispatch(message, **kwargs):
        nonlocal bot_fault_seen, owner_fault_seen, stale_seen, stale_body
        operation = message.get("type", "")
        bot_fault = (args.case == "save-failure" and not bot_fault_seen
                     and operation == MessageType.BUSINESS_BOT_SET_USERNAME_REQUEST.value)
        owner_fault = (args.case == "save-failure" and not owner_fault_seen
                       and operation == MessageType.PROFILE_USERNAME_UPDATE_REQUEST.value
                       and message.get("payload", {}).get("username") == "local_draft")
        if bot_fault or owner_fault:
            before = photo_state(app)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned native username save fault")):
                response = original(message, **kwargs)
            assert response["type"] == "error" and response["payload"]["code"] == "unknown"
            assert photo_state(app) == before
            bot_fault_seen = bot_fault_seen or bot_fault
            owner_fault_seen = owner_fault_seen or owner_fault
        else:
            response = original(message, **kwargs)
        if (args.case == "stale-read" and not stale_seen
                and operation == MessageType.PROFILE_GET_REQUEST.value
                and message.get("actor_user_id") == "u_alice"
                and (evidence / "username-owner-query-started").exists()):
            stale_seen = True
            stale_body = deepcopy(response)
            assert stale_body["type"] == "profile_response" and stale_body["payload"]["username"] == "bot_username"
            signal("username-owner-query-held")
            assert release_stale.wait(15), "Actual old desktop profile response was not released"
        if operation.startswith("business_bot") or operation in (
            "profile_get_request", "profile_username_check_request", "profile_username_update_request",
            "peer_profile_details_request",
        ):
            trace.append({"type": operation, "actor": message.get("actor_user_id"),
                          "request": deepcopy(message.get("payload", {})), "response_type": response["type"]})
        return response

    def sdk(endpoint: tuple, connection: dict, name: str, username: str, **extra) -> None:
        sdk_run(args.sdk_binary, endpoint, evidence, {"mode": "set-username",
            "owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "public_username": username, **extra}, name)

    def worker(endpoint: tuple) -> None:
        try:
            if args.case == "restore":
                return
            with Peer(endpoint) as bot, Peer(endpoint) as owner:
                bot.login("studio")
                owner.login("alice")
                if args.case == "peer":
                    connection = connections(bot)["connections"][0]
                    for stage, value in (("live", "live_username"), ("clear", "")):
                        barrier("username-peer-" + stage + "-ready")
                        sdk(endpoint, connection, "sdk-peer-" + stage, value)
                        assert app.state.users["u_alice"].public_username == value
                        signal("username-peer-" + stage + "-committed")
                    barrier("username-peer-owner-ready")
                    payload(owner.request(MessageType.PROFILE_USERNAME_UPDATE_REQUEST,
                        {"username": "owner_username"}), "profile_response")
                    signal("username-peer-owner-committed")
                    barrier("username-peer-retired-ready")
                    sdk(endpoint, connection, "sdk-peer-retired", "retired_username")
                    signal("username-peer-retired-committed")
                    return
                if args.case == "upgrade":
                    barrier("username-legacy-ready")
                    connection = connections(bot)["connections"][0]
                    assert connection["execution_permissions"] == 255
                    sdk(endpoint, connection, "sdk-legacy256-denied", "blocked_username",
                        expected_error="conversation_permission_denied")
                    assert app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] == 255
                    signal("username-legacy-checked")
                barrier("username-consent-ready")
                connection = connections(bot)["connections"][0]
                expected = 257 if args.case == "username-only" else 511
                assert connection["execution_permissions"] == expected
                assert get(owner)["execution_permissions"] == expected & 31
                if args.case == "save-failure":
                    sdk(endpoint, connection, "sdk-bot-save-failed", "bot_username", expected_error="unknown")
                    assert app.state.users["u_alice"].public_username == "alice"
                    signal("username-bot-fault-checked")
                    barrier("username-recover-ready")
                sdk(endpoint, connection, "sdk-username-saved", "bot_username")
                signal("username-committed")
                if args.case == "stale-read":
                    barrier("username-owner-query-held")
                    sdk(endpoint, connection, "sdk-stale-read-newer", "stale_username")
                    signal("username-remote-after-held")
                    barrier("username-old-result-release")
                    release_stale.set()
                    barrier("username-stale-read-checked")
                for stage, value in (("live", "live_username"), ("dirty", "different_username"),
                                     ("self", "self_username"), ("boundary", "a" + "z" * 31), ("clear", "")):
                    barrier("username-" + stage + "-ready")
                    sdk(endpoint, connection, "sdk-username-" + stage, value)
                    assert app.state.users["u_alice"].public_username == value
                    signal("username-" + stage + "-committed")
                    if stage == "dirty" and args.case == "save-failure":
                        barrier("username-owner-retry-ready")
                        assert owner_fault_seen and app.state.users["u_alice"].public_username == "local_draft"
                        signal("username-owner-retry-checked")
                barrier("username-revoked-ready")
                before = photo_state(app)
                sdk(endpoint, connection, "sdk-old-cid-denied", "forbidden_username",
                    expected_error="conversation_permission_denied")
                current = connections(bot)["connections"][0]
                assert not current["execution_permissions"] & 256
                sdk(endpoint, current, "sdk-revoked256-denied", "forbidden_username",
                    expected_error="conversation_permission_denied")
                assert photo_state(app) == before
                payload(owner.request(MessageType.PROFILE_USERNAME_UPDATE_REQUEST,
                    {"username": "restore_username"}), "profile_response")
                signal("username-revoked-checked")
        except BaseException as exc:
            errors.append(repr(exc))
            release_stale.set()

    with local_server(app) as endpoint:
        if args.case != "restore":
            with Peer(endpoint) as owner, Peer(endpoint) as bob:
                owner.login("alice")
                bob.login("bob")
                connect(owner, identities["studio"], permissions=1 if args.case == "username-only" else 255)
                incoming(bob, "Actual recent peer message for native username checks")
                if args.case == "upgrade":
                    connect(owner, identities["studio"], permissions=511)
                    app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] = 255
                    app.state.save_runtime_state()
                elif args.case == "peer":
                    connect(owner, identities["studio"], permissions=257)
                    payload(owner.request(MessageType.PROFILE_USERNAME_UPDATE_REQUEST,
                        {"username": "seed_username"}), "profile_response")
        original_login = app.state.users["u_alice"].login_username
        (evidence / "business-bot-username-input.json").write_text(json.dumps({
            "case": args.case, "theme": args.theme, "scale": args.scale}), encoding="utf-8")
        settings = evidence / "Telegram-like"
        settings.mkdir()
        (settings / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n", encoding="utf-8")
        environment = dict(os.environ)
        environment.update({"XDG_CONFIG_HOME": str(evidence),
            "PATH": str(args.qt_bin.resolve()) + os.pathsep + environment.get("PATH", ""),
            "QT_PLUGIN_PATH": str(args.qt_bin.parent / "plugins"),
            "QT_QPA_PLATFORM_PLUGIN_PATH": str(args.qt_bin.parent / "plugins/platforms"),
            "QT_SCALE_FACTOR": str(args.scale), "QT_AUTO_SCREEN_SCALE_FACTOR": "0"})
        environment.pop("QT_SCREEN_SCALE_FACTORS", None)
        fonts = Path(os.environ.get("SystemRoot", "C:/Windows")) / "Fonts"
        if sys.platform == "win32" and fonts.is_dir():
            environment.setdefault("QT_QPA_FONTDIR", str(fonts))
        screen = evidence / "screen.json"
        screen.write_text(json.dumps({"screens": [{"name": "Owned actual Bot username",
            "width": 1920 * args.scale, "height": 1080 * args.scale,
            "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}), encoding="utf-8")
        environment["QT_QPA_PLATFORM"] = "offscreen:configfile=" + Path(os.path.relpath(screen, ROOT)).as_posix()
        device = threading.Thread(target=worker, args=(endpoint,))
        device.start()
        result = None
        try:
            with patch.object(app, "dispatch", side_effect=dispatch):
                result = subprocess.run([str(args.binary.resolve()), "--ui-business-bots-smoke", "--host", endpoint[0],
                    "--port", str(endpoint[1]), "--user", "bob" if args.case == "peer" else "alice",
                    "--password", "bob_pw" if args.case == "peer" else "alice_pw",
                    "--device", "native-bot-username", "--cache-file", "", "--smoke-save-dir", str(evidence)],
                    cwd=ROOT, env=environment, capture_output=True, text=True,
                    encoding="utf-8", errors="replace", timeout=90)
        except subprocess.TimeoutExpired as exc:
            def decoded(value):
                return value.decode("utf-8", errors="replace") if isinstance(value, bytes) else value or ""
            (evidence / "desktop.log").write_text(decoded(exc.stdout) + decoded(exc.stderr), encoding="utf-8")
            raise
        finally:
            release_stale.set()
            device.join(30)
            (evidence / "trace.json").write_text(json.dumps(trace, indent=2), encoding="utf-8")
            (evidence / "worker-errors.json").write_text(json.dumps(errors), encoding="utf-8")
            if result:
                (evidence / "desktop.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        assert not device.is_alive(), "Owned username device did not finish"
    assert result and result.returncode == 0 and not errors, (
        result.returncode if result else None, errors, (result.stdout + result.stderr)[-3000:] if result else "")
    assert bot_fault_seen == owner_fault_seen == (args.case == "save-failure")
    assert stale_seen == (args.case == "stale-read")
    assert app.state.users["u_alice"].login_username == original_login
    assert "[bots-username]" in result.stdout
    images = {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in evidence.glob("*.png")}
    expected_images = {"normal": 11, "username-only": 11, "upgrade": 12, "save-failure": 13,
                       "stale-read": 11, "peer": 6, "restore": 3}
    assert len(images) == expected_images[args.case], images
    proof = {"case": args.case, "theme": args.theme, "scale": args.scale,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "sdk_sha256": hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest(),
        "bot_fault_seen": bot_fault_seen, "owner_fault_seen": owner_fault_seen,
        "stale_read_seen": stale_seen, "held_username": stale_body["payload"]["username"] if stale_body else None,
        "held_read_boundary": "One actual desktop owner profile_get; exact UI producer is unlogged.",
        "font_directory": environment.get("QT_QPA_FONTDIR"), "images": images,
        "canonical_production_reload": args.case == "restore", "login_preserved": True,
        "boundary": "Actual native/Core/Python SQLite/TCP path. Trusted registry/Premium/legacy/fault fixtures. Offscreen verification and canonical reload do not establish complete Windows/Linux/macOS UI/fonts/system integration or whole-stage acceptance."}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual native Bot username", args.case, args.theme, args.scale, flush=True)
    return proof


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--case", choices=("normal", "username-only", "upgrade", "save-failure", "stale-read", "peer", "restore"),
                        default="normal")
    run_case(parser.parse_args())


if __name__ == "__main__":
    main()
