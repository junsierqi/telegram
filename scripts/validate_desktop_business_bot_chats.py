"""Actual native owner per-chat controls; executor remains unavailable."""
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
service_root = (Path(sys.argv[sys.argv.index("--service-source") + 1]).resolve()
                if "--service-source" in sys.argv else ROOT)
sys.path.insert(0, str(service_root))

from scripts.validate_business_bots import configuration, payload, registered_fixture
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType, make_envelope

CASES = ("normal", "nonpremium", "read-only", "load-retry", "save-retry", "conflict", "lost",
         "unknown-retry", "rebind", "retire", "private", "retired-source", "capacity", "own-settings", "own-disconnect", "deleted-bot", "long-name", "empty-selected", "ineligible", "old")
CHAT = "conv_alice_bob"


def run_case(args) -> dict:
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    options = {"db_file": str(evidence / "service.sqlite3"), "attachment_dir": str(evidence / "blobs")}
    seed = ServerApplication(**options)
    registrations, identities = registered_fixture(seed)
    if args.case == "long-name":
        from server.server.services.business_bots import BusinessBotRegistration
        created = seed.auth_service.register(username="long_name_bot", password="long_name_bot_pw",
            display_name="W" * 64, device_id="owned-native-long-name")
        registrations += (BusinessBotRegistration(created["user_id"]),)
        identities["studio"] = created["user_id"]
    if args.case == "ineligible":
        from server.server.services.business_bots import BusinessBotRegistration
        registrations += (BusinessBotRegistration("u_bob"),)
    app = ServerApplication(**options, business_bot_registrations=registrations)
    with local_server(app) as endpoint, Peer(endpoint) as owner:
        owner.login("alice")
        desired = configuration(identities["studio"], permissions=1 if args.case in {"read-only", "capacity"} else 3)
        if args.case == "capacity":
            peers = []
            for index in range(100):
                username = "native_bot_capacity_" + str(index)
                created = app.auth_service.register(username=username, password=username + "_pw",
                    display_name="Owned native capacity " + str(index), device_id="native-owned-capacity-" + str(index))
                peers.append(created["user_id"])
            desired["recipients"]["exclude_users"] = sorted(peers)
        if args.case == "empty-selected":
            desired["recipients"].update(all_except=False, include_users=["u_bob"])
        saved = payload(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST,
            {"revision": 0, "configuration": desired}))
        assert saved["revision"] == 1
        if args.case == "empty-selected":
            with Peer(endpoint) as bob:
                bob.login("bob")
                deleted = bob.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "bob_pw"})
                assert deleted["type"] == "account_delete_response", deleted
            current = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
            assert current["revision"] == 2 and not current["configuration"]["recipients"]["all_except"]
            assert current["configuration"]["recipients"]["include_users"] == []
    if args.case == "nonpremium":
        app.state.account_features["u_alice"]["premium"] = False
        app.state.save_runtime_state()
    if args.case == "retired-source":
        app.business_bots._registrations.pop(identities["studio"])
    (evidence / "business-bot-chat-input.json").write_text(json.dumps({
        "case": args.case, "theme": args.theme, "scale": args.scale}), encoding="utf-8")
    settings = evidence / "Telegram-like"
    settings.mkdir()
    (settings / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n", encoding="utf-8")
    environment = dict(os.environ)
    environment.update({"XDG_CONFIG_HOME": str(evidence), "PATH": str(args.qt_bin.resolve()) + os.pathsep + environment.get("PATH", ""),
        "QT_PLUGIN_PATH": str(args.qt_bin.parent / "plugins"),
        "QT_QPA_PLATFORM_PLUGIN_PATH": str(args.qt_bin.parent / "plugins/platforms"),
        "QT_QPA_PLATFORM": args.platform, "QT_SCALE_FACTOR": str(args.scale)})
    environment.pop("QT_SCREEN_SCALE_FACTORS", None)
    if args.platform == "offscreen":
        screen = evidence / "screen.json"
        screen.write_text(json.dumps({"screens": [{"name": "Owned Bot Chat test", "width": 1920 * args.scale,
            "height": 1080 * args.scale, "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}), encoding="utf-8")
        environment["QT_QPA_PLATFORM"] = "offscreen:configfile=" + Path(os.path.relpath(screen, ROOT)).as_posix()
    original_dispatch = app.dispatch
    original_save = app.state.save_runtime_state
    trace, failures, competing, dropped, worker_errors = [], [], [], [], []
    initial_messages = deepcopy(app.state.conversations[CHAT].messages)
    initial_features = deepcopy(app.state.account_features)
    initial_configuration = deepcopy(app.business_bots.get("u_alice"))

    def failure(message, text):
        reply = make_envelope(MessageType.ERROR, correlation_id=message["correlation_id"],
            session_id=message["session_id"], actor_user_id=message["actor_user_id"], sequence=message["sequence"])
        reply["payload"] = {"code": "unknown", "message": text}
        return reply

    def save():
        if (args.case == "save-retry" and not failures
                and app.state.account_features["u_alice"].get("business_bot_chats", {}).get("paused_users")):
            failures.append("durable-save")
            raise OSError("Owned bot chat save failure")
        original_save()

    def dispatch(message, **keywords):
        operation = message.get("type", "")
        is_get = operation == "business_bot_chat_get_request"
        is_update = operation == "business_bot_chat_update_request"
        committed = bool(app.state.account_features["u_alice"].get("business_bot_chats", {}).get("paused_users"))
        if is_get and not failures and (args.case == "load-retry" or (args.case == "unknown-retry" and committed)):
            failures.append("initial-read" if not committed else "unconfirmed-readback")
            result = failure(message, "Owned bot chat read failure")
        else:
            if args.case == "conflict" and is_update and not competing:
                with Peer(endpoint) as owner:
                    owner.login("alice")
                    configuration_now = payload(owner.request(MessageType.BUSINESS_BOTS_GET_REQUEST, {}))
                    changed = deepcopy(configuration_now["configuration"])
                    changed["permissions"] = 1
                    competing.append(payload(owner.request(MessageType.BUSINESS_BOTS_UPDATE_REQUEST,
                        {"revision": configuration_now["revision"], "configuration": changed})))
            result = original_dispatch(message, **keywords)
        if is_get or is_update or operation == "business_bots_update_request":
            trace.append({"type": operation, "request": deepcopy(message.get("payload", {})),
                "response_type": result.get("type"), "response": deepcopy(result.get("payload", {}))})
        if is_get and args.case == "ineligible":
            assert result.get("type") == "error" and result["payload"]["code"] == "conversation_permission_denied"
            (evidence / "ineligible-chat-returned").write_text("ready")
        if is_get and args.case == "old":
            (evidence / "old-chat-returned").write_text("ready")
        if (args.case in {"rebind", "retire"} and is_update
                and result.get("type") == "business_bot_chat_response"):
            (evidence / "chat-write-committed").write_text("ready")
            deadline = time.monotonic() + 7
            while not (evidence / "chat-write-release").exists() and time.monotonic() < deadline:
                time.sleep(0.01)
            assert (evidence / "chat-write-release").exists(), "Owned pending write barrier timed out"
            (evidence / "chat-write-returned").write_text("ready")
        return result

    def configure(server):
        if args.case in {"lost", "unknown-retry"}:
            dropped.append(drop_first_reply(server, lambda reply: reply.get("type") == "business_bot_chat_response"
                and reply.get("payload", {}).get("paused") is True, "pause_revision"))

    def private_device():
        try:
            if args.case == "deleted-bot":
                deadline = time.monotonic() + 20
                while not (evidence / "delete-bot-ready").exists() and time.monotonic() < deadline:
                    time.sleep(0.01)
                assert (evidence / "delete-bot-ready").exists()
                with Peer(endpoint) as bot:
                    bot.login("studio")
                    reply = bot.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "studio_pw"})
                    assert reply["type"] == "account_delete_response", reply
                competing.append("actual-bot-account-deleted")
                return
            deadline = time.monotonic() + 20
            while not (evidence / "private-chat-ready").exists() and time.monotonic() < deadline:
                time.sleep(0.01)
            assert (evidence / "private-chat-ready").exists()
            with Peer(endpoint) as owner:
                owner.login("alice")
                current = owner.request(MessageType.BUSINESS_BOT_CHAT_GET_REQUEST, {"conversation_id": CHAT})["payload"]
                reply = owner.request(MessageType.BUSINESS_BOT_CHAT_UPDATE_REQUEST, {"conversation_id": CHAT,
                    "configuration_revision": current["configuration_revision"], "pause_revision": current["pause_revision"],
                    "action": "pause"})
                assert reply["type"] == "business_bot_chat_response", reply
                competing.append("private-pause")
        except BaseException as exception:
            worker_errors.append(repr(exception))

    with local_server(app, configure) as endpoint:
        worker = threading.Thread(target=private_device) if args.case in {"private", "deleted-bot"} else None
        if worker:
            worker.start()
        with patch.object(app, "dispatch", side_effect=dispatch), patch.object(app.state, "save_runtime_state", side_effect=save):
            result = subprocess.run([str(args.binary.resolve()), "--ui-business-bots-smoke", "--host", endpoint[0],
                "--port", str(endpoint[1]), "--user", "alice", "--password", "alice_pw", "--device", "native-business-bot-chats",
                "--cache-file", "", "--smoke-save-dir", str(evidence)], cwd=ROOT, env=environment,
                capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60, check=False)
        if worker:
            worker.join(5)
            assert not worker.is_alive() and not worker_errors, worker_errors
    log = result.stdout + result.stderr
    (evidence / "desktop.log").write_text(log, encoding="utf-8")
    (evidence / "trace.json").write_text(json.dumps(trace, indent=2) + "\n", encoding="utf-8")
    assert result.returncode == 0, (result.returncode, log[-2000:])
    assert "[bots-chat]" in log and re.search(r"\[qt-version\] compile=6\.11\.3 runtime=6\.11\.3", log)
    assert app.state.conversations[CHAT].messages == initial_messages
    updates = [item for item in trace if item["type"] == "business_bot_chat_update_request"]
    if args.case == "ineligible":
        assert not updates and initial_features == app.state.account_features
        assert any(item["response_type"] == "error" and item["response"]["code"] == "conversation_permission_denied"
                   for item in trace if item["type"] == "business_bot_chat_get_request")
    elif args.case == "empty-selected":
        assert not updates and not any(item["type"] == "business_bots_update_request" for item in trace)
        assert app.business_bots.get("u_alice") == initial_configuration
        assert not initial_configuration["configuration"]["recipients"]["all_except"]
    elif args.case == "capacity":
        assert len(updates) == 1 and updates[0]["response_type"] == "error", updates
        assert updates[0]["response"]["code"] == "invalid_input_payload"
        assert initial_features == app.state.account_features
    elif args.case in {"old", "private", "rebind", "retire", "conflict", "deleted-bot"}:
        assert len(updates) == (0 if args.case in {"old", "deleted-bot"} else 1), updates
        if args.case == "deleted-bot":
            assert not app.business_bots.get("u_alice")["configuration"]["bot_id"]
    elif args.case == "own-disconnect":
        assert len(updates) == 2 and not app.business_bots.get("u_alice")["configuration"]["bot_id"]
    else:
        expected = 1 if args.case == "read-only" else 4 if args.case == "save-retry" else 3
        assert len(updates) == expected, (len(updates), expected)
        final = app.business_bots.get("u_alice")
        assert "u_bob" in final["configuration"]["recipients"]["exclude_users"]
        if args.case == "own-settings":
            assert final["configuration"]["permissions"] == 7 and final["revision"] == 3
    if args.case in {"lost", "unknown-retry"}:
        assert len(dropped) == 1 and len(dropped[0]) == 1, dropped
    if args.case in {"load-retry", "save-retry", "unknown-retry"}:
        assert len(failures) == 1, failures
    if args.case != "old":
        assert all(item["response"]["execution_available"] is False for item in trace
                   if item["response_type"] == "business_bot_chat_response")
    images = [{"name": path.name, "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        "scope": "original-popup-widget" if "menu-widget" in path.name else "original-full-host-window"}
        for path in sorted(evidence.glob("*.png"))]
    assert images
    proof = {"case": args.case, "theme": args.theme, "scale": args.scale, "platform": args.platform,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(), "updates": len(updates),
        "failures": failures, "competing": competing, "dropped": dropped, "images": images,
        "boundary": "Actual owner policy controls only. Named registry/Premium/fault and generation fixtures; no delegated execution or actual account switch acceptance."}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual native bot chat", args.case, args.theme, args.scale, flush=True)
    return proof


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--case", choices=CASES, default="normal")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--service-source", type=Path)
    run_case(parser.parse_args())


if __name__ == "__main__":
    main()
