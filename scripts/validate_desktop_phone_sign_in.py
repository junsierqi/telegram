"""Actual native phone UI/Core/TCP/Python sign-in in owned local fixtures.

The existing owned account-recovery cache flag isolates real protected account
metadata/cache files; the phone selector still drives the dedicated real UI.
Delivery, shortened expiry, reply holds and component lock/stale faults are
declared fixtures. No external SMS, host lock or user credential store is used.
"""
from __future__ import annotations

import argparse
import base64
import multiprocessing
from contextlib import ExitStack, contextmanager, nullcontext
from dataclasses import asdict
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts._desktop_runtime import require_qt_core
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_phone_auth_persistence import revoke_phone_device
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.services.phone_otp import DisabledSender, MockSender
from server.server.services.two_fa import generate_totp_code

PHONE = "+15550000101"
REACTIVATION_CASES = ("reactivated", "reactivated-two-factor")
PHOTO_CASES = (
    "signup-photo", "signup-photo-add-account", "signup-photo-source-cancel",
    "signup-photo-editor-cancel", "signup-photo-color", "signup-photo-close",
    "signup-photo-covered", "signup-photo-editor-stale", "signup-photo-upload-failure",
    "signup-photo-upload-stale",
)
PHOTO_SUCCESS = set(PHOTO_CASES) - {
    "signup-photo-close", "signup-photo-covered", "signup-photo-editor-stale",
}
PHOTO_SAVED = {
    "signup-photo", "signup-photo-add-account", "signup-photo-color", "signup-photo-upload-stale",
}
CASES = (
    "primary", "existing", "add-account", "already-active", "slow-delivery", "two-factor", "invalid-number", "persistence-failure", "wrong-code", "expired",
    "unavailable", "delivery-failed", "resend", "cancel", "close-request", "phone-change",
    "close-verify", "stale", "covered", "endpoint-change", "lock", "controller-closed", "sync-failure",
    "signup-invalid", "signup-unicode", "signup-expired", "signup-close", "signup-back",
    "signup-stale", "signup-endpoint", "signup-covered", "signup-lock", "signup-controller-closed",
    *PHOTO_CASES, *REACTIVATION_CASES,
)
INTERRUPTED = {"close-verify", "stale", "covered", "endpoint-change", "lock", "controller-closed"}
SUCCESSES = {"primary", "existing", "add-account", "two-factor", "wrong-code", "resend", "already-active", "slow-delivery", "invalid-number", "persistence-failure", "signup-invalid", "signup-unicode"}

SUCCESSES |= PHOTO_SUCCESS | set(REACTIVATION_CASES)


def _photo_process(pipe, storage: dict[str, str]) -> None:
    try:
        app = ServerApplication(**storage)
        with local_server(app) as endpoint:
            pipe.send((endpoint, os.getpid()))
            assert pipe.poll(30) and pipe.recv() == "stop", "Owned photo process was not stopped"
    finally:
        pipe.close()


@contextmanager
def photo_process(storage: dict[str, str]):
    context = multiprocessing.get_context("spawn")
    parent, child = context.Pipe()
    process = context.Process(target=_photo_process, args=(child, storage))
    process.start()
    child.close()
    try:
        assert parent.poll(15), "Owned photo service process failed to start"
        endpoint, pid = parent.recv()
        assert pid == process.pid and pid != os.getpid()
        yield endpoint
    finally:
        if process.is_alive():
            parent.send("stop")
        process.join(8)
        if process.is_alive():
            process.terminate()
            process.join(3)
        parent.close()
        assert process.exitcode == 0, "Owned photo service process did not exit cleanly"


class OwnedSender(MockSender):
    def __init__(self, code_path: Path, fail: bool = False, slow: bool = False) -> None:
        super().__init__()
        self.code_path = code_path
        self.fail = fail
        self.slow = slow

    def send(self, phone_number: str, code: str) -> None:
        if self.fail:
            raise ServiceError(ErrorCode.PHONE_OTP_DELIVERY_FAILED)
        if self.slow:
            time.sleep(3.5)
        super().send(phone_number, code)
        self.code_path.write_text(code, encoding="ascii")


