"""Real owner consent/native name reload and Bot-session SDK over SQLite/TCP."""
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

from scripts.validate_business_bot_chats import CHAT, connect, get
from scripts.validate_business_bot_execution import connections, fixture, incoming
from scripts.validate_business_bot_name import intent, name_state, sdk_run
from server.server.protocol import MessageType
from scripts.validate_connection_resume import Peer, local_server


def run_case(args) -> dict:
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    app, _, identities = fixture({"db_file": str(evidence / "service.sqlite3")})
    errors, trace = [], []
    original = app.dispatch
    fault_seen = False

    def dispatch(message, **kwargs):
        nonlocal fault_seen
        operation = message.get("type", "")
        if args.case == "save-failure" and not fault_seen and operation == MessageType.BUSINESS_BOT_SET_NAME_REQUEST.value:
            before = name_state(app)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned native Bot name fault")):
                response = original(message, **kwargs)
            assert response["type"] == "error" and response["payload"]["code"] == "unknown"
            assert name_state(app) == before
            fault_seen = True
        else:
            response = original(message, **kwargs)
        if operation.startswith("business_bot") or operation == "profile_get_request":
            trace.append({"type": operation, "request": deepcopy(message.get("payload", {})),
                          "response_type": response["type"]})
        return response

    def barrier(name: str) -> None:
        deadline = time.monotonic() + 25
        while not (evidence / name).exists() and time.monotonic() < deadline:
            time.sleep(.01)
        assert (evidence / name).exists(), "Missing actual name checkpoint " + name

    def release(name: str) -> None:
        (evidence / name).write_text("ready", encoding="utf-8")

    def sdk(endpoint: tuple, connection: dict, name: str, first: str = "Bot Multi Word",
            last: str = "Family Multi Word", **extra) -> None:
        sdk_run(args.sdk_binary, endpoint, evidence,
            {"mode": "set-name", **intent(connection, first, last), **extra}, name)

    def worker(endpoint: tuple) -> None:
        try:
            with Peer(endpoint) as bot, Peer(endpoint) as owner:
                bot.login("studio")
                owner.login("alice")
                if args.case == "upgrade":
                    barrier("name-legacy-ready")
                    connection = connections(bot)["connections"][0]
                    assert connection["execution_permissions"] == 31
                    sdk(endpoint, connection, "sdk-legacy32-denied", expected_error="conversation_permission_denied")
                    assert app.state.users["u_alice"].first_name is None
                    release("name-legacy-checked")
                barrier("name-consent-ready")
                connection = connections(bot)["connections"][0]
                assert connection["execution_permissions"] == (33 if args.case == "name-only" else 63)
                assert get(owner)["execution_permissions"] == (1 if args.case == "name-only" else 31)
                if args.case == "save-failure":
                    sdk(endpoint, connection, "sdk-name-save-failed", expected_error="unknown")
                    assert app.state.users["u_alice"].first_name is None
                sdk(endpoint, connection, "sdk-name-saved")
                assert (app.state.users["u_alice"].first_name, app.state.users["u_alice"].last_name) == (
                    "Bot Multi Word", "Family Multi Word")
                release("name-committed")
                barrier("name-boundary-ready")
                sdk(endpoint, connection, "sdk-name-64-each", chr(0x1f600) * 64, chr(0x1f680) * 64)
                release("name-boundary-committed")
                barrier("name-revoked-ready")
                before = name_state(app)
                sdk(endpoint, connection, "sdk-old-cid-denied", expected_error="conversation_permission_denied")
                current = connections(bot)["connections"][0]
                assert not current["execution_permissions"] & 32
                sdk(endpoint, current, "sdk-revoked32-denied", expected_error="conversation_permission_denied")
                assert name_state(app) == before
                release("name-revoked-checked")
        except BaseException as exc:
            errors.append(repr(exc))

    with local_server(app) as endpoint:
        with Peer(endpoint) as owner, Peer(endpoint) as bob:
            owner.login("alice")
            bob.login("bob")
            connect(owner, identities["studio"], permissions=1 if args.case == "name-only" else 31)
            incoming(bob, "Actual recent peer message for native Bot message-policy checks")
            if args.case == "upgrade":
                connect(owner, identities["studio"], permissions=63)
                app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] = 31
                app.state.save_runtime_state()
        (evidence / "business-bot-name-input.json").write_text(json.dumps({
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
            "QT_SCALE_FACTOR": str(args.scale)})
        environment.pop("QT_SCREEN_SCALE_FACTORS", None)
        screen = evidence / "screen.json"
        screen.write_text(json.dumps({"screens": [{"name": "Owned actual Bot name",
            "width": 1920 * args.scale, "height": 1080 * args.scale,
            "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}), encoding="utf-8")
        environment["QT_QPA_PLATFORM"] = "offscreen:configfile=" + Path(os.path.relpath(screen, ROOT)).as_posix()
        device = threading.Thread(target=worker, args=(endpoint,))
        device.start()
        result = None
        try:
            with patch.object(app, "dispatch", side_effect=dispatch):
                result = subprocess.run([str(args.binary.resolve()), "--ui-business-bots-smoke", "--host", endpoint[0],
                    "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw",
                    "--device", "native-bot-name", "--cache-file", "", "--smoke-save-dir", str(evidence)],
                    cwd=ROOT, env=environment, capture_output=True, text=True,
                    encoding="utf-8", errors="replace", timeout=90)
        except subprocess.TimeoutExpired as exc:
            def decoded(value):
                return value.decode("utf-8", errors="replace") if isinstance(value, bytes) else value or ""
            (evidence / "desktop.log").write_text(decoded(exc.stdout) + decoded(exc.stderr), encoding="utf-8")
            raise
        finally:
            device.join(30)
            (evidence / "trace.json").write_text(json.dumps(trace, indent=2), encoding="utf-8")
            (evidence / "worker-errors.json").write_text(json.dumps(errors), encoding="utf-8")
            if result:
                (evidence / "desktop.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        assert not device.is_alive(), "Owned name device did not finish"
    assert result and result.returncode == 0 and not errors, (
        result.returncode if result else None, errors, (result.stdout + result.stderr)[-2500:] if result else "")
    assert fault_seen == (args.case == "save-failure")
    assert "[bots-name]" in result.stdout
    images = {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in evidence.glob("*.png")}
    assert len(images) == (6 if args.case == "upgrade" else 5)
    user = app.state.users["u_alice"]
    assert (user.first_name, user.last_name) == (chr(0x1f600) * 64, chr(0x1f680) * 64)
    proof = {"case": args.case, "theme": args.theme, "scale": args.scale,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "sdk_sha256": hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest(),
        "fault_witnessed": fault_seen, "images": images,
        "boundary": "Actual native owner consent and name reload via canonical Python SQLite and Bot own-session SDK. Trusted registry/Premium/old31/fault fixtures. No external provider/full-page/platform/stage acceptance."}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual native Bot name", args.case, args.theme, args.scale, flush=True)
    return proof


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--case", choices=("normal", "name-only", "upgrade", "save-failure"), default="normal")
    run_case(parser.parse_args())


if __name__ == "__main__":
    main()
