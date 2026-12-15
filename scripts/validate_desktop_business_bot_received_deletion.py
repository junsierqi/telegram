"""Actual SQLite/TCP peer-sent received deletion consumed by native owner widgets."""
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
from scripts.validate_business_bot_execution import fixture, connections, incoming
from scripts.validate_business_bots import payload
from scripts.validate_connection_resume import Peer, local_server
from server.server.protocol import MessageType


def run_case(args) -> dict:
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    app, _, identities = fixture({"db_file": str(evidence / "service.sqlite3"),
        "attachment_dir": str(evidence / "blobs")})
    errors, sdk_runs, trace = [], [], []
    target = {}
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
            time.sleep(.01)
        assert (evidence / name).exists(), "Missing actual deletion barrier " + name

    def release(name: str) -> None:
        (evidence / name).write_text("ready", encoding="utf-8")

    def sdk(endpoint: tuple, scenario: dict, name: str) -> None:
        path = evidence / (name + ".json")
        path.write_text(json.dumps(scenario), encoding="utf-8")
        result = subprocess.run([str(args.sdk_binary.resolve()), str(endpoint[1]), str(path)],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
        (evidence / (name + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (name, result.stderr[-1600:])
        sdk_runs.append(name)

    def request(connection: dict, **extra) -> dict:
        return {"mode": "delete-received", "owner_user_id": "u_alice", "connection_id": connection["connection_id"],
            "pause_revision": connection["pause_revision"], "conversation_id": CHAT,
            "message_ids": [target["message_id"]], "request_id": "d" * 32, **extra}

    def worker(endpoint: tuple) -> None:
        try:
            with Peer(endpoint) as bot, Peer(endpoint) as owner, Peer(endpoint) as bob:
                bot.login("studio")
                owner.login("alice")
                bob.login("bob")
                if args.case == "upgrade":
                    barrier("deletion-legacy-ready")
                    current = app.business_bots.get("u_alice")
                    assert current["execution_permissions"] == 15 and current["pending_execution_permissions"] == 16
                    connection = connections(bot)["connections"][0]
                    sdk(endpoint, request(connection, expected_error="conversation_permission_denied"),
                        "sdk-legacy-deletion-denied")
                    assert not next(m for m in app.state.conversations[CHAT].messages
                                    if m["message_id"] == target["message_id"]).get("deleted")
                    release("deletion-legacy-checked")
                if args.case != "delete-only":
                    barrier("deletion-paused-ready")
                    connection = connections(bot)["connections"][0]
                    assert get(owner)["paused"]
                    sdk(endpoint, request(connection, expected_error="conversation_permission_denied"),
                        "sdk-paused-deletion-denied")
                    release("deletion-paused-checked")
                barrier("deletion-ready")
                connection = connections(bot)["connections"][0]
                assert connection["execution_permissions"] == (17 if args.case == "delete-only" else 31)
                intent = request(connection)
                sdk(endpoint, intent, "sdk-real-deletion")
                sdk(endpoint, {**intent, "expected_replayed": 1}, "sdk-deletion-replay")
                row = next(m for m in app.state.conversations[CHAT].messages
                           if m["message_id"] == target["message_id"])
                assert row["deleted"] and not row["text"] and "business_bot" not in row
                assert app.drafts_service.get("u_alice", CHAT).text == "Unfinished owner draft"
                runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
                assert len(runtime["deletions"]) == 1 and runtime["deletions"]["d" * 32]["permissions"] == 16
                assert "message_deletions" not in app.state.account_features["u_alice"]
                for peer in (owner, bob):
                    peer.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {})
                    deleted = [event for event in peer.pending if event.get("type") == "message_deleted"
                               and event["payload"]["message_id"] == target["message_id"]]
                    assert len(deleted) == 1 and deleted[0]["actor_user_id"] == "u_alice"
                    assert deleted[0]["unread_state"]["user_id"] == peer.actor
                release("deletion-committed")
                barrier("deletion-observed")
                barrier("deletion-removed-ready")
                sdk(endpoint, {**intent, "expected_error": "conversation_permission_denied"},
                    "sdk-revoked-deletion-replay-denied")
                release("deletion-removed-checked")
                barrier("deletion-native-done")
        except BaseException as exc:
            errors.append(repr(exc))

    with local_server(app) as endpoint:
        with Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
            owner.login("alice")
            bot.login("studio")
            bob.login("bob")
            connect(owner, identities["studio"], permissions=31)
            target.update(incoming(bob, "Actual received message to delete"))
            payload(owner.request(MessageType.DRAFT_SAVE_REQUEST, {"conversation_id": CHAT,
                "text": "Unfinished owner draft", "reply_to_message_id": ""}), "draft_save_response")
            if args.case == "delete-only":
                connect(owner, identities["studio"], permissions=17)
            elif args.case == "upgrade":
                runtime = app.state.account_features["u_alice"]["business_bot_runtime"]
                runtime["activation_permissions"] = 15
                app.state.save_runtime_state()
        (evidence / "business-bot-deletion-input.json").write_text(json.dumps({
            "case": args.case, "theme": args.theme, "scale": args.scale, "received": True,
            "bot_id": identities["studio"], "target_message_id": target["message_id"],
        }), encoding="utf-8")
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
        screen.write_text(json.dumps({"screens": [{"name": "Owned actual Bot deletion",
            "width": 1920 * args.scale, "height": 1080 * args.scale,
            "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}), encoding="utf-8")
        environment["QT_QPA_PLATFORM"] = "offscreen:configfile=" + Path(os.path.relpath(screen, ROOT)).as_posix()
        device = threading.Thread(target=worker, args=(endpoint,))
        device.start()
        try:
            with patch.object(app, "dispatch", side_effect=dispatch):
                result = subprocess.run([str(args.binary.resolve()), "--ui-business-bots-smoke", "--host", endpoint[0],
                    "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw",
                    "--device", "native-bot-received-deletion", "--cache-file", "", "--smoke-save-dir", str(evidence)],
                    cwd=ROOT, env=environment, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=90)
        except subprocess.TimeoutExpired as exc:
            def decoded(value):
                return value.decode("utf-8", errors="replace") if isinstance(value, bytes) else value or ""
            (evidence / "desktop.log").write_text(decoded(exc.stdout) + decoded(exc.stderr), encoding="utf-8")
            (evidence / "trace.json").write_text(json.dumps(trace, indent=2), encoding="utf-8")
            raise
        finally:
            device.join(30)
        assert not device.is_alive(), "Owned deletion device did not exit"
    log = result.stdout + result.stderr
    (evidence / "desktop.log").write_text(log, encoding="utf-8")
    (evidence / "trace.json").write_text(json.dumps(trace, indent=2), encoding="utf-8")
    assert result.returncode == 0 and not errors, (result.returncode, errors, log[-2200:])
    assert "[bots-received-deletion]" in log and re.search(r"\[qt-version\] compile=6\.11\.3 runtime=6\.11\.3", log)
    actions = [item["request"]["action"] for item in trace if item["type"] == "business_bot_chat_update_request"]
    assert actions == (["remove"] if args.case == "delete-only" else ["pause", "resume", "remove"])
    images, geometry = [], []
    for path in sorted(evidence.glob("*.png")):
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        witness = json.loads((evidence / (path.stem + "-geometry.json")).read_text())
        assert witness["ready"] and witness["image"] == path.name and witness["image_sha256"] == digest
        for section in witness["sections"]:
            selector, help_text = section["selector"], section["help"]
            assert selector["y"] + selector["height"] <= help_text["y"]
            for row in section["rows"]:
                assert selector["x"] <= row["x"] and selector["y"] <= row["y"]
                assert row["x"] + row["width"] <= selector["x"] + selector["width"]
                assert row["y"] + row["height"] <= selector["y"] + selector["height"]
        images.append({"name": path.name, "sha256": digest})
        geometry.append(witness)
    assert len(images) == (8 if args.case == "upgrade" else 4 if args.case == "delete-only" else 6)
    proof = {"case": args.case, "theme": args.theme, "scale": args.scale,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "sdk_sha256": hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest(),
        "sdk_runs": sdk_runs, "images": images, "geometry": geometry,
        "boundary": "Actual native Qt6.11.3, Bot own-session SDK/TCP/SQLite and scoped peer-sent received deletion. Named registry/Premium/legacy15 fixtures; no public owner inbox revoke, full media View/provider/full-stage acceptance."}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual native Bot received deletion", args.case, args.theme, args.scale, flush=True)
    return proof


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--case", choices=("normal", "delete-only", "upgrade"), default="normal")
    run_case(parser.parse_args())


if __name__ == "__main__":
    main()
