"""Verify actual desktop account persistence and switching against owned SQLite/TCP."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from collections.abc import Iterator
from contextlib import contextmanager
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import ErrorCode, MessageType, ServiceError

CASES = (
    "success", "failed-switch", "retry-after-failure", "revoked", "revoked-all", "startup-coalesced",
    "startup-revoked-during-refresh", "locked", "cancel-switch", "reset",
    "reset-write-failure", "credential-save-failure", "cached-pending", "cached-pending-locked",
    "cached-pending-email", "cached-pending-email-locked", "cached-pending-legacy",
)
NATIVE_CACHE_CASES = ("success", "cached-pending")
NATIVE_CACHE_BACKENDS = {
    "win32": "Windows-DPAPI",
    "linux": "Linux-Secret-Service",
    "darwin": "macOS-Keychain",
}
NATIVE_CACHE_MAGIC = {
    "win32": b"TLCC\x01",
    "linux": b"TLCCP\x01",
    "darwin": b"TLCCP\x01",
}
CACHE_CASES = (
    "cached-pending", "cached-pending-locked", "cached-pending-email",
    "cached-pending-email-locked", "cached-pending-legacy",
)
EMAIL_CACHE_CASES = ("cached-pending-email", "cached-pending-email-locked")
LOCKED_CACHE_CASES = ("cached-pending-locked", "cached-pending-email-locked")
REPEATED_CACHE_CASES = (*EMAIL_CACHE_CASES, "cached-pending-legacy")


def verify(binary: Path, qt_bin: Path | None, evidence: Path, scenario: str,
           theme: str, expected_qt: str | None) -> None:
    sources = ["scripts/validate_desktop_account_recovery.py", "client/src/app_desktop/main.cpp",
               "client/src/chat/chat_store.cpp", "client/src/chat/chat_store.h",
               "client/src/storage/chat_cache.cpp", "client/src/storage/chat_cache.h",
               "client/cmake/DesktopApplication.cmake", "client/cmake/DesktopAccountCache.cmake",
               "client/src/app_desktop/accounts/account_cache.cpp",
               "client/src/app_desktop/accounts/account_cache.h",
               "client/src/app_desktop/accounts/account_registry.cpp",
               "client/src/app_desktop/accounts/account_registry.h",
               "client/src/app_desktop/accounts/authentication_controller.cpp",
               "client/src/app_desktop/accounts/authentication_controller.h",
               "client/src/app_desktop/desktop_local_passcode.cpp",
               "client/src/app_desktop/desktop_local_passcode.h",
               "client/src/app_desktop/tests/account_recovery_smoke.cpp",
               "client/src/app_desktop/tests/account_recovery_smoke.h",
               "client/src/transport/control_plane_client.cpp",
               "server/server/services/auth.py", "server/server/protocol.py", "server/server/app.py"]
    hashes = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in sources}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns
               for name in sources if name.endswith((".cpp", ".h"))), "Rebuild account recovery inputs"
    evidence.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.update(QT_QPA_PLATFORM="offscreen", QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    if qt_bin:
        env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
        env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
        env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    with tempfile.TemporaryDirectory(prefix="account-recovery-") as temporary:
        # Keep the harness root and cache base on the same Windows long-path spelling.
        directory = Path(temporary).resolve()
        capture = directory / "ui"
        preferences = capture / "Telegram-like"
        preferences.mkdir(parents=True)
        settings = preferences / "app_desktop_workflow_test.ini"
        settings.write_text("[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
                            encoding="utf-8")
        storage = {"db_file": str(directory / "service.sqlite3")}
        app = ServerApplication(**storage)
        app.state.users["u_bob"].email = "recovery-bob@example.test"
        app.state.save_runtime_state()
        connection_context = threading.local()
        replacement_connection: socket.socket | None = None
        replacement_disconnected = threading.Event()

        @contextmanager
        def tracked_server() -> Iterator[tuple[str, int]]:
            with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
                original_handler = server.RequestHandlerClass

                def track_connection(
                    connection: socket.socket, client_address: tuple[str, int],
                    owner: ThreadedControlPlaneServer,
                ) -> None:
                    connection_context.connection = connection
                    try:
                        original_handler(connection, client_address, owner)
                    finally:
                        if connection is replacement_connection:
                            replacement_disconnected.set()
                        del connection_context.connection

                server.RequestHandlerClass = track_connection
                serving = threading.Thread(target=server.serve_forever, daemon=True)
                serving.start()
                try:
                    yield server.server_address
                finally:
                    server.shutdown()
                    serving.join(timeout=5)
                    assert not serving.is_alive(), "Owned recovery service did not stop"

        current_phase = "seed"
        failed_sync = False
        recoveries = 0
        recoveries_by_actor: dict[str, int] = {}
        recovery_attempts: list[dict[str, object]] = []
        versions: list[tuple[str, str]] = []
        feedback_observations: list[dict] = []
        ended: list[str] = []
        dispatch_original = app.dispatch
        release_recovery = threading.Event()
        release_startup_resume = threading.Event()
        release_startup_refresh = threading.Event()
        startup_sync_count = 0
        fixture_credentials: set[str] = set()
        cancelled_disconnected = threading.Event()
        held_session = ""
        held_until_cancellation = False
        release_pending_send = threading.Event()
        pending_send_count = 0
        pending_fault_injected = False
        pending_reply_held_until_capture = False
        operation_counts: dict[str, int] = {}
        protocol_errors: list[dict[str, str]] = []
        unregister_original = app.connection_registry.unregister
        register_original = app.connection_registry.register
        recovery_writer = None

        def register(session_id, writer):
            nonlocal recovery_writer
            register_original(session_id, writer)
            if session_id == held_session and release_recovery.is_set():
                recovery_writer = writer

        app.connection_registry.register = register

        def unregister(session_id, writer=None):
            unregister_original(session_id, writer)
            if (session_id == held_session and recovery_writer is not None
                    and writer is recovery_writer and release_recovery.is_set()):
                cancelled_disconnected.set()

        app.connection_registry.unregister = unregister

        def observe_response(operation: str, response: dict) -> dict:
            if response.get("type") == "error":
                payload = response.get("payload", {})
                code = payload.get("code", payload.get("error_code", "unknown"))
                protocol_errors.append({"operation": operation, "code": str(code)})
            return response

        def dispatch(message, **options):
            nonlocal failed_sync, recoveries, held_session, pending_send_count, pending_fault_injected
            nonlocal replacement_connection, startup_sync_count
            operation = str(message.get("type", ""))
            operation_counts[operation] = operation_counts.get(operation, 0) + 1
            if (scenario in CACHE_CASES and message.get("type") == "message_send"
                    and message.get("payload", {}).get("text") == "Owned cached pending text"):
                pending_send_count += 1
                if current_phase == "seed":
                    def interrupt_pending_send(*args, **kwargs):
                        nonlocal pending_fault_injected
                        (capture / "account-cache-send-held").write_text("ready", encoding="utf-8")
                        assert release_pending_send.wait(35), "Owned pending send barrier timed out"
                        pending_fault_injected = True
                        raise ServiceError(ErrorCode.UNKNOWN, "Owned pre-mutation interruption.")

                    entry = ("send_message_once" if message.get("payload", {}).get("request_id")
                             else "send_message")
                    with patch.object(app.chat_service, entry, side_effect=interrupt_pending_send):
                        return observe_response(operation, dispatch_original(message, **options))
            if message.get("type") == "session_info_request":
                recoveries += 1
                actor = message.get("actor_user_id", "")
                recoveries_by_actor[actor] = recoveries_by_actor.get(actor, 0) + 1
                recovery_attempts.append({
                    "actor": actor, "phase": current_phase,
                    "background_settled": (capture / "account-recovery-background-settled.json").exists(),
                })
                if current_phase == "credential-save-failure" and actor == "u_bob":
                    replacement_connection = connection_context.connection
            if ((current_phase == "failed-switch" or (current_phase == "retry-after-failure" and not failed_sync))
                    and message.get("type") == "conversation_sync"
                    and message.get("actor_user_id") == "u_alice"):
                failed_sync = True
                with patch.object(app.chat_service, "sync_for_user_since",
                                  side_effect=ServiceError(ErrorCode.UNKNOWN, "Owned recovery sync failure.")):
                    return observe_response(operation, dispatch_original(message, **options))
            response = dispatch_original(message, **options)
            observe_response(operation, response)
            if (current_phase == "cancel-switch" and message.get("type") == "session_info_request"
                    and message.get("actor_user_id") == "u_alice"
                    and recoveries_by_actor.get("u_alice") == 1):
                assert not release_recovery.is_set(), "Recovery barrier was released before cancellation"
                held_session = message["session_id"]
                (capture / "account-recovery-request-held").write_text("ready", encoding="utf-8")
                assert release_recovery.wait(35), "Owned recovery cancellation barrier timed out"
            if (current_phase == "startup-coalesced" and operation == "session_info_request"
                    and message.get("actor_user_id") == "u_bob"
                    and not (capture / "account-startup-resume-held").exists()):
                (capture / "account-startup-resume-held").write_text("ready", encoding="utf-8")
                assert release_startup_resume.wait(2.5), "Repeated startup did not release its real resume"
            if (current_phase == "startup-revoked-during-refresh" and operation == "conversation_sync"
                    and message.get("actor_user_id") == "u_bob"):
                startup_sync_count += 1
                if startup_sync_count == 2:
                    (capture / "account-startup-refresh-held").write_text("ready", encoding="utf-8")
                    assert release_startup_refresh.wait(2.5), "Initial refresh revocation barrier was not released"
            if message.get("type") == "session_end_request" and response.get("type") == "session_end_response":
                ended.append(message.get("session_id", ""))
            return response

        app.dispatch = dispatch
        with tracked_server() as address:
            def launch(phase: str) -> None:
                nonlocal current_phase, held_until_cancellation, pending_reply_held_until_capture
                current_phase = phase
                release_recovery.clear()
                release_startup_resume.clear()
                release_startup_refresh.clear()
                recoveries_before_phase = recoveries
                for marker in ("account-recovery-passed-" + phase,
                               "account-recovery-locked", "account-recovery-lock-checked",
                               "account-feedback-observation.json"):
                    (capture / marker).unlink(missing_ok=True)
                iteration = recoveries + 1 if scenario in CACHE_CASES and phase != "seed" else 0
                (capture / "account-recovery-input.json").write_text(json.dumps({
                    "phase": phase, "case": scenario, "recovery_iteration": iteration,
                }), encoding="utf-8")
                command = [str(binary.resolve()), "--ui-account-recovery-smoke", "--host", address[0],
                           "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                           "--device", "account-recovery-desktop", "--cache-file", "",
                           "--smoke-save-dir", str(capture)]
                if scenario in CACHE_CASES:
                    command[command.index("--cache-file") + 1] = str((capture / "owned-chat-cache").resolve())
                log = evidence / (phase + ".log")
                started = time.monotonic()
                with log.open("wb") as output:
                    child = subprocess.Popen(command, env=env, stdout=output, stderr=subprocess.STDOUT)
                    try:
                        if scenario in CACHE_CASES and phase == "seed":
                            deadline = time.monotonic() + 30
                            passed = capture / "account-recovery-passed-seed"
                            while (not passed.exists() and child.poll() is None
                                   and time.monotonic() < deadline):
                                if "workflow failed:" in log.read_text(encoding="utf-8", errors="replace"):
                                    break
                                time.sleep(.005)
                            if passed.exists():
                                assert (capture / "account-cache-send-held").exists()
                                assert not release_pending_send.is_set()
                                pending_reply_held_until_capture = True
                            # Unblock an aborting fixture too; acceptance requires the captured flag below.
                            release_pending_send.set()
                        if phase == "locked" or phase in LOCKED_CACHE_CASES:
                            deadline = time.monotonic() + 35
                            while not (capture / "account-recovery-locked").exists():
                                assert child.poll() is None and time.monotonic() < deadline, "Startup lock not shown"
                                time.sleep(.005)
                            assert recoveries == recoveries_before_phase, "Locked startup sent the protected saved credential"
                            (capture / "account-recovery-lock-checked").write_text("ready", encoding="utf-8")
                        if phase == "cancel-switch":
                            deadline = time.monotonic() + 35
                            while not (capture / "account-recovery-cancelled").exists():
                                assert child.poll() is None and time.monotonic() < deadline, "Native cancellation missing"
                                time.sleep(.005)
                            assert held_session and not release_recovery.is_set()
                            held_until_cancellation = True
                            release_recovery.set()
                            assert cancelled_disconnected.wait(15), "Cancelled SDK connection did not actually close"
                            with app._access_state():
                                assert app.auth_service.resolve_session(held_session).user_id == "u_alice"
                            assert not ended, "Cancelling restore revoked an existing saved credential"
                            (capture / "account-recovery-cancel-checked").write_text("ready", encoding="utf-8")
                        if phase == "startup-coalesced":
                            deadline = time.monotonic() + 35
                            repeated = capture / "account-startup-repeated.json"
                            while not repeated.exists():
                                assert child.poll() is None and time.monotonic() < deadline, "Repeated startup missing"
                                time.sleep(.005)
                            assert recoveries_by_actor == {"u_bob": 1}, recoveries_by_actor
                            release_startup_resume.set()
                        if phase == "startup-revoked-during-refresh":
                            deadline = time.monotonic() + 35
                            held = capture / "account-startup-refresh-unactivated.json"
                            while not held.exists():
                                assert child.poll() is None and time.monotonic() < deadline, "Initial refresh not held"
                                time.sleep(.005)
                            with Peer(address) as controller:
                                controller.login("bob")
                                fixture_credentials.add(controller.credential)
                                desktop = next(session for session in initial.values() if session.user_id == "u_bob")
                                response = controller.request(MessageType.DEVICE_REVOKE_REQUEST,
                                                              {"device_id": desktop.device_id})
                                assert response["type"] == "device_list_response"
                                response = controller.request(MessageType.SESSION_END_REQUEST, {})
                                assert response["type"] == "session_end_response"
                            release_startup_refresh.set()
                            (capture / "account-startup-revocation-done").write_text("ready", encoding="utf-8")
                        if phase == "credential-save-failure":
                            deadline = time.monotonic() + 35
                            ready = capture / "credential-replacement-disconnect-ready"
                            while not ready.exists():
                                assert child.poll() is None and time.monotonic() < deadline, "Replacement fixture was not ready"
                                time.sleep(.005)
                            assert replacement_connection is not None
                            # Transport-loss fixture only: preserve the old remote
                            # authorization and encrypted catalogue for replacement.
                            replacement_connection.shutdown(socket.SHUT_RDWR)
                            # Release native replacement after FIN. Waiting for the
                            # server read handler here is circular on Windows: the
                            # SDK retires its old socket during the replacement.
                            with app._access_state():
                                old_bob = next(token for token, saved in initial.items() if saved.user_id == "u_bob")
                                assert app.auth_service.resolve_session(old_bob).user_id == "u_bob"
                            (capture / "credential-replacement-disconnected").write_text("ready", encoding="utf-8")
                        code = child.wait(timeout=110)
                    finally:
                        if scenario in CACHE_CASES and phase == "seed":
                            release_pending_send.set()
                        if phase == "cancel-switch":
                            release_recovery.set()
                        release_startup_resume.set()
                        release_startup_refresh.set()
                        if child.poll() is None:
                            child.terminate()
                            child.wait(timeout=15)
                text = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>",
                              log.read_text(encoding="utf-8", errors="replace"))
                log.write_text(text, encoding="utf-8")
                observation = capture / "credential-retirement-observation.json"
                if observation.exists():
                    (evidence / observation.name).write_bytes(observation.read_bytes())
                for picture in capture.glob("*.png"):
                    (evidence / picture.name).write_bytes(picture.read_bytes())
                with app._access_state():
                    actors = sorted(session.user_id for session in app.state.sessions.values())
                (evidence / ("phase-" + phase + ".json")).write_text(json.dumps({
                    "phase": phase, "exit_code": code, "seconds": time.monotonic() - started,
                    "request_counts": dict(operation_counts), "protocol_errors": list(protocol_errors),
                    "recovery_attempts": list(recovery_attempts),
                    "fixture_controller_credentials": len(fixture_credentials),
                    "fixture_controller_ended": bool(fixture_credentials) and fixture_credentials <= set(ended),
                    "credential_actors": actors,
                }, indent=2) + "\n", encoding="utf-8")
                feedback_file = capture / "account-feedback-observation.json"
                if feedback_file.exists():
                    (evidence / ("feedback-" + phase + ".json")).write_bytes(feedback_file.read_bytes())
                if code != 0:
                    print(text, flush=True)
                assert code == 0, text[-7000:]
                assert feedback_file.exists(), "Native feedback observation missing"
                feedback = json.loads(feedback_file.read_text(encoding="utf-8"))
                assert feedback["phase"] == phase and feedback["diagnostic_toasts"] == []
                assert feedback["registering_status_probe"] == (phase == "seed")
                if phase == "seed":
                    assert "Connecting..." in feedback["lifecycle_statuses"]
                    assert "Registering..." in feedback["lifecycle_statuses"]
                feedback_observations.append(feedback)
                assert (capture / ("account-recovery-passed-" + phase)).exists()
                version = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", text)
                assert version and version[1] == version[2]
                assert expected_qt is None or version[1] == expected_qt
                versions.append((version[1], version[2]))

            launch("seed")
            with app._access_state():
                initial = dict(app.state.sessions)
            assert len(initial) == 2, "Actual initial account logins did not create exactly two credentials"
            assert not ended, "Adding an account ended the previous saved account"
            secrets = ("alice_pw", "bob_pw", *initial)
            assert all(secret.encode() not in (capture / "accounts.dat").read_bytes() for secret in secrets)
            assert all(secret not in settings.read_text(encoding="utf-8-sig") for secret in secrets)
            if scenario in CACHE_CASES:
                first_cache = (capture / "account-cache-first-authenticated.protected").read_bytes()
                assert first_cache.startswith(NATIVE_CACHE_MAGIC[sys.platform]), "First authenticated snapshot was not sealed"
                assert all(secret.encode() not in first_cache for secret in secrets)
                (evidence / "first-authenticated-chat-cache.protected").write_bytes(first_cache)
                metadata = json.loads((capture / "account-cache-seed.json").read_text(encoding="utf-8"))
                cache_path = Path(metadata["cache_file"]).resolve()
                assert cache_path.is_relative_to(capture.resolve()) and cache_path.is_file()
                encrypted_cache = cache_path.read_bytes()
                assert b"Owned cached pending text" not in encrypted_cache
                with app._access_state():
                    seed_server_messages = sum(message.get("text") == "Owned cached pending text"
                                               for peer in app.state.conversations.values() for message in peer.messages)
                seed_persisted = ServerApplication(**storage)
                seed_durable_messages = sum(message.get("text") == "Owned cached pending text"
                                            for peer in seed_persisted.state.conversations.values()
                                            for message in peer.messages)
                assert seed_server_messages == seed_durable_messages == 0
                (evidence / "seed-chat-cache.protected").write_bytes(encrypted_cache)
                (evidence / "cache-seed-observation.json").write_text(json.dumps({
                    "pending_fault_injected": pending_fault_injected,
                    "reply_held_until_native_capture": pending_reply_held_until_capture,
                    "server_matching_messages": seed_server_messages,
                    "durable_matching_messages": seed_durable_messages,
                    "pending_id": metadata["pending_id"], "protected_cache_sha256":
                    hashlib.sha256(encrypted_cache).hexdigest(), "pending_send_requests": pending_send_count,
                    "fault": "explicit injected pre-mutation failure; no successful delivery ACK",
                }, indent=2) + "\n", encoding="utf-8")
                assert pending_send_count == 1 and pending_fault_injected and pending_reply_held_until_capture
                if scenario == "cached-pending-legacy":
                    legacy_path = Path(metadata["legacy_file"]).resolve()
                    assert legacy_path.is_relative_to(capture.resolve()) and legacy_path != cache_path
                    assert not legacy_path.exists(), "Declared legacy destination was already occupied"
                    legacy_fixture = (capture / "account-cache-legacy-fixture.protected").read_bytes()
                    assert legacy_fixture.startswith(NATIVE_CACHE_MAGIC[sys.platform])
                    legacy_path.write_bytes(legacy_fixture)
                    (evidence / "declared-legacy-chat-cache.protected").write_bytes(legacy_fixture)
                    cache_path.unlink()
                if scenario in EMAIL_CACHE_CASES:
                    # This owned fixture represents an address changed elsewhere;
                    # the separate account-editor workflow covers its UI/challenge.
                    app.auth_service.update_verified_email(
                        "u_bob", "cache-renamed-bob@example.test", "bob_pw", "")
                    changed = ServerApplication(**storage)
                    assert changed.state.users["u_bob"].email == "cache-renamed-bob@example.test"
            if scenario in ("revoked", "revoked-all"):
                for token, session in initial.items():
                    if scenario == "revoked-all" or session.user_id == "u_bob":
                        app.auth_service.end_session(token)
            launch(scenario)
            if scenario in REPEATED_CACHE_CASES:
                # A second process must use the persisted namespace/current email,
                # not a one-off hint remaining in the previous window's memory.
                shutil.copy2(evidence / (scenario + ".log"), evidence / "first-recovery.log")
                shutil.copy2(evidence / ("phase-" + scenario + ".json"), evidence / "phase-first-recovery.json")
                for image in list(evidence.glob("*.png")):
                    shutil.copy2(image, image.with_name("first-recovery-" + image.name))
                shutil.copy2(capture / "account-cache-resumed.json", evidence / "first-cache-resumed.json")
                launch(scenario)
            if scenario in CACHE_CASES:
                resumed = json.loads((capture / "account-cache-resumed.json").read_text(encoding="utf-8"))
                assert Path(resumed["cache_file"]).resolve() == cache_path
                assert resumed["cache_scope"] == metadata["cache_scope"]
                assert resumed["cache_owner"] == metadata["cache_owner"]
                assert resumed["pending_id"] == metadata["pending_id"] and resumed["preference_retained"]
                (evidence / "cache-resumed.json").write_text(json.dumps(resumed, indent=2) + "\n", encoding="utf-8")
                if scenario in EMAIL_CACHE_CASES:
                    assert resumed["identifier"] == "cache-renamed-bob@example.test"
                if scenario == "cached-pending-legacy":
                    assert legacy_path.read_bytes() == legacy_fixture, "Legacy migration altered its retained source"
            with app._access_state():
                remaining = dict(app.state.sessions)
            if scenario == "reset":
                added = set(remaining) - set(initial)
                assert len(added) == 1 and set(initial) <= set(remaining) and not ended
                assert remaining[next(iter(added))].user_id == "u_alice" and recoveries == 0
            elif scenario == "credential-save-failure":
                assert replacement_disconnected.wait(5), "Replaced inactive SDK connection did not close"
                assert set(remaining) == set(initial) and len(ended) == 1 and ended[0] not in initial
                assert recoveries == 2, "Replacement logout did not reuse the retained Alice provider"
                assert recoveries_by_actor == {"u_bob": 1, "u_alice": 1}
            else:
                assert not (set(remaining) - set(initial)), "Restart/switch issued an additional credential"
            if scenario in CACHE_CASES:
                assert set(remaining) == set(initial) and not ended
                assert recoveries == (4 if scenario in REPEATED_CACHE_CASES else 2)
                expected_per_actor = 2 if scenario in REPEATED_CACHE_CASES else 1
                assert recoveries_by_actor == {"u_bob": expected_per_actor, "u_alice": expected_per_actor}
                assert pending_send_count == 1, "Recovery automatically resent an ambiguous cached message"
                with app._access_state():
                    assert all(message.get("text") != "Owned cached pending text"
                               for peer in app.state.conversations.values() for message in peer.messages)
            if scenario in ("success", "locked", "reset-write-failure", "startup-coalesced"):
                assert len(remaining) == 1 and len(ended) == 1
                assert all(session.user_id == "u_bob" for session in remaining.values())
                # Startup restores Bob and inactive Alice once each.
                # Foreground selection reuses those accepted providers.
                assert recoveries == 2
                assert recoveries_by_actor == {"u_bob": 1, "u_alice": 1}
            elif scenario == "retry-after-failure":
                assert failed_sync and len(remaining) == 1 and len(ended) == 1
                assert all(session.user_id == "u_bob" for session in remaining.values())
                assert recoveries == 3 and recoveries_by_actor == {"u_bob": 1, "u_alice": 2}
                alice_attempts = [attempt for attempt in recovery_attempts if attempt["actor"] == "u_alice"]
                assert [attempt["background_settled"] for attempt in alice_attempts] == [False, True]
            elif scenario in ("failed-switch", "cancel-switch"):
                assert set(remaining) == set(initial) and not ended
                assert failed_sync == (scenario == "failed-switch")
                # Explicit retry after background failure, or unlock after a
                # canceled background resume, each starts one additional Alice attempt.
                assert recoveries == 3, (recoveries, recoveries_by_actor, operation_counts)
                assert recoveries_by_actor == {"u_bob": 1, "u_alice": 2}
                if scenario == "failed-switch":
                    alice_attempts = [attempt for attempt in recovery_attempts if attempt["actor"] == "u_alice"]
                    assert [attempt["background_settled"] for attempt in alice_attempts] == [False, True]
            elif scenario in ("revoked", "startup-revoked-during-refresh"):
                assert len(remaining) == 1 and recoveries == 2
                assert all(session.user_id == "u_alice" for session in remaining.values())
                assert recoveries_by_actor == {"u_bob": 1, "u_alice": 1}
                if scenario == "startup-revoked-during-refresh":
                    assert startup_sync_count == 2 and len(fixture_credentials) == 1
                    assert set(ended) == fixture_credentials and not (fixture_credentials & set(remaining))
                else:
                    assert not ended
            elif scenario == "revoked-all":
                assert not remaining and not ended and recoveries == 2
                assert recoveries_by_actor == {"u_bob": 1, "u_alice": 1}
        private_values = ("alice_pw", "bob_pw", "Owned-passcode-112", *initial, *remaining, *ended, *fixture_credentials)
        local_settings = settings.read_text(encoding="utf-8-sig")
        assert all(value not in local_settings for value in private_values), "Local settings exposed a secret"
        if (capture / "accounts.dat").exists():
            encrypted = (capture / "accounts.dat").read_bytes()
            assert all(value.encode() not in encrypted for value in private_values), "Account file exposed a secret"
        persisted = ServerApplication(**storage)
        assert set(persisted.state.sessions) == set(remaining), "Durable account sessions differ"
        if scenario in CACHE_CASES:
            assert all(message.get("text") != "Owned cached pending text"
                       for peer in persisted.state.conversations.values() for message in peer.messages)
        assert hashes == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in sources}
        assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
        (evidence / "verification.json").write_text(json.dumps({
            "case": scenario, "theme": theme, "validation_type": "actual-native/SDK/TCP/SQLite/" + NATIVE_CACHE_BACKENDS[sys.platform],
            "source_sha256": hashes, "binary_sha256": binary_hash, "recoveries": recoveries,
            "recoveries_by_actor": recoveries_by_actor,
            "new_credentials_during_recovery": 0, "ended_credentials": len(ended),
            "native_lifecycle_feedback_checked": True,
            "registering_adapter_probe_is_fixture_only": True,
            "native_feedback_observations": feedback_observations,
            "cancelled_existing_credential_retained": scenario == "cancel-switch",
            "cancelled_candidate_connection_closed": cancelled_disconnected.is_set(),
            "recovery_reply_held_until_cancellation": held_until_cancellation,
            "credentials_added_after_local_reset": int(scenario == "reset"),
            "replacement_write_failure_retired_locally": scenario == "credential-save-failure",
            "credential_write_failure_visible": scenario == "credential-save-failure",
            "inactive_transport_loss_fixture": replacement_disconnected.is_set(),
            "cache_io_enabled": scenario in CACHE_CASES,
            "first_authenticated_cache_protected": scenario in CACHE_CASES,
            "first_authenticated_cache_before_secondary_login": scenario in CACHE_CASES,
            "first_authenticated_cache_actor": "u_alice" if scenario in CACHE_CASES else "",
            "first_authenticated_cache_sha256": (
                hashlib.sha256(first_cache).hexdigest() if scenario in CACHE_CASES else ""
            ),
            "cached_pending_survived_verified_full_sync": scenario in CACHE_CASES,
            "cached_pending_send_requests": pending_send_count,
            "pending_fault_injected": pending_fault_injected,
            "reply_held_until_native_capture": pending_reply_held_until_capture,
            "cached_pending_passcode_gate": scenario in LOCKED_CACHE_CASES,
            "cache_owner_and_namespace_retained": scenario in CACHE_CASES,
            "cache_email_change_fixture": scenario in EMAIL_CACHE_CASES,
            "cache_legacy_file_fixture": scenario == "cached-pending-legacy",
            "cache_recovery_processes": (2 if scenario in REPEATED_CACHE_CASES else 1) if scenario in CACHE_CASES else 0,
            "durable_remaining_credentials": len(remaining), "expected_qt": expected_qt,
            "compiled_qt": versions[-1][0], "runtime_qt": versions[-1][1],
            "process_qt_versions": versions,
            "background_accounts_accepted": False, "multiple_windows_accepted": False,
            "whole_application_ui_accepted": False,
        }, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual saved account recovery", scenario, theme)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    if sys.platform not in ("win32", "linux", "darwin"):
        parser.error("Native account recovery acceptance requires Windows, Linux or macOS")
    if sys.platform != "win32" and args.case not in NATIVE_CACHE_CASES:
        parser.error("Linux/macOS acceptance requires explicit --case success or cached-pending")
    with tempfile.TemporaryDirectory(prefix="account-recovery-evidence-") as temporary:
        for scenario in CASES if args.case == "all" else (args.case,):
            verify(args.binary, args.qt_bin, (args.evidence_dir or Path(temporary)) / scenario,
                   scenario, args.theme, args.expected_qt_version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
