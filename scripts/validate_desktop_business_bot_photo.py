"""Real native consent, live static main/public photos and Bot-session SDK over SQLite."""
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
from scripts.validate_business_bot_photo import SET_PHOTO, intent, photo_png, photo_state, sdk
from scripts.validate_business_bots import payload
from scripts.validate_connection_resume import Peer, local_server
from server.server.protocol import MessageType
from server.server.app import ServerApplication


def run_case(args) -> dict:
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    app, registrations, identities = fixture({"db_file": str(evidence / "service.sqlite3")})
    red, blue, green = photo_png(205, 45, 70), photo_png(30, 85, 210), photo_png(20, 170, 110)
    if args.case == "restore":
        # Named cold-history fixture: a fresh desktop must not depend on an
        # earlier own-message avatar cache or a same-process update hint.
        app.state.conversations[CHAT].messages.clear()
        app.state.save_runtime_state()
        with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as bot:
            owner.login("alice")
            bot.login("studio")
            connect(owner, identities["studio"], permissions=129)
            sdk(endpoint, args.sdk_binary, evidence, connections(bot)["connections"][0], "sdk-restore-seed", red)
        app = ServerApplication(db_file=str(evidence / "service.sqlite3"),
            business_bot_registrations=registrations, business_bot_execution_enabled=True)
        assert app.state.users["u_alice"].avatar_attachment_id
    errors, trace = [], []
    original = app.dispatch
    fault_seen = False
    public_peer = args.case in ("public-visible", "public-hidden")
    public_editor = args.case == "public-editor"
    peer_case = args.case.startswith("peer-") or public_peer
    main_snapshot = None
    public_rule_snapshot = None

    def dispatch(message, **kwargs):
        nonlocal fault_seen
        operation = message.get("type", "")
        if args.case == "save-failure" and not fault_seen and operation == SET_PHOTO.value:
            before = photo_state(app)
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned native photo fault")):
                response = original(message, **kwargs)
            assert response["type"] == "error" and response["payload"]["code"] == "unknown"
            assert photo_state(app) == before
            fault_seen = True
        else:
            response = original(message, **kwargs)
        if (public_editor and operation == "profile_photo_privacy_update_request"
                and response["type"] == "error"
                and response["payload"]["code"] == "profile_photo_privacy_conflict"):
            release("public-stale-response")
        if operation.startswith("business_bot") or operation in (
                "profile_get_request", "user_avatar_get_request", "profile_photos_get_request",
                "profile_photo_privacy_get_request", "profile_photo_privacy_update_request",
                "attachment_fetch_request"):
            trace.append({"type": operation, "request": deepcopy(message.get("payload", {})),
                          "response_type": response["type"]})
        return response

    def barrier(name: str) -> None:
        deadline = time.monotonic() + 25
        while not (evidence / name).exists() and time.monotonic() < deadline:
            time.sleep(.01)
        assert (evidence / name).exists(), "Missing actual photo checkpoint " + name

    def release(name: str) -> None:
        (evidence / name).write_text("ready", encoding="utf-8")

    def write(endpoint: tuple, connection: dict, name: str, image: bytes = b"", **extra) -> None:
        sdk(endpoint, args.sdk_binary, evidence, connection, name, image, **extra)

    def worker(endpoint: tuple) -> None:
        try:
            if args.case == "restore":
                return
            with Peer(endpoint) as bot, Peer(endpoint) as owner, Peer(endpoint) as bob:
                bot.login("studio")
                owner.login("alice")
                bob.login("bob")
                if public_editor:
                    barrier("photo-consent-ready")
                    connection = connections(bot)["connections"][0]
                    assert connection["execution_permissions"] == 129
                    write(endpoint, connection, "sdk-public-set", red, mode="set-public-photo")
                    assert app.chat_service.profile_photos("u_alice") == main_snapshot
                    release("photo-committed")
                    barrier("public-live-ready")
                    write(endpoint, connection, "sdk-public-live", blue, mode="set-public-photo")
                    live_id = app.chat_service.profile_photo_privacy.get("u_alice")["public_avatar_attachment_id"]
                    release("public-live-committed")
                    barrier("public-stale-checked")
                    assert app.chat_service.profile_photo_privacy.get("u_alice")["public_avatar_attachment_id"] == live_id
                    assert app.chat_service.profile_photos("u_alice") == main_snapshot
                    barrier("public-remove-ready")
                    write(endpoint, connection, "sdk-public-remove", mode="set-public-photo")
                    write(endpoint, connection, "sdk-public-noop", mode="set-public-photo", expected_changed=0)
                    assert not app.chat_service.profile_photo_privacy.get("u_alice")["public_avatar_attachment_id"]
                    release("public-remove-committed")
                    barrier("public-revoked-ready")
                    before = photo_state(app)
                    write(endpoint, connection, "sdk-public-old-cid", red, mode="set-public-photo",
                          expected_error="conversation_permission_denied")
                    current = connections(bot)["connections"][0]
                    write(endpoint, current, "sdk-public-revoked", red, mode="set-public-photo",
                          expected_error="conversation_permission_denied")
                    assert photo_state(app) == before
                    assert app.chat_service.profile_photos("u_alice") == main_snapshot
                    release("public-revoked-checked")
                    return
                if public_peer:
                    connection = connections(bot)["connections"][0]
                    visible_main = args.case == "public-visible"
                    def assert_peer() -> str:
                        assert app.chat_service.profile_photos("u_alice") == main_snapshot
                        rule = app.chat_service.profile_photo_privacy.get("u_alice")
                        assert {key: value for key, value in rule.items()
                                if key not in ("revision", "public_avatar_attachment_id")} == public_rule_snapshot
                        return payload(bob.request(MessageType.USER_AVATAR_GET_REQUEST,
                                                  {"user_id": "u_alice"}),
                                       "user_avatar_response")["avatar_attachment_id"]
                    barrier("public-peer-ready")
                    write(endpoint, connection, "sdk-public-peer-live", blue, mode="set-public-photo")
                    public_id = app.chat_service.profile_photo_privacy.get("u_alice")["public_avatar_attachment_id"]
                    expected = main_snapshot["current_photo_id"] if visible_main else public_id
                    assert assert_peer() == expected
                    fetched = payload(bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                                 {"attachment_id": expected}), "attachment_fetch_response")
                    assert fetched["content_b64"] == intent(connection, green if visible_main else blue)["content_b64"]
                    release("public-peer-committed")
                    barrier("public-peer-remove-ready")
                    write(endpoint, connection, "sdk-public-peer-remove", mode="set-public-photo")
                    assert assert_peer() == (main_snapshot["current_photo_id"] if visible_main else "")
                    removed = owner.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": public_id})
                    assert removed["type"] == "error" and removed["payload"]["code"] == "unknown_attachment"
                    release("public-peer-remove-committed")
                    barrier("public-peer-block-ready")
                    write(endpoint, connection, "sdk-public-peer-block-seed", blue, mode="set-public-photo")
                    public_id = app.chat_service.profile_photo_privacy.get("u_alice")["public_avatar_attachment_id"]
                    payload(owner.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": bob.actor}),
                            "block_user_ack")
                    assert not assert_peer()
                    denied = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": public_id})
                    assert denied["type"] == "error" and denied["payload"]["code"] == "attachment_access_denied"
                    release("public-peer-blocked")
                    return
                if peer_case:
                    barrier("photo-peer-ready")
                    connection = connections(bot)["connections"][0]
                    write(endpoint, connection, "sdk-peer-live", blue)
                    photo_id = app.state.users["u_alice"].avatar_attachment_id
                    visible = args.case == "peer-visible"
                    assert payload(bob.request(MessageType.USER_AVATAR_GET_REQUEST, {"user_id": "u_alice"}),
                                   "user_avatar_response")["avatar_attachment_id"] == (photo_id if visible else "")
                    fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": photo_id})
                    assert fetched["type"] == ("attachment_fetch_response" if visible else "error"), fetched
                    if visible:
                        assert fetched["payload"]["content_b64"] == intent(connection, blue)["content_b64"]
                    else:
                        assert fetched["payload"]["code"] == "attachment_access_denied"
                    (evidence / "peer-result.json").write_text(json.dumps({"photo_id": photo_id}), encoding="utf-8")
                    release("photo-peer-committed")
                    return
                if args.case == "upgrade":
                    barrier("photo-legacy-ready")
                    connection = connections(bot)["connections"][0]
                    write(endpoint, connection, "sdk-legacy128-denied", red,
                          expected_error="conversation_permission_denied")
                    assert not app.state.users["u_alice"].avatar_attachment_id
                    release("photo-legacy-checked")
                barrier("photo-consent-ready")
                connection = connections(bot)["connections"][0]
                assert connection["execution_permissions"] == (129 if args.case == "photo-only" else 255)
                assert get(owner)["execution_permissions"] == (1 if args.case == "photo-only" else 31)
                if args.case == "save-failure":
                    write(endpoint, connection, "sdk-photo-save-failed", red, expected_error="unknown")
                    assert not app.state.users["u_alice"].avatar_attachment_id
                write(endpoint, connection, "sdk-photo-set", red)
                first_id = app.state.users["u_alice"].avatar_attachment_id
                release("photo-committed")
                stages = [("live", blue)]
                if args.case == "normal":
                    stages += [("gallery-new", green), ("gallery-remove", b"")]
                stages += [("remove", b""), ("clear", b"")]
                blue_id = ""
                for stage, image in stages:
                    barrier("photo-" + stage + "-ready")
                    write(endpoint, connection, "sdk-photo-" + stage, image)
                    if stage == "live":
                        blue_id = app.state.users["u_alice"].avatar_attachment_id
                    elif stage == "gallery-remove":
                        assert app.state.users["u_alice"].avatar_attachment_id == blue_id
                    elif stage == "remove":
                        assert app.state.users["u_alice"].avatar_attachment_id == first_id
                    elif stage == "clear":
                        assert not app.chat_service.profile_photos("u_alice")["photo_ids"]
                        write(endpoint, connection, "sdk-photo-empty-noop", expected_changed=0)
                    release("photo-" + stage + "-committed")
                barrier("photo-revoked-ready")
                before = photo_state(app)
                write(endpoint, connection, "sdk-old-cid-denied", red, expected_error="conversation_permission_denied")
                current = connections(bot)["connections"][0]
                assert not current["execution_permissions"] & 128
                write(endpoint, current, "sdk-revoked128-denied", red, expected_error="conversation_permission_denied")
                assert photo_state(app) == before
                release("photo-revoked-checked")
        except BaseException as exc:
            errors.append(repr(exc))

    with local_server(app) as endpoint:
        with Peer(endpoint) as owner, Peer(endpoint) as bot, Peer(endpoint) as bob:
            owner.login("alice")
            bot.login("studio")
            bob.login("bob")
            if args.case != "restore":
                connect(owner, identities["studio"], permissions=129 if peer_case else (1 if args.case in ("photo-only", "public-editor") else 127))
                incoming(bob, "Actual recent peer message for photo permission tests")
            if args.case == "upgrade":
                connect(owner, identities["studio"], permissions=255)
                app.state.account_features["u_alice"]["business_bot_runtime"]["activation_permissions"] = 127
                app.state.save_runtime_state()
            if args.case.startswith("peer-"):
                write(endpoint, connections(bot)["connections"][0], "sdk-peer-initial", red)
                if args.case == "peer-visible":
                    privacy = payload(owner.request(MessageType.PROFILE_PHOTO_PRIVACY_GET_REQUEST, {}),
                                      "profile_photo_privacy_response")
                    payload(owner.request(MessageType.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST,
                        {"revision": privacy["revision"], "audience": "everybody"}), "profile_photo_privacy_response")
            if public_peer or public_editor:
                payload(owner.request(MessageType.AVATAR_UPLOAD_REQUEST,
                                      {"content_b64": intent(connections(bot)["connections"][0], green)["content_b64"]}),
                        "avatar_upload_response")
                main_snapshot = app.chat_service.profile_photos("u_alice")
                if public_peer:
                    write(endpoint, connections(bot)["connections"][0], "sdk-public-peer-initial", red,
                          mode="set-public-photo")
                    privacy = payload(owner.request(MessageType.PROFILE_PHOTO_PRIVACY_GET_REQUEST, {}),
                                      "profile_photo_privacy_response")
                    if args.case == "public-visible":
                        privacy = payload(owner.request(MessageType.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST,
                            {**privacy, "audience": "everybody"}), "profile_photo_privacy_response")
                    public_rule_snapshot = {key: value for key, value in privacy.items()
                                            if key not in ("revision", "public_avatar_attachment_id")}
        parameters = {"case": args.case, "theme": args.theme, "scale": args.scale,
                      "initial_photo_id": app.state.users["u_alice"].avatar_attachment_id}
        (evidence / "business-bot-photo-input.json").write_text(json.dumps(parameters), encoding="utf-8")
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
        screen.write_text(json.dumps({"screens": [{"name": "Owned actual Bot photo",
            "width": 1920 * args.scale, "height": 1080 * args.scale,
            "logicalDpi": 96, "logicalBaseDpi": 96, "dpr": 1}]}), encoding="utf-8")
        environment["QT_QPA_PLATFORM"] = "offscreen:configfile=" + Path(os.path.relpath(screen, ROOT)).as_posix()
        result = None
        device = threading.Thread(target=worker, args=(endpoint,))
        device.start()
        try:
            with patch.object(app, "dispatch", side_effect=dispatch):
                username = "bob" if peer_case else "alice"
                result = subprocess.run([str(args.binary.resolve()), "--ui-business-bots-smoke", "--host", endpoint[0],
                    "--port", str(endpoint[1]), "--user", username, "--password", username + "_pw",
                    "--device", "native-bot-photo", "--cache-file", "", "--smoke-save-dir", str(evidence)],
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
        assert not device.is_alive(), "Owned photo device did not finish"
    assert result and result.returncode == 0 and not errors, (
        result.returncode if result else None, errors, (result.stdout + result.stderr)[-2500:] if result else "")
    assert fault_seen == (args.case == "save-failure") and "[bots-photo]" in result.stdout
    if args.case == "restore":
        assert any(entry["type"] == "profile_photos_get_request" for entry in trace)
        assert any(entry["type"] == "attachment_fetch_request"
                   and entry["request"].get("attachment_id") == parameters["initial_photo_id"] for entry in trace)
    images = {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in evidence.glob("*.png")
              if not path.name.startswith("sdk-")}
    expected_images = {
        "public-visible": 4, "public-hidden": 4, "public-editor": 8,
        "peer-visible": 2, "peer-hidden": 2, "restore": 3, "normal": 10, "upgrade": 8,
    }.get(args.case, 7)
    assert len(images) == expected_images, images
    proof = {"case": args.case, "theme": args.theme, "scale": args.scale,
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "sdk_sha256": hashlib.sha256(args.sdk_binary.read_bytes()).hexdigest(),
        "fault_witnessed": fault_seen, "images": images,
        "boundary": "Actual native static main/public PNG, owner consent/privacy editor and current-policy peer integration via Python SQLite and own Bot SDK. Named registry/Premium/old127/fault fixtures. Static MAIN/public only; video/platform/full-stage gates remain open."}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual native Bot static main photo", args.case, args.theme, args.scale, flush=True)
    return proof


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--scale", type=int, choices=(1, 2), default=1)
    parser.add_argument("--case", choices=(
        "normal", "photo-only", "upgrade", "save-failure", "peer-visible", "peer-hidden",
        "restore", "public-editor", "public-visible", "public-hidden"), default="normal")
    run_case(parser.parse_args())


if __name__ == "__main__":
    main()
