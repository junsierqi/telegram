"""Exercise retained native accounts against an owned durable TCP service."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import threading
import time
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType
from server.server.state import ConversationRecord


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--case", choices=("switch", "badge", "logout", "inactive-revoke",
                        "inactive-delete", "locked-revoke", "reset", "cancel-switch", "cancel-switch-queued", "old-send", "old-send-newer-draft", "archive-old-send", "duplicate-inactive", "startup-adopt-disconnect"), default="switch")
    args = parser.parse_args()
    root = args.evidence_dir.resolve()
    root.mkdir(parents=True, exist_ok=False)
    binary = args.binary.resolve()
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    database = root / "service.sqlite3"
    app = ServerApplication(db_file=str(database))
    app.state.conversations["runtime_private_alice"] = ConversationRecord(
        conversation_id="runtime_private_alice",
        participant_user_ids=["u_alice"],
        title="Alice private runtime fixture",
        peer_kind="group",
        roles={"u_alice": "owner"},
        messages=[],
    )
    if args.case == "archive-old-send":
        app.state.archived_conversations.setdefault("u_alice", set()).add("runtime_private_alice")
    app.state.users["u_bob"].email = "runtime-bob@example.test"
    app.state.save_runtime_state()
    dispatch = app.dispatch
    counts: dict[str, Counter] = {}
    phase = "prepare"
    event_lock = threading.Lock()
    desktop_credentials: dict[str, str] = {}
    desktop_alice_device = ""
    rejected_duplicate_credential = ""
    stopped = threading.Event()
    remote_failures: list[str] = []

    def observed(message: dict, **options) -> dict:
        nonlocal desktop_alice_device, rejected_duplicate_credential
        response = dispatch(message, **options)
        if (args.case in ("cancel-switch", "cancel-switch-queued") and message.get("type") == "profile_get_request"
                and message.get("actor_user_id") == "u_alice"
                and (root / "runtime-cancel-arm").exists()
                and not (root / "runtime-cancel-entered").exists()):
            # Timing only: keep the real authorized profile response intact.
            (root / "runtime-cancel-entered").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-cancel-release").exists():
                if stopped.wait(0.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native cancellation did not release its real profile response")
        if (args.case in ("old-send", "old-send-newer-draft", "archive-old-send") and message.get("type") == "message_send"
                and message.get("payload", {}).get("text") == "Runtime pending Alice private message"):
            (root / "runtime-old-send-entered").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-old-send-release").exists():
                if stopped.wait(0.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native replacement did not release the persisted old send")
        if (args.case == "startup-adopt-disconnect" and phase == "restart"
                and message.get("type") == "draft_list_request" and message.get("actor_user_id") == "u_alice"
                and not (root / "runtime-adoption-drafts-held").exists()):
            (root / "runtime-adoption-drafts-held").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-adoption-drafts-release").exists():
                if stopped.wait(0.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native adoption fixture did not release real drafts response")
        if (args.case == "startup-adopt-disconnect" and phase == "restart"
                and message.get("type") == "message_send"
                and message.get("payload", {}).get("text") == "Runtime buffered adoption disconnect"):
            (root / "runtime-adoption-message-persisted").write_text("ready", encoding="utf-8")
        if (args.case == "switch" and phase == "restart" and message.get("type") == "session_info_request"
                and message.get("actor_user_id") == "u_alice"):
            (root / "runtime-startup-resume-held").write_text("ready", encoding="utf-8")
            deadline = time.monotonic() + 2.5
            while not (root / "runtime-startup-resume-release").exists():
                if stopped.wait(0.005):
                    break
                if time.monotonic() > deadline:
                    raise TimeoutError("Native foreground handoff did not release real saved resume")
        with event_lock:
            counts.setdefault(phase, Counter())[message.get("type", "")] += 1
            if message.get("type") == "session_info_request":
                actor = message.get("actor_user_id", "")
                counts[phase]["session_info_request:" + actor] += 1
            if (message.get("type") == "login_request" and response.get("type") == "login_response"
                    and message.get("payload", {}).get("device_id") != "connection-fixture-alice"):
                identity = response["payload"]
                if args.case == "duplicate-inactive" and identity["user_id"] in desktop_credentials:
                    rejected_duplicate_credential = identity["session_id"]
                desktop_credentials.setdefault(identity["user_id"], identity["session_id"])
                if identity["user_id"] == "u_alice":
                    desktop_alice_device = identity["device_id"]
            if (args.case == "duplicate-inactive" and rejected_duplicate_credential
                    and message.get("type") == "session_end_request"
                    and message.get("session_id") == rejected_duplicate_credential
                    and response.get("type") == "session_end_response"):
                (root / "runtime-duplicate-cleaned").write_text("ready", encoding="utf-8")
        return response

    app.dispatch = observed
    preferences = root / "Telegram-like"
    preferences.mkdir()
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
        encoding="utf-8",
    )
    env = os.environ.copy()
    qt_bin = args.qt_bin.resolve()
    env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
    env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    env["QT_QPA_PLATFORM"] = "windows"
    env["QT_FORCE_STDERR_LOGGING"] = "1"
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        serving = threading.Thread(target=server.serve_forever, daemon=True)
        serving.start()
        def remote_control() -> None:
            if args.case not in ("inactive-revoke", "inactive-delete", "locked-revoke"):
                return
            try:
                deadline = time.monotonic() + 90
                while not (root / "runtime-remote-ready").exists():
                    if stopped.wait(0.01):
                        return
                    if time.monotonic() > deadline:
                        raise TimeoutError("Native remote-control readiness marker missing")
                with Peer(server.server_address) as controller:
                    controller.login("alice")
                    if args.case == "inactive-delete":
                        response = controller.request(MessageType.ACCOUNT_DELETE_REQUEST,
                                                      {"password": "alice_pw"})
                        assert response["type"] == "account_delete_response"
                    else:
                        assert desktop_alice_device
                        response = controller.request(MessageType.DEVICE_REVOKE_REQUEST,
                                                      {"device_id": desktop_alice_device})
                        assert response["type"] == "device_list_response"
            except (AssertionError, KeyError, OSError, ValueError) as error:
                remote_failures.append(type(error).__name__ + ": " + str(error))

        remote = threading.Thread(target=remote_control, daemon=True)
        remote.start()
        try:
            for phase in (("prepare", "restart") if args.case in ("switch", "startup-adopt-disconnect") else ("prepare",)):
                (root / "account-runtime-input.json").write_text(
                    json.dumps({"phase": phase, "case": args.case}), encoding="utf-8"
                )
                result = subprocess.run(
                    [str(binary), "--ui-account-runtime-smoke", "--host", "127.0.0.1",
                     "--port", str(server.server_address[1]), "--user", "alice",
                     "--password", "alice_pw", "--device", "owned-runtime-validation",
                     "--cache-file", str(root / "account.cache"), "--smoke-save-dir", str(root)],
                    cwd=ROOT, env=env, capture_output=True, text=True, encoding="utf-8",
                    errors="replace", timeout=120, check=False,
                )
                (root / f"interaction-{phase}.log").write_text(
                    result.stdout + result.stderr, encoding="utf-8"
                )
                assert result.returncode == 0, result.stdout + result.stderr
                assert "desktop retained account runtime workflow smoke ok" in result.stdout
                versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", result.stdout)
                assert versions and versions.group(1) == versions.group(2) == "6.11.3"
                assert "[qt-platform] windows" in result.stdout
                if phase == "prepare":
                    expected_logins = 3 if args.case in ("inactive-revoke", "inactive-delete", "locked-revoke", "duplicate-inactive") else 2
                    assert counts[phase]["login_request"] == expected_logins, counts
                    assert not remote_failures, remote_failures
                    secrets = ("alice_pw", "bob_pw", *desktop_credentials.values())
                    if rejected_duplicate_credential:
                        secrets += (rejected_duplicate_credential,)
                    if (root / "accounts.dat").exists():
                        assert all(secret.encode() not in (root / "accounts.dat").read_bytes()
                                   for secret in secrets)
                    settings = (preferences / "app_desktop_workflow_test.ini").read_text(encoding="utf-8-sig")
                    assert all(secret not in settings for secret in secrets)
                    assert counts[phase]["session_info_request"] == 0, counts
                else:
                    assert counts[phase]["login_request"] == 0, counts
                    expected_alice = 2 if args.case == "startup-adopt-disconnect" else 1
                    assert counts[phase]["session_info_request"] == 1 + expected_alice, counts
                    assert counts[phase]["session_info_request:u_bob"] == 1, counts
                    assert counts[phase]["session_info_request:u_alice"] == expected_alice, counts
                    assert counts[phase]["session_end_request"] == 0, counts
        finally:
            stopped.set()
            remote.join(timeout=6)
            server.shutdown()
            serving.join(timeout=5)
            (root / "operation-counts.json").write_text(
                json.dumps(counts, indent=2) + "\n", encoding="utf-8"
            )
    durable = ServerApplication(db_file=str(database))
    alice_credential = desktop_credentials["u_alice"]
    bob_credential = desktop_credentials["u_bob"]
    if args.case == "logout":
        assert alice_credential in durable.state.sessions and bob_credential not in durable.state.sessions
    elif args.case in ("inactive-revoke", "inactive-delete", "locked-revoke"):
        assert alice_credential not in durable.state.sessions and bob_credential in durable.state.sessions
    else:
        assert alice_credential in durable.state.sessions and bob_credential in durable.state.sessions
    if args.case == "duplicate-inactive":
        assert rejected_duplicate_credential and rejected_duplicate_credential not in durable.state.sessions
        assert set(durable.state.sessions) == set(desktop_credentials.values())
    messages = [message for peer in durable.state.conversations.values() for message in peer.messages
                if message.get("text") == "Runtime native Bob message"]
    assert len(messages) == 1, "Native send did not persist exactly once"
    if args.case == "badge":
        badge_messages = [message for peer in durable.state.conversations.values() for message in peer.messages
                          if message.get("text") == "Runtime second badge message"]
        assert len(badge_messages) == 1 and badge_messages[0]["sender_user_id"] == "u_bob"
        assert durable.state.conversations["conv_alice_bob"].read_markers["u_alice"] == badge_messages[0]["message_id"]
        assert set(durable.state.sessions) == set(desktop_credentials.values())
    if args.case == "switch":
        incoming = [message for peer in durable.state.conversations.values() for message in peer.messages
                    if message.get("text") == "Runtime startup unseen Alice message"]
        assert len(incoming) == 1 and incoming[0]["sender_user_id"] == "u_bob"
    if args.case == "startup-adopt-disconnect":
        incoming = [message for peer in durable.state.conversations.values() for message in peer.messages
                    if message.get("text") == "Runtime buffered adoption disconnect"]
        assert len(incoming) == 1 and incoming[0]["sender_user_id"] == "u_bob"
        assert set(durable.state.sessions) == set(desktop_credentials.values())
    if args.case in ("old-send", "old-send-newer-draft", "archive-old-send"):
        pending = [message for peer in durable.state.conversations.values() for message in peer.messages
                   if message.get("text") == "Runtime pending Alice private message"]
        assert len(pending) == 1 and pending[0]["sender_user_id"] == "u_alice"
    assert hashlib.sha256(binary.read_bytes()).hexdigest() == binary_hash
    captures = ("runtime-alice-draft", "runtime-bob-background-unread", "runtime-alice-returned",
                "runtime-bob-returned")
    if args.case in ("switch", "startup-adopt-disconnect"):
        captures += ("runtime-restarted-bob",)
        if args.case == "startup-adopt-disconnect":
            captures += ("runtime-adoption-recovered-alice",)
    elif args.case == "logout":
        captures += ("runtime-after-bob-logout",)
    elif args.case == "reset":
        captures += ("runtime-after-local-reset",)
    elif args.case not in ("old-send", "old-send-newer-draft", "archive-old-send"):
        captures += ("runtime-after-" + args.case,)
    assert all((root / f"{name}.png").stat().st_size > 1000 for name in captures)
    (root / "result.json").write_text(json.dumps({
        "validation_type": "real-product-path", "binary_sha256": binary_hash,
        "native_captures": len(captures), "durable_messages": len(messages),
        "restart_boundary": (
            "Real adoption socket loss retains the saved credential; explicit retry uses the same SID and a new provider."
            if args.case == "startup-adopt-disconnect" else
            "Both saved accounts recover before visiting; inactive Alice receives real Bob push/unread while Bob stays selected."
            if args.case == "switch" else "No restart in this scenario."
        ),
    }, indent=2) + "\n", encoding="utf-8")
    print("retained native accounts, provider reuse, background unread, drafts, cache and restart ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