def private_keyring(source: Path, temporary: Path, env: dict[str, str], evidence: Path, stack: ExitStack) -> None:
    if not sys.platform.startswith("linux"):
        return
    state = temporary / "k/state.json"
    environment = temporary / "keyring-environment.txt"
    helper = source / "scripts/desktop_keyring_session.py"
    command = [sys.executable, str(helper), "start", "--state-file", str(state),
               "--environment-file", str(environment)]
    start = subprocess.run(command, capture_output=True, text=True, timeout=30, check=False)
    (evidence / "owned-keyring-start.log").write_text(start.stdout + start.stderr, encoding="utf-8")
    assert start.returncode == 0, "Owned private credential service did not start"

    def stop() -> None:
        result = subprocess.run([sys.executable, str(helper), "stop", "--state-file", str(state)],
                                capture_output=True, text=True, timeout=20, check=False)
        (evidence / "owned-keyring-stop.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, "Owned private credential service did not stop"

    stack.callback(stop)
    for line in environment.read_text().splitlines():
        key, value = line.split("=", 1)
        assert key == "DBUS_SESSION_BUS_ADDRESS"
        env[key] = value


def verify(binary: Path, qt_bin: Path, evidence: Path, scenario: str, theme: str,
           platform: str, expected_qt: str, storage_kind: str) -> dict:
    evidence.mkdir(parents=True, exist_ok=False)
    with ExitStack() as stack:
        temporary = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix="ph-ui-")))
        capture = temporary / "ui"
        preferences = capture / "Telegram-like"
        preferences.mkdir(parents=True)
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic")
            + "\n[proxy]\nmode=off\n"
            + ("[desktop]\nemail-installation=owned-phone-reactivation-v1\n"
               if scenario in REACTIVATION_CASES else ""), encoding="utf-8")
        code_path = temporary / "issued-code.txt"
        factor_path = temporary / "factor.txt"
        wrong_factor_path = temporary / "wrong-factor.txt"
        offset = [0.0]
        clock = lambda: time.time() + offset[0]
        sender = DisabledSender() if scenario == "unavailable" else OwnedSender(
            code_path, fail=scenario == "delivery-failed", slow=scenario == "slow-delivery")
        storage = {"db_file" if storage_kind == "sqlite" else "state_file": str(temporary / "service")}
        expiry_context = patch("server.server.services.phone_otp.CODE_TTL_SECONDS", 1) if scenario == "expired" else nullcontext()
        stack.enter_context(expiry_context)
        app = ServerApplication(**storage, phone_otp_sender=sender, clock=clock)
        expected_user = ""
        if scenario in ("existing", "two-factor", *REACTIVATION_CASES):
            app.phone_otp_service.request_code(PHONE)
            receipt = sender.latest_for(PHONE)
            assert receipt is not None
            user, sid, created = app.phone_otp_service.verify_code(
                PHONE, receipt.code, device_id="phone-ui-bootstrap", display_name="Phone UI owner")
            assert created
            expected_user = user.user_id
            app.auth_service.end_session(sid)
            if scenario in ("two-factor", "reactivated-two-factor"):
                secret, _ = app.two_fa_service.begin_enable(expected_user)
                factor = generate_totp_code(secret, at=clock())
                app.two_fa_service.confirm_enable(expected_user, factor)
                factor_path.write_text(factor, encoding="ascii")
        revoked_session = ""
        device_before = None
        if scenario in REACTIVATION_CASES:
            actual_device = "desktop-" + hashlib.sha256(
                b"owned-phone-reactivation-v1\n" + PHONE.encode("utf-8")
            ).hexdigest()
            with local_server(app) as bootstrap:
                revoked_session, device_before = revoke_phone_device(
                    app, bootstrap, actual_device,
                    two_fa_secret=secret if scenario == "reactivated-two-factor" else None,
                    clock=clock,
                )
        add_account = scenario not in ("primary", "existing", "two-factor", "already-active", "slow-delivery", "signup-photo", *REACTIVATION_CASES)
        config = {"case": scenario, "add_account": add_account, "calling_code": "+1",
                  "number": "5550000101", "code_path": str(code_path),
                  "factor_path": str(factor_path), "wrong_factor_path": str(wrong_factor_path), "expected_user": expected_user}
        config["case"] = {"reactivated": "existing", "reactivated-two-factor": "two-factor"}.get(scenario, scenario)
        config["signup_expected"] = scenario not in ("existing", "two-factor", *REACTIVATION_CASES)
        config["choose_photo"] = scenario in PHOTO_CASES or scenario in (
            "signup-back", "signup-stale", "signup-lock", "signup-expired")
        config["photo_expected"] = scenario in PHOTO_SAVED
        previous_avatars = {uid: user.avatar_attachment_id for uid, user in app.state.users.items()}
        photo_requests = []
        if scenario == "signup-unicode":
            config.update(signup_first="\U0001f642" * 64, signup_last="\U0001f680" * 64)
        (capture / "phone-sign-in-input.json").write_text(json.dumps(config), encoding="utf-8")
        issued_sessions: dict[str, str] = {}
        revoked_sessions: set[str] = set()
        requests: list[str] = []
        protocol_outcomes: list[dict[str, str]] = []
        persistence_failed = False
        held: list[str] = []
        dispatch = app.dispatch

        def release(name: str) -> None:
            (capture / name).write_text("ready", encoding="ascii")
            deadline = time.monotonic() + 25
            while not (capture / "phone-release").exists() and time.monotonic() < deadline:
                time.sleep(0.01)
            assert (capture / "phone-release").exists(), "Owned phone reply was not released"

        def controlled_dispatch(message: dict, **kwargs) -> dict:
            nonlocal persistence_failed
            kind = message.get("type")
            if (scenario == "sync-failure" and kind == "conversation_sync"
                    and message.get("session_id") in issued_sessions):
                return app._error_response(
                    correlation_id=message["correlation_id"], session_id=message["session_id"],
                    actor_user_id=message["actor_user_id"],
                    message=ServiceError(ErrorCode.UNKNOWN, "Owned phone synchronization failed. Try again."))
            if kind == "avatar_upload_request":
                phone_owner = app.phone_otp_service._phone_user(PHONE)
                assert phone_owner is not None and message["actor_user_id"] == phone_owner.user_id
                photo_requests.append(message["actor_user_id"])
            if scenario == "signup-photo-upload-failure" and kind == "avatar_upload_request":
                with patch.object(app.state, "_write_runtime_state", side_effect=OSError("Owned photo write failure")):
                    response = dispatch(message, **kwargs)
                assert response["type"] == "error"
                assert not app.state.users[message["actor_user_id"]].avatar_attachment_id
            elif (scenario == "persistence-failure" and kind == "phone_otp_verify_request"
                    and message.get("payload", {}).get("first_name") is not None and not persistence_failed):
                persistence_failed = True
                before = {name: set(getattr(app.state, name)) for name in ("users", "devices", "sessions")}
                with patch.object(app.state, "_write_runtime_state", side_effect=OSError("Owned phone write failure")):
                    response = dispatch(message, **kwargs)
                assert response["type"] == "error" and response["payload"]["code"] == "unknown"
                assert before == {name: set(getattr(app.state, name)) for name in before}
                assert PHONE in app.phone_otp_service._codes
            else:
                response = dispatch(message, **kwargs)
            protocol_outcomes.append({"request": str(kind), "response": response["type"],
                                      "error": response.get("payload", {}).get("code", "")})
            if kind == "phone_otp_request":
                requests.append(response["type"])
                if scenario in ("close-request", "phone-change") and response["type"] == "phone_otp_request_response":
                    held.append("challenge-after-real-delivery")
                    release("phone-request-held")
                if scenario == "resend" and response.get("payload", {}).get("code") == "phone_otp_rate_limited":
                    offset[0] += 31
                if scenario == "expired" and response["type"] == "phone_otp_request_response":
                    expires_at = app.phone_otp_service._codes[PHONE].expires_at

                    def expired() -> None:
                        while clock() <= expires_at + 0.02:
                            time.sleep(0.01)
                        (capture / "phone-code-expired").write_text("ready", encoding="ascii")

                    worker = threading.Thread(target=expired, daemon=True)
                    worker.start()
                    stack.callback(lambda: worker.join(3))
            if response.get("payload", {}).get("code") == "phone_signup_required":
                assert not app.phone_otp_service._phone_user(PHONE)
                assert not issued_sessions
                if scenario == "signup-expired":
                    def expire_signup() -> None:
                        deadline = time.monotonic() + 25
                        while not (capture / "phone-signup-ready").exists() and time.monotonic() < deadline:
                            time.sleep(0.01)
                        assert (capture / "phone-signup-ready").exists()
                        offset[0] += 301
                        (capture / "phone-signup-expired").write_text("ready", encoding="ascii")
                    worker = threading.Thread(target=expire_signup, daemon=True)
                    worker.start()
                    stack.callback(lambda: worker.join(3))
            if scenario in ("two-factor", "reactivated-two-factor") and response.get("payload", {}).get("code") == "two_fa_required":
                factor_path.write_text(generate_totp_code(secret, at=clock()), encoding="ascii")
                accepted = {generate_totp_code(secret, at=clock() + delta) for delta in (-30, 0, 30)}
                wrong = next(value for value in ("000000", "111111", "222222", "333333") if value not in accepted)
                wrong_factor_path.write_text(wrong, encoding="ascii")
            if response["type"] == "phone_otp_verify_response":
                payload = response["payload"]
                issued_sessions[payload["session_id"]] = payload["user_id"]
                if scenario == "already-active":
                    offset[0] += 31
                if scenario in ("two-factor", "reactivated-two-factor"):
                    factor_path.write_text(generate_totp_code(secret, at=clock()), encoding="ascii")
                if scenario in INTERRUPTED:
                    held.append("verify-after-real-durable-commit")
                    release("phone-verify-held")
            if kind == "session_end_request" and response["type"] == "session_end_response":
                session_id = message["session_id"]
                if session_id in issued_sessions and session_id not in app.state.sessions:
                    revoked_sessions.add(session_id)
                    (capture / "phone-credential-revoked").write_text("ready", encoding="ascii")
            if scenario == "signup-photo-upload-stale" and kind == "avatar_upload_request":
                assert response["type"] == "avatar_upload_response"
                held.append("photo-after-authenticated-durable-commit")
                release("phone-photo-held")
                (capture / "phone-photo-replied").write_text("ready", encoding="ascii")
            return response

        app.dispatch = controlled_dispatch
        env = dict(os.environ)
        for key in ("HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY", "http_proxy", "https_proxy", "all_proxy"):
            env.pop(key, None)
        env["NO_PROXY"] = env["no_proxy"] = "localhost,127.0.0.1,::1"
        env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
        env["QT_QPA_PLATFORM"] = platform
        env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
        env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        env["QT_SCALE_FACTOR"] = "1"
        env.pop("QT_SCREEN_SCALE_FACTORS", None)
        private_keyring(ROOT, temporary, env, evidence, stack)
        with local_server(app) as address:
            command = [str(binary), "--ui-phone-sign-in-smoke", "--ui-account-recovery-smoke", "--host", address[0], "--port", str(address[1]),
                       "--user", "alice", "--password", "alice_pw", "--device", "phone-ui-alice",
                       "--cache-file", str(capture / "phone-cache.bin"), "--smoke-save-dir", str(capture)]
            started = time.monotonic()
            result = subprocess.run(command, cwd=ROOT, env=env, text=True, encoding="utf-8", errors="replace",
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=90, check=False)
            (evidence / "desktop.log").write_text(result.stdout, encoding="utf-8")
            (evidence / "protocol-outcomes.json").write_text(
                json.dumps(protocol_outcomes, indent=2), encoding="utf-8")
            for path in capture.glob("factor-*.json"):
                shutil.copy2(path, evidence / path.name)
            for path in capture.glob("*.png"):
                shutil.copy2(path, evidence / path.name)
            assert result.returncode == 0, result.stdout[-5000:]
            qt = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout)
            assert qt and qt.groups() == (expected_qt, expected_qt)
            assert (capture / "phone-ui-complete").exists()
            assert requests and not any(app.state.users[row.user_id].username == "phone:" + PHONE
                                        for sid, row in app.state.sessions.items() if sid in revoked_sessions)
            for uid, avatar in previous_avatars.items():
                assert app.state.users[uid].avatar_attachment_id == avatar, "Signup photo changed a previous account"
            assert len(photo_requests) == int(scenario in PHOTO_SAVED or scenario == "signup-photo-upload-failure")
            successful = scenario in SUCCESSES
            active_phone_sessions = set(issued_sessions) & set(app.state.sessions)
            assert len(active_phone_sessions) == int(successful)
            if successful:
                ui = json.loads((capture / "phone-ui-result.json").read_text())
                session_id, = active_phone_sessions
                owner = issued_sessions[session_id]
                assert ui["active_user"] == owner and ui["authenticated"]
                assert app.state.users[owner].username == "phone:" + PHONE
                expected_names = (("\U0001f642" * 64, "\U0001f680" * 64) if scenario == "signup-unicode"
                                  else ("Phone", "Owner"))
                if scenario not in ("existing", "two-factor", *REACTIVATION_CASES):
                    assert (app.state.users[owner].first_name, app.state.users[owner].last_name) == expected_names
                assert not expected_user or owner == expected_user
                fresh = ServerApplication(**storage, phone_otp_sender=MockSender(), clock=clock)
                assert fresh.state.sessions[session_id].user_id == owner
                assert fresh.state.devices[fresh.state.sessions[session_id].device_id].user_id == owner
                assert fresh.auth_service.session_info(session_id)["user_id"] == owner
                if device_before is not None:
                    device_id = fresh.state.sessions[session_id].device_id
                    assert device_id == actual_device
                    assert asdict(app.state.devices[device_id]) == dict(device_before, active=True)
                    assert asdict(fresh.state.devices[device_id]) == dict(device_before, active=True)
                    with Peer(address) as denied:
                        denied.credential, denied.actor = revoked_session, owner
                        response = denied.request(MessageType.SESSION_INFO_REQUEST, {})
                    assert response["type"] == "error" and response["payload"]["code"] == "invalid_session"
                    with photo_process(storage) as endpoint, Peer(endpoint) as inspected:
                        inspected.credential, inspected.actor = session_id, owner
                        response = inspected.request(MessageType.SESSION_INFO_REQUEST, {})
                    assert response["type"] == "session_info_response"
                    assert response["payload"]["device_id"] == actual_device
                if scenario in PHOTO_SUCCESS:
                    avatar = app.state.users[owner].avatar_attachment_id
                    assert bool(avatar) == config["photo_expected"]
                    expected_bytes = base64.b64decode(app.state.avatar_blobs[avatar].content_b64) if avatar else b""
                    with photo_process(storage) as photo_endpoint, Peer(photo_endpoint) as peer:
                        peer.credential, peer.actor = session_id, owner
                        profile = peer.request(MessageType.PROFILE_GET_REQUEST, {})
                        assert profile["type"] == "profile_response"
                        assert profile["payload"]["avatar_attachment_id"] == avatar
                        if avatar:
                            fetched = peer.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": avatar})
                            assert fetched["type"] == "attachment_fetch_response"
                            assert base64.b64decode(fetched["payload"]["content_b64"]) == expected_bytes
                    (evidence / "photo-process-reload.json").write_text(json.dumps({
                        "passed": True, "storage": storage_kind, "separate_process": True,
                        "image_sha256": hashlib.sha256(expected_bytes).hexdigest() if avatar else "",
                        "boundary": "New process loads the actual durable store; real TCP saved-session profile/image query. No external SMS or physical PostgreSQL claim.",
                    }, indent=2), encoding="utf-8")
                config.update(case="restart", expected_user=owner)
                (capture / "phone-sign-in-input.json").write_text(json.dumps(config), encoding="utf-8")
                restarted = subprocess.run(command, cwd=ROOT, env=env, text=True, encoding="utf-8", errors="replace",
                                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60, check=False)
                (evidence / "client-restart.log").write_text(restarted.stdout, encoding="utf-8")
                assert restarted.returncode == 0, restarted.stdout[-5000:]
                assert (capture / "phone-restart-complete").exists()
            else:
                assert not active_phone_sessions
                if scenario.startswith("signup-"):
                    assert not app.phone_otp_service._phone_user(PHONE)
                    assert not any(row["request"] == "phone_otp_verify_request" and row["response"] == "phone_otp_verify_response"
                                   for row in protocol_outcomes)
            if scenario in INTERRUPTED or scenario == "sync-failure":
                assert len(issued_sessions) == len(revoked_sessions) == 1
            if scenario == "already-active":
                assert len(issued_sessions) == 2 and len(revoked_sessions) == 1
            if add_account:
                assert any(row.user_id == "u_alice" for row in app.state.sessions.values())
            if scenario == "invalid-number":
                assert requests == ["phone_otp_request_response"]
            if scenario == "persistence-failure":
                assert persistence_failed and len(issued_sessions) == 1
                assert requests == ["phone_otp_request_response"]
            if scenario == "resend":
                assert requests == ["phone_otp_request_response", "error", "phone_otp_request_response"]
            summary = {
                "passed": True, "case": scenario, "theme": theme, "platform": platform,
                "storage": storage_kind, "qt": expected_qt, "seconds": time.monotonic() - started,
                "admitted_phone_sessions": len(active_phone_sessions), "revoked_new_credentials": len(revoked_sessions),
                "held_reply_fixture": held, "delivery": "fixture-only; no external SMS",
                "real_path": "native UI/Qt-free Core/TCP/Python/authority/durable data",
                "host_or_user_keyring_changed": False,
            }
            (evidence / "verification.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
            return summary


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--platform", choices=("windows", "offscreen"),
                        default="windows" if os.name == "nt" else "offscreen")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--storage", choices=("json", "sqlite"), default="sqlite")
    parser.add_argument("--case", choices=CASES, action="append")
    args = parser.parse_args()
    binary, qt_bin = args.binary.resolve(), args.qt_bin.resolve()
    assert binary.is_file()
    require_qt_core(qt_bin)
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    rows = [verify(binary, qt_bin, evidence / scenario, scenario, args.theme, args.platform,
                   args.expected_qt_version, args.storage) for scenario in args.case or CASES]
    (evidence / "verification.json").write_text(json.dumps({
        "passed": True, "cases": rows, "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
        "external_sms_verified": False,
    }, indent=2), encoding="utf-8")
    print("[ok] actual native phone sign-in, isolation and durable cases", len(rows))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
