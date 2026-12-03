"""Drive actual secondary sign-in against owned TCP/SQLite services."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType as T, ServiceError
from server.server.services.two_fa import generate_totp_code

CASES = (
    "success", "wrong-password", "sync-failure", "cleanup-retry", "two-factor",
    "connect-failure", "already-active", "cancel", "closed", "stale", "covered",
    "controller-closed", "late", "old-send",
)


def verify(binary: Path, qt_bin: Path | None, evidence: Path, scenario: str,
           theme: str, expected_qt: str | None) -> None:
    inputs = [
        "scripts/validate_desktop_secondary_sign_in.py",
        "client/src/app_desktop/main.cpp",
        "client/src/app_desktop/accounts/authentication_controller.cpp",
        "client/src/app_desktop/accounts/authentication_controller.h",
        "client/src/app_desktop/tests/secondary_sign_in_smoke.cpp",
        "client/src/app_desktop/tests/secondary_sign_in_smoke.h",
        "client/src/transport/control_plane_client.cpp",
        "server/server/services/auth.py", "server/server/app.py", "server/server/protocol.py",
    ]
    hashes = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in inputs}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns
               for name in inputs if name.endswith((".cpp", ".h"))), "Rebuild secondary sign-in inputs"
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="secondary-sign-in-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        preferences = capture / "Telegram-like"
        preferences.mkdir(parents=True)
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
            encoding="utf-8")
        storage = {"db_file": str(folder / "service.sqlite3")}
        app = ServerApplication(**storage)
        app.state.users["u_bob"].email = "secondary-bob@example.test"
        app.state.users["u_alice"].email = "secondary-alice@example.test"
        app.state.save_runtime_state()
        original_dispatch = app.dispatch
        candidates: dict[str, str] = {}
        primary_session = ""
        end_attempts = 0
        failed_sync = False
        failed_cleanup = False
        held = False
        held_old_send = False
        release = threading.Event()
        release_old_send = threading.Event()

        def hold(marker: str, event: threading.Event) -> None:
            (capture / marker).write_text("ready", encoding="utf-8")
            assert event.wait(45), "Owned secondary sign-in gate timed out"

        def dispatch(message, **options):
            nonlocal primary_session, end_attempts, failed_sync, failed_cleanup, held, held_old_send
            kind = message.get("type")
            session = message.get("session_id")
            payload = message.get("payload", {})
            candidate = (kind in ("login_request", "email_login_request")
                         and str(payload.get("device_id", "")).startswith("desktop-"))
            if kind == "session_end_request" and session in candidates:
                end_attempts += 1
                if scenario == "cleanup-retry" and not failed_cleanup:
                    failed_cleanup = True
                    original_save = app.state.save_runtime_state

                    def fail_candidate_removal():
                        if session not in app.state.sessions:
                            raise OSError("Owned cleanup write failure")
                        original_save()

                    with patch.object(app.state, "save_runtime_state", side_effect=fail_candidate_removal):
                        return original_dispatch(message, **options)
            if (kind == "conversation_sync" and session in candidates and not failed_sync
                    and scenario in ("sync-failure", "cleanup-retry")):
                failed_sync = True
                with patch.object(app.chat_service, "sync_for_user_since",
                                  side_effect=ServiceError(ErrorCode.UNKNOWN, "Could not load the new account.")):
                    return original_dispatch(message, **options)
            response = original_dispatch(message, **options)
            returned = response.get("payload", {})
            if candidate and response.get("type") != "error" and returned.get("session_id"):
                candidates[returned["session_id"]] = returned["user_id"]
                if scenario in ("cancel", "stale", "controller-closed") and not held:
                    held = True
                    hold("secondary-request-held", release)
            if (kind == "conversation_sync" and session in candidates and not held
                    and scenario in ("closed", "covered", "late")):
                held = True
                hold("secondary-request-held", release)
            if payload.get("device_id") == "secondary-sign-in-desktop" and returned.get("session_id"):
                primary_session = returned["session_id"]
            if (kind == "message_send" and session == primary_session and scenario == "old-send"
                    and not held_old_send):
                held_old_send = True
                hold("secondary-old-send-held", release_old_send)
            return response

        app.dispatch = dispatch
        env = os.environ.copy()
        env.update({"QT_QPA_PLATFORM": "offscreen", "QT_SCALE_FACTOR": "1", "PYTHONIOENCODING": "utf-8"})
        if qt_bin is not None:
            env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
            env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        failure = None
        log = evidence / "workflow-output.log"
        with local_server(app) as address, Peer(address) as owner, Peer(address) as other, socket.socket() as closed:
            owner.login("alice")
            other.login("bob")
            closed.bind(("127.0.0.1", 0))
            conversation = "conv_alice_bob"
            if scenario == "old-send":
                opened = owner.request(T.CONVERSATION_OPEN_DIRECT_REQUEST, {"target_user_id": "u_alice"})
                assert opened["type"] == "conversation_updated"
                conversation = opened["payload"]["conversation_id"]
            config = {
                "case": scenario, "identifier": "secondary-bob@example.test", "password": "bob_pw",
                "correct_password": "bob_pw", "expected_user": "u_bob", "service_port": address[1],
                "closed_port": closed.getsockname()[1], "private_conversation": conversation,
            }
            if scenario == "wrong-password":
                config["password"] = "owned-incorrect-password"
            if scenario == "already-active":
                config.update(identifier="secondary-alice@example.test", password="alice_pw",
                              correct_password="alice_pw", expected_user="u_alice")
            if scenario == "two-factor":
                secret = "JBSWY3DPEHPK3PXP"
                app.state.users["u_bob"].two_fa_secret = secret
                now = app.clock()
                config["factor"] = generate_totp_code(secret, at=now)
                accepted = {generate_totp_code(secret, at=now + offset) for offset in (-30, 0, 30)}
                config["invalid_factor"] = next(f"{number:06d}" for number in range(100) if f"{number:06d}" not in accepted)
            if scenario == "late":
                registered = app.auth_service.register(
                    username="secondary_carol", password="carol_fixture_pw", display_name="Carol",
                    device_id="secondary-carol-setup")
                app.state.users[registered["user_id"]].email = "secondary-carol@example.test"
                config.update(alternate_identifier="secondary-carol@example.test",
                              alternate_password="carol_fixture_pw", expected_user=registered["user_id"])
            app.state.save_runtime_state()
            (capture / "secondary-sign-in-input.json").write_text(json.dumps(config), encoding="utf-8")
            command = [
                str(binary.resolve()), "--ui-secondary-sign-in-smoke", "--host", address[0],
                "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                "--device", "secondary-sign-in-desktop", "--display-name", app.state.users["u_alice"].display_name,
                "--conversation", conversation, "--cache-file", "", "--smoke-save-dir", str(capture),
            ]
            with log.open("wb") as output:
                child = subprocess.Popen(command, env=env, stdout=output, stderr=subprocess.STDOUT)

                def wait_marker(name: str) -> None:
                    deadline = time.monotonic() + 50
                    while not (capture / name).exists():
                        assert child.poll() is None, "Desktop exited before " + name
                        assert time.monotonic() < deadline, "Native secondary marker timed out: " + name
                        time.sleep(.005)

                def check_cleanup(allow_active: bool) -> None:
                    deadline = time.monotonic() + 12
                    while True:
                        with app._access_state():
                            remaining = [actor for token, actor in candidates.items() if token in app.state.sessions]
                            original_valid = primary_session in app.state.sessions
                        if len(remaining) == int(allow_active):
                            break
                        assert time.monotonic() < deadline, "Owned abandoned session remained valid"
                        time.sleep(.005)
                    assert original_valid, "Candidate cleanup revoked the original account"

                try:
                    if scenario in ("wrong-password", "sync-failure", "cleanup-retry", "two-factor", "connect-failure", "already-active"):
                        wait_marker("secondary-error-observed")
                        check_cleanup(False)
                        assert owner.request(T.PROFILE_GET_REQUEST, {})["type"] != "error"
                        (capture / "secondary-error-checked").write_text("ready", encoding="utf-8")
                    if scenario in ("cancel", "closed", "stale", "covered", "controller-closed", "late"):
                        wait_marker("secondary-owner-push-ready")
                        delivered = other.request(T.MESSAGE_SEND, {
                            "conversation_id": "conv_alice_bob",
                            "text": "Actual original-account push during secondary sign-in",
                        })
                        assert delivered["type"] != "error", delivered.get("payload", {}).get("code")
                        delivered_path = capture / "secondary-owner-push.json"
                        pending_path = delivered_path.with_suffix(".pending")
                        pending_path.write_text(json.dumps({
                            "message_id": delivered["payload"]["message_id"],
                        }), encoding="utf-8")
                        pending_path.replace(delivered_path)
                        wait_marker("secondary-held-observed")
                        release.set()
                        (capture / "secondary-request-released").write_text("ready", encoding="utf-8")
                        check_cleanup(scenario == "late")
                        (capture / "secondary-cleanup-checked").write_text("ready", encoding="utf-8")
                    if scenario == "old-send":
                        wait_marker("secondary-new-account-ready")
                        release_old_send.set()
                        (capture / "secondary-old-send-released").write_text("ready", encoding="utf-8")
                    assert child.wait(timeout=75) == 0, "Actual Add Account workflow failed"
                except BaseException as error:
                    failure = error
                finally:
                    release.set()
                    release_old_send.set()
                    if child.poll() is None:
                        child.terminate()
                        child.wait(timeout=15)
            text = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", log.read_text(encoding="utf-8", errors="replace"))
            log.write_text(text, encoding="utf-8")
            for picture in capture.glob("*.png"):
                shutil.copy2(picture, evidence / picture.name)
            if failure is not None:
                print(text[-6000:])
                raise failure
            assert (capture / "secondary-sign-in-passed").exists()
            switched = scenario not in ("already-active", "cancel", "closed", "stale", "covered", "controller-closed")
            check_cleanup(switched)
            assert failed_sync == (scenario in ("sync-failure", "cleanup-retry"))
            assert failed_cleanup == (scenario == "cleanup-retry")
            if scenario == "cleanup-retry":
                assert end_attempts >= 2, "Failed cleanup did not retry its own session"
            if held or held_old_send:
                assert release.is_set() or release_old_send.is_set()
            restored = ServerApplication(**storage)
            assert primary_session in restored.state.sessions
            surviving = [actor for token, actor in candidates.items() if token in restored.state.sessions]
            assert surviving == ([config["expected_user"]] if switched else []), "Durable candidate state differs"
            local = (preferences / "app_desktop_workflow_test.ini").read_text(encoding="utf-8-sig")
            assert all(secret not in local for secret in ("alice_pw", "bob_pw", "carol_fixture_pw", *candidates))
            versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", text)
            assert versions and versions[1] == versions[2]
            assert expected_qt is None or versions[1] == expected_qt
            assert hashes == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in inputs}
            assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
            (evidence / "verification.json").write_text(json.dumps({
                "case": scenario, "theme": theme, "validation_type": "actual-native/SDK/TCP/SQLite",
                "source_sha256": hashes, "binary_sha256": binary_hash, "end_attempts": end_attempts,
                "original_session_retained": True, "durable_new_accounts": len(surviving),
                "compiled_qt": versions[1], "runtime_qt": versions[2],
                "full_saved_accounts_accepted": False, "whole_application_pixel_parity_accepted": False,
            }, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual secondary sign-in", scenario, theme)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="secondary-sign-in-evidence-") as temporary:
        for scenario in CASES if args.case == "all" else (args.case,):
            verify(args.binary, args.qt_bin, (args.evidence_dir or Path(temporary)) / scenario,
                   scenario, args.theme, args.expected_qt_version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
