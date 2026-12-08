"""Verify production conversation-call controls against an owned durable service."""
from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_contact_batch import seed_users, sign_in
from scripts.validate_conversation_calls import control, group, request
from server.main import _build_call_media_grant
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.media_plane import serve_udp_in_thread
from server.server.protocol import MessageType


def drop_committed_start(server: ThreadedControlPlaneServer, conversation: str) -> threading.Event:
    dropped = threading.Event()
    original = server.RequestHandlerClass

    class Stream:
        def __init__(self, stream):
            self.stream = stream

        def write(self, frame):
            envelope = json.loads(frame)
            call = envelope.get("payload", {}).get("call")
            if (not dropped.is_set() and envelope.get("type") == "conversation_call_state"
                    and not envelope.get("correlation_id", "").startswith("push_")
                    and isinstance(call, dict) and call.get("conversation_id") == conversation
                    and call.get("owner_user_id") == "u_alice" and not call.get("ended")):
                dropped.set()
                return len(frame)
            return self.stream.write(frame)

        def __getattr__(self, name):
            return getattr(self.stream, name)

    class Handler(original):
        def setup(self):
            super().setup()
            self.wfile = Stream(self.wfile)

    server.RequestHandlerClass = Handler
    return dropped


def verify(binary: Path, qt_bin: Path, evidence: Path, storage: Path, theme: str,
           servers: list[ThreadedControlPlaneServer]) -> None:
    relay_thread, relay = serve_udp_in_thread("127.0.0.1", 0)
    relay_host, relay_port = relay.server_address
    parameters = {"db_file": str(storage), "call_relay_endpoint": f"{relay_host}:{relay_port}"}
    app = ServerApplication(**parameters)
    ids = seed_users(app)
    relay.call_grant = _build_call_media_grant(app.state)
    evidence.mkdir(parents=True, exist_ok=False)
    stop = threading.Event()
    failures: list[str] = []
    starts: list[str] = []
    malformed_selected: list[float] = []
    dropped: list[threading.Event] = []
    try:
        with local_server(app) as address, Peer(address) as bob, Peer(address) as alice:
            sign_in(bob, "bob", "conversation-call-controller")
            sign_in(alice, "alice", "conversation-call-seed")
            conversation = group(bob, [ids["alice"], ids["carol"]], "Actual active group")
            channel = group(alice, [], "Actual channel broadcast", "channel")

            def set_role(role: str) -> None:
                request(bob, MessageType.CONVERSATION_ROLE_UPDATE_REQUEST, {
                    "conversation_id": conversation, "target_user_id": ids["alice"], "role": role,
                }, "conversation_updated")

            set_role("admin")
            initial = control(bob, conversation, "start", key="1" * 32)["call"]
            (evidence / "conversation-calls-input.json").write_text(json.dumps({
                "group": conversation, "channel": channel, "call": initial["conference_id"],
            }), encoding="utf-8")
            preferences = evidence / "Telegram-like"
            preferences.mkdir()
            (preferences / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
                encoding="utf-8",
            )
            original_dispatch = app.dispatch

            def dispatch(message: dict, **kwargs) -> dict:
                payload = message.get("payload", {})
                if (message.get("type") == MessageType.CONVERSATION_CALL_REQUEST
                        and payload.get("operation") == "start"
                        and payload.get("conversation_id") == conversation
                        and message.get("actor_user_id") == ids["alice"]):
                    starts.append(payload.get("send_key", ""))
                response = original_dispatch(message, **kwargs)
                if (message.get("type") == MessageType.CONVERSATION_CALL_REQUEST
                        and payload.get("operation") == "get"
                        and payload.get("conversation_id") == channel
                        and (not malformed_selected or time.monotonic() - malformed_selected[0] < 1.0)
                        and response.get("type") == "conversation_call_state"):
                    malformed_selected.append(time.monotonic())
                    response["payload"]["can_start"] = "invalid-boolean"
                return response

            app.dispatch = dispatch
            # Install the fault only on this already-created owned server.
            server = servers[-1]
            dropped.append(drop_committed_start(server, conversation))

            def run_remote() -> None:
                phases = ("demote", "promote", "rename", "remove", "restore", "end")
                for phase in phases:
                    marker = evidence / (phase + ".request")
                    while not stop.wait(0.01) and not marker.exists():
                        pass
                    if stop.is_set():
                        return
                    try:
                        if phase in {"demote", "promote"}:
                            set_role("member" if phase == "demote" else "admin")
                        elif phase == "rename":
                            synced = request(bob, MessageType.CONVERSATION_SYNC, {}, "conversation_sync")
                            current = next(item for item in synced["conversations"]
                                           if item["conversation_id"] == conversation)
                            request(bob, MessageType.GROUP_PROFILE_UPDATE_REQUEST, {
                                "conversation_id": conversation, "title": "Renamed live group",
                                "description": "", "version": current["version"],
                            }, "conversation_updated")
                        elif phase == "remove":
                            request(bob, MessageType.CONVERSATION_REMOVE_PARTICIPANT, {
                                "conversation_id": conversation, "user_id": ids["alice"],
                            }, "conversation_updated")
                        elif phase == "restore":
                            request(bob, MessageType.CONVERSATION_ADD_PARTICIPANT, {
                                "conversation_id": conversation, "user_id": ids["alice"],
                            }, "conversation_updated")
                            set_role("admin")
                        else:
                            current = control(bob, conversation)["call"]
                            control(bob, conversation, "end", call=current["conference_id"],
                                    revision=current["revision"])
                        value = "ok"
                    except (AssertionError, OSError, ValueError, KeyError, StopIteration) as error:
                        failures.append(type(error).__name__ + ": " + str(error))
                        value = "error"
                    temporary = evidence / (phase + ".result.tmp")
                    temporary.write_text(value)
                    temporary.replace(evidence / (phase + ".result"))

            worker = threading.Thread(target=run_remote)
            worker.start()
            environment = dict(os.environ)
            environment.setdefault("QT_QPA_PLATFORM", "offscreen")
            environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
            environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
            command = [str(binary.resolve()), "--ui-conversation-calls-smoke", "--host", address[0],
                       "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "conversation-calls-native", "--conversation", conversation,
                       "--cache-file", "", "--smoke-save-dir", str(evidence.resolve())]
            try:
                result = subprocess.run(command, env=environment, capture_output=True, text=True,
                                        encoding="utf-8", errors="replace", timeout=90, check=False)
                (evidence / "desktop.log").write_text(result.stdout + result.stderr, encoding="utf-8")
                assert not result.returncode, (result.stdout + result.stderr)[-3500:]
            except subprocess.TimeoutExpired as error:
                output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                                 else value or "" for value in (error.stdout, error.stderr))
                (evidence / "desktop-timeout.log").write_text(output)
                raise
            finally:
                stop.set()
                worker.join(timeout=10)
            assert not worker.is_alive() and not failures, failures
            assert malformed_selected
            assert dropped and dropped[0].is_set(), "Committed creation reply was not dropped"
            assert len(starts) == 2 and len(set(starts)) == 1 and len(starts[0]) == 32, starts
            records = [record for record in app.state.conferences.values()
                       if record.conversation_id in {conversation, channel}]
            assert len(records) == 3 and all(record.ended for record in records)
            assert len({record.conference_id for record in records}) == 3
            proof = json.loads((evidence / "conversation-calls-verification.json").read_text())
            assert all(proof.values())
        restored = ServerApplication(**parameters)
        records = [record for record in restored.state.conferences.values()
                   if record.conversation_id in {conversation, channel}]
        assert len(records) == 3 and all(record.ended for record in records)
        assert len({record.start_key_hash for record in records}) == 3
        print("[ok] actual production Calls navigation/Join/header, current admin/title/revocation, lost-reply nonce and durable terminal state")
    finally:
        stop.set()
        relay.shutdown()
        relay.server_close()
        relay_thread.join(timeout=5)


