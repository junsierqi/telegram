"""Verify actual native account logout against an owned durable service."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import select
import socket
import socketserver
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from unittest.mock import patch
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T


CASES = (
    "success", "failed-write-once", "lost-reply", "already-ended", "malformed-confirmation",
    "cancel", "failed-write-retry", "persistent-write-failure", "closed-settings", "duplicate",
    "revoked-then-sign-in", "controller-closed",
)


class ReplyCutProxy:
    def __init__(self, upstream: tuple[str, int], *, drop_end_reply: bool = False) -> None:
        self.upstream = upstream
        self.drop_end_reply = drop_end_reply
        self.dropped = threading.Event()
        self.lock = threading.Lock()
        self.clients = set()
        owner = self

        class Handler(socketserver.BaseRequestHandler):
            def handle(self) -> None:
                with owner.lock:
                    owner.clients.add(self.request)
                try:
                    with socket.create_connection(owner.upstream, timeout=5) as remote:
                        remote.settimeout(None)
                        pending = b""
                        while True:
                            readable, _, _ = select.select([self.request, remote], [], [], .25)
                            for peer in readable:
                                data = peer.recv(65536)
                                if not data:
                                    return
                                if peer is self.request:
                                    remote.sendall(data)
                                    continue
                                pending += data
                                while b"\n" in pending:
                                    frame, pending = pending.split(b"\n", 1)
                                    envelope = json.loads(frame)
                                    with owner.lock:
                                        drop = (owner.drop_end_reply and not owner.dropped.is_set()
                                                and envelope.get("type") == "session_end_response")
                                        if drop:
                                            owner.dropped.set()
                                    if drop:
                                        return
                                    self.request.sendall(frame + b"\n")
                except OSError:
                    pass
                finally:
                    with owner.lock:
                        owner.clients.discard(self.request)

        class Server(socketserver.ThreadingTCPServer):
            allow_reuse_address = True
            daemon_threads = True

        self.server = Server(("127.0.0.1", 0), Handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)

    @property
    def address(self) -> tuple[str, int]:
        return self.server.server_address

    def disconnect_clients(self) -> None:
        with self.lock:
            clients = tuple(self.clients)
        for client in clients:
            try:
                client.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def __enter__(self) -> ReplyCutProxy:
        self.thread.start()
        return self

    def __exit__(self, *_: object) -> None:
        self.disconnect_clients()
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=5)


def verify(binary: Path, qt_bin: Path | None, evidence: Path, theme: str,
           expected_qt: str | None, scenario: str = "success") -> None:
    inputs = [
        "scripts/validate_desktop_account_sign_out.py", "client/src/app_desktop/main.cpp",
        "client/src/app_desktop/accounts/authentication_controller.cpp",
        "client/src/app_desktop/accounts/authentication_controller.h",
        "client/src/app_desktop/tests/account_sign_out_smoke.cpp",
        "client/src/app_desktop/tests/account_sign_out_smoke.h",
        "client/src/transport/control_plane_client.cpp", "client/src/transport/control_plane_client.h",
        "client/src/net/tcp_line_client.cpp",
        "client/src/backend/chat_backend.h", "client/src/backend/backend_models.h",
        "server/server/services/auth.py", "server/server/app.py", "server/server/protocol.py",
    ]
    hashes = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in inputs}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns
               for name in inputs if name.endswith((".cpp", ".h"))), "Rebuild logout inputs"
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="native-account-logout-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        preferences = capture / "Telegram-like"
        preferences.mkdir(parents=True)
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
            encoding="utf-8")
        storage = {"db_file": str(folder / "service.sqlite3")}
        app = ServerApplication(**storage)
        app.state.users["u_bob"].email = "logout-bob@example.test"
        app.state.save_runtime_state()
        original_dispatch = app.dispatch
        primary_session = ""
        end_attempts = 0
        release = threading.Event()
        old_request_processed = threading.Event()
        replacement_session = ""

        def dispatch(message: dict[str, Any], **options: Any) -> dict[str, Any]:
            nonlocal primary_session, end_attempts, replacement_session
            kind = message.get("type")
            ending = kind == "session_end_request" and message.get("session_id") == primary_session
            if ending:
                end_attempts += 1
                if scenario in ("closed-settings", "duplicate", "revoked-then-sign-in", "controller-closed") and end_attempts == 1:
                    (capture / "account-sign-out-request-held").write_text("ready", encoding="utf-8")
                    assert release.wait(40), "Owned held logout request timed out"
            if ending and scenario == "already-ended" and end_attempts == 1:
                app.auth_service.end_session(primary_session)
            fail_save = ending and (
                scenario == "persistent-write-failure"
                or scenario == "failed-write-retry" and end_attempts <= 3
                or scenario == "failed-write-once" and end_attempts == 1
            )
            if fail_save:
                original_save = app.state.save_runtime_state

                def failed_removal() -> None:
                    if primary_session not in app.state.sessions:
                        raise OSError("Owned logout save failure")
                    original_save()

                with patch.object(app.state, "save_runtime_state", side_effect=failed_removal):
                    response = original_dispatch(message, **options)
            else:
                response = original_dispatch(message, **options)
            if (ending and scenario == "malformed-confirmation" and end_attempts == 1
                    and response.get("type") == "session_end_response"):
                response["payload"] = {"ok": False}
            if ending and scenario in ("revoked-then-sign-in", "controller-closed"):
                old_request_processed.set()
            returned = response.get("payload", {})
            if returned.get("user_id") == "u_bob" and returned.get("session_id"):
                replacement_session = returned["session_id"]
            payload = message.get("payload", {})
            if (kind == "login_request" and payload.get("device_id") == "account-sign-out-desktop"
                    and response.get("type") == "login_response"):
                primary_session = response["payload"]["session_id"]
            return response

        app.dispatch = dispatch
        env = os.environ.copy()
        env.update({"QT_QPA_PLATFORM": "offscreen", "QT_SCALE_FACTOR": "1", "PYTHONIOENCODING": "utf-8"})
        if qt_bin is not None:
            env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
            env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        log = evidence / "workflow-output.log"
        with (
            local_server(app) as server_address,
            ReplyCutProxy(server_address, drop_end_reply=scenario == "lost-reply") as proxy,
            Peer(server_address) as owner,
            Peer(server_address) as other,
        ):
            address = proxy.address
            owner.login("alice")
            other.login("bob")
            same_device = app.auth_service.login(
                username="alice", password="alice_pw", device_id="account-sign-out-desktop")["session_id"]
            retained = set(app.state.sessions)
            command = [str(binary.resolve()), "--ui-account-sign-out-smoke", "--host", address[0],
                       "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "account-sign-out-desktop", "--display-name", app.state.users["u_alice"].display_name,
                       "--conversation", "conv_alice_bob", "--cache-file", "", "--smoke-save-dir", str(capture)]
            (capture / "account-sign-out-input.json").write_text(
                json.dumps({"case": scenario, "replacement_identifier": "logout-bob@example.test",
                            "replacement_password": "bob_pw", "service_host": address[0],
                            "service_port": address[1]}), encoding="utf-8")
            child = None
            try:
                with log.open("wb") as output:
                    child = subprocess.Popen(command, env=env, stdout=output, stderr=subprocess.STDOUT)
                    def wait_marker(name: str) -> None:
                        deadline = time.monotonic() + 55
                        while not (capture / name).exists():
                            assert child.poll() is None, "Desktop exited before " + name
                            assert time.monotonic() < deadline, "Native logout marker timed out: " + name
                            time.sleep(.005)

                    if scenario in ("failed-write-retry", "persistent-write-failure"):
                        wait_marker("account-sign-out-error-observed")
                        with app._access_state():
                            assert primary_session in app.state.sessions
                            assert end_attempts == 3
                        failed_reload = ServerApplication(**storage)
                        assert primary_session in failed_reload.state.sessions
                        assert owner.request(T.PROFILE_GET_REQUEST, {})["type"] != "error"
                        (capture / "account-sign-out-error-checked").write_text("ready", encoding="utf-8")
                    if scenario in ("closed-settings", "duplicate", "revoked-then-sign-in", "controller-closed"):
                        wait_marker("account-sign-out-held-observed")
                        with app._access_state():
                            assert primary_session in app.state.sessions and end_attempts == 1
                        if scenario == "revoked-then-sign-in":
                            revoked = owner.request(T.DEVICE_REVOKE_REQUEST, {"device_id": "account-sign-out-desktop"})
                            assert revoked["type"] == "device_list_response"
                            wait_marker("account-sign-out-replacement-ready")
                            assert replacement_session and replacement_session in app.state.sessions
                        release.set()
                        (capture / "account-sign-out-request-released").write_text("ready", encoding="utf-8")
                        if scenario in ("revoked-then-sign-in", "controller-closed"):
                            assert old_request_processed.wait(10), "Old logout request never settled on the server"
                            (capture / "account-sign-out-old-request-processed").write_text("ready", encoding="utf-8")
                    wait_marker("account-sign-out-native-finished.json")
                    # Windows may expose a renamed QSaveFile before its final handle is released.
                    deadline = time.monotonic() + 5
                    while True:
                        try:
                            native = json.loads((capture / "account-sign-out-native-finished.json").read_text())
                            break
                        except (PermissionError, FileNotFoundError):
                            assert child.poll() is None, "Desktop exited while publishing its native result"
                            assert time.monotonic() < deadline, "Native result remained unreadable"
                            time.sleep(.005)
                    assert isinstance(native.get("local_retired"), bool)
                    with app._access_state():
                        assert primary_session, "Actual desktop credential was not observed"
                        ended = primary_session not in app.state.sessions
                        expected_retained = retained - ({same_device} if scenario == "revoked-then-sign-in" else set())
                        unaffected = expected_retained <= app.state.sessions.keys()
                    pending = capture / "account-sign-out-authority.pending"
                    pending.write_text(json.dumps({"ended": ended}), encoding="utf-8")
                    pending.replace(capture / "account-sign-out-authority.json")
                    exit_code = child.wait(timeout=20)
                observation = {
                    "case": scenario, "theme": theme,
                    "validation_type": ("fixture-only actual-controller/SDK/TCP/SQLite"
                                        if scenario == "controller-closed" else "actual-native/SDK/TCP/SQLite"),
                    "source_sha256": hashes, "binary_sha256": binary_hash,
                    "local_retired": native["local_retired"], "server_credential_ended": ended,
                    "other_credentials_retained": unaffected, "end_attempts": end_attempts,
                    "desktop_exit_code": exit_code,
                    "external_device_revocation": scenario == "revoked-then-sign-in",
                }
                (evidence / "observation.json").write_text(json.dumps(observation, indent=2) + "\n", encoding="utf-8")
                text = log.read_text(encoding="utf-8", errors="replace")
                assert exit_code == 0, text
                expected_ended = scenario not in ("cancel", "persistent-write-failure")
                assert ended == expected_ended and unaffected, "Logout authority/isolation differs from local state"
                assert native["local_retired"] == (expected_ended and scenario not in ("revoked-then-sign-in", "controller-closed"))
                assert (same_device in app.state.sessions) == (scenario != "revoked-then-sign-in")
                if scenario == "revoked-then-sign-in":
                    assert replacement_session in app.state.sessions
                expected_attempts = {
                    "success": 1, "failed-write-once": 2, "lost-reply": 2, "already-ended": 1,
                    "malformed-confirmation": 2, "cancel": 0, "failed-write-retry": 4,
                    "persistent-write-failure": 3, "closed-settings": 1, "duplicate": 1,
                    "revoked-then-sign-in": 1, "controller-closed": 1,
                }[scenario]
                assert end_attempts == expected_attempts, "Logout did not use the expected same-credential retry"
                assert proxy.dropped.is_set() == (scenario == "lost-reply")
                assert owner.request(T.PROFILE_GET_REQUEST, {})["type"] != "error"
                assert other.request(T.PROFILE_GET_REQUEST, {})["type"] != "error"
                restored = ServerApplication(**storage)
                assert (primary_session not in restored.state.sessions) == expected_ended
                assert expected_retained <= restored.state.sessions.keys()
                if scenario == "revoked-then-sign-in":
                    assert replacement_session in restored.state.sessions
                local = (preferences / "app_desktop_workflow_test.ini").read_text(encoding="utf-8-sig")
                assert all(secret not in local for secret in ("alice_pw", "bob_pw", primary_session))
                versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", text)
                assert versions and versions[1] == versions[2]
                assert expected_qt is None or versions[1] == expected_qt
                assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
                assert hashes == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in inputs}
                observation.update(compiled_qt=versions[1], runtime_qt=versions[2], durable_reload=True,
                                   full_saved_accounts_accepted=False, whole_application_pixel_parity_accepted=False)
                (evidence / "verification.json").write_text(json.dumps(observation, indent=2) + "\n", encoding="utf-8")
            except BaseException:
                with app._access_state():
                    failure = {
                        "case": scenario, "desktop_exit_code": child.poll() if child is not None else None,
                        "server_credential_ended": bool(primary_session) and primary_session not in app.state.sessions,
                        "other_credentials_retained": retained <= app.state.sessions.keys(),
                        "end_attempts": end_attempts, "reply_cut": proxy.dropped.is_set(),
                    }
                (evidence / "failure-observation.json").write_text(
                    json.dumps(failure, indent=2) + "\n", encoding="utf-8")
                raise
            finally:
                release.set()
                if child is not None and child.poll() is None:
                    child.terminate()
                    child.wait(timeout=10)
                for path in capture.glob("*.png"):
                    shutil.copy2(path, evidence / path.name)
    if scenario == "controller-closed":
        print("[ok] fixture-only actual controller destruction, real SDK/TCP cleanup and no late callbacks", theme)
    else:
        print("[ok] actual native authoritative logout, same-device/other-account isolation and SQLite reload", scenario, theme)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="account-logout-evidence-") as temporary:
        for scenario in CASES if args.case == "all" else (args.case,):
            verify(args.binary, args.qt_bin, (args.evidence_dir or Path(temporary)) / scenario,
                   args.theme, args.expected_qt_version, scenario)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