def verify_paged(binary: Path, qt_bin: Path, evidence: Path, storage: Path, theme: str) -> None:
    app = ServerApplication(db_file=str(storage))
    ids = seed_users(app)
    evidence.mkdir(parents=True, exist_ok=False)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        sign_in(alice, "alice", "paged-call-owner-alice")
        sign_in(bob, "bob", "paged-call-owner-bob")
        conversations = []
        for index in range(51):
            owner, other = (bob, ids["alice"]) if index < 26 else (alice, ids["bob"])
            conversation = group(owner, [other], f"Paged call {index + 1:02d}")
            control(owner, conversation, "start", key=f"{index + 1:032x}")
            conversations.append(conversation)
        (evidence / "conversation-calls-input.json").write_text(json.dumps({
            "paged": True, "conversations": conversations,
        }), encoding="utf-8")
        preferences = evidence / "Telegram-like"
        preferences.mkdir()
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
            encoding="utf-8",
        )
        original = app.dispatch
        pages: list[str] = []
        corrupted: list[str] = []

        def dispatch(message: dict, **kwargs) -> dict:
            response = original(message, **kwargs)
            if (message.get("type") == MessageType.CONVERSATION_CALLS_REQUEST
                    and message.get("actor_user_id") == ids["alice"]):
                before = message.get("payload", {}).get("before", "")
                pages.append(before)
                if before and not corrupted and response.get("type") == "conversation_calls_response":
                    corrupted.append(before)
                    response["payload"]["calls"] = "owned malformed second page"
            return response

        app.dispatch = dispatch
        environment = dict(os.environ)
        environment.setdefault("QT_QPA_PLATFORM", "offscreen")
        environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
        environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
        environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        command = [str(binary.resolve()), "--ui-conversation-calls-smoke", "--host", address[0],
                   "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                   "--device", "conversation-calls-native-paging", "--conversation", conversations[0],
                   "--cache-file", "", "--smoke-save-dir", str(evidence.resolve())]
        try:
            result = subprocess.run(command, env=environment, capture_output=True, text=True,
                                    encoding="utf-8", errors="replace", timeout=90, check=False)
            (evidence / "desktop.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        except subprocess.TimeoutExpired as error:
            output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                             else value or "" for value in (error.stdout, error.stderr))
            (evidence / "desktop-timeout.log").write_text(output)
            raise
        assert not result.returncode, (result.stdout + result.stderr)[-3500:]
        assert len(corrupted) == 1 and len(pages) >= 4, pages
        assert not pages[0] and pages[1] and not pages[2] and pages[3], pages
        proof = json.loads((evidence / "conversation-calls-paging.json").read_text())
        assert proof["real_calls"] == 51 and proof["partial_snapshot_rejected"] and proof["retry_and_scroll"]
    restored = ServerApplication(db_file=str(storage))
    calls = [record for record in restored.state.conferences.values() if record.conversation_id in conversations]
    assert len(calls) == 51 and all(not record.ended for record in calls)
    print("[ok] actual51-call pagination, rejected partial snapshot, Retry, last-row scrolling and durable reload")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--paged", action="store_true")
    arguments = parser.parse_args()
    initialize = ThreadedControlPlaneServer.__init__
    servers: list[ThreadedControlPlaneServer] = []

    def capture_server(server, *args, **kwargs):
        initialize(server, *args, **kwargs)
        servers.append(server)

    with (tempfile.TemporaryDirectory(prefix="desktop-conversation-calls-") as folder,
          patch.object(ThreadedControlPlaneServer, "__init__", capture_server)):
        if arguments.paged:
            verify_paged(arguments.binary, arguments.qt_bin, arguments.evidence_dir,
                         Path(folder) / "service.sqlite3", arguments.theme)
        else:
            verify(arguments.binary, arguments.qt_bin, arguments.evidence_dir,
                   Path(folder) / "service.sqlite3", arguments.theme, servers)


if __name__ == "__main__":
    main()
