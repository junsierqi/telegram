"""Verify real Saved group pages, isolated history and navigation in the desktop window."""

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
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts import validate_saved_message_groups as scenario
from scripts.validate_connection_resume import Peer
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType


def verify_desktop(args: argparse.Namespace, endpoint: tuple, manifest_file: Path,
                   evidence: Path, server: ThreadedControlPlaneServer) -> None:
    manifest = json.loads(manifest_file.read_text(encoding="utf-8"))
    notes = next(group for group in manifest["groups"] if group["kind"] == "notes")
    # Retain actual send receipts independently so the native model must page past 50.
    with Peer(endpoint) as carol:
        carol.login("carol")
        for index in range(55):
            time.sleep(0.21)  # Respect the real 5/s message_send token bucket.
            message = scenario.send(carol, manifest["conversation_id"], f"Saved notes page {index}")
            notes["message_ids"].append(message["message_id"])
    attempts = []
    failed_save = threading.Event()
    dropped = threading.Event()
    targets = notes["message_ids"][:2]
    app = server.app
    own = manifest["conversation_id"]
    originals = [(peer.conversation_id, message["message_id"], message.get("deleted", False), message.get("text", ""))
                 for peer in app.state.conversations.values() if peer.conversation_id != own
                 for message in peer.messages]
    if args.actions or args.forward:
        # Exercise the service's real bounded-history contract for the ordinary
        # timeline. Grouped history still independently pages its full subset.
        dispatch = app.dispatch

        def bounded_normal_history(message, **options):
            if (message.get("type") == MessageType.CONVERSATION_SYNC
                    and message.get("actor_user_id") == carol.actor
                    and message.get("correlation_id", "").startswith("rpc_")):
                payload = message.get("payload", {})
                limits = payload.get("history_limits", {})
                if own not in limits:
                    message = {**message, "payload": {**payload, "history_limits": {**limits, own: 50}}}
            return dispatch(message, **options)

        app.dispatch = bounded_normal_history
    if args.actions:
        source_group = next(group for group in manifest["groups"] if group["kind"] == "chat"
                            and group["can_open_source"] and len(group["message_ids"]) > 1)
        owned_messages = {message["message_id"]: message for message in app.state.conversations[own].messages}
        forward_target = next(identifier for identifier in source_group["message_ids"]
                              if not owned_messages[identifier].get("attachment_id"))
        manifest["actions"] = {"group_id": notes["group_id"], "targets": targets,
                               "forward_group_id": source_group["group_id"], "forward_target": forward_target,
                               "remote_target": notes["message_ids"][2]}
        delete = app.chat_service.delete_messages

        def observed_delete(**options):
            selected = set(options["message_ids"])
            if selected != set(targets) and selected != {forward_target}:
                return delete(**options)
            attempts.append({"ids": list(options["message_ids"]), "request_id": options["request_id"],
                             "conversation_id": options["conversation_id"], "for_everyone": options["for_everyone"]})
            if not failed_save.is_set():
                failed_save.set()
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned Saved batch write failure")):
                    return delete(**options)
            return delete(**options)

        app.chat_service.delete_messages = observed_delete
        original_handler = server.RequestHandlerClass

        class Stream:
            def __init__(self, stream):
                self.stream = stream

            def write(self, frame):
                envelope = json.loads(frame)
                body = envelope.get("payload", {})
                if (not dropped.is_set() and envelope.get("type") == "message_delete_batch_response"
                        and set(body.get("deleted_message_ids", [])) == set(targets)):
                    dropped.set()
                    return len(frame)
                return self.stream.write(frame)

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class Handler(original_handler):
            def setup(self):
                super().setup()
                self.wfile = Stream(self.wfile)

        server.RequestHandlerClass = Handler
    forward_attempts = []
    if args.forward:
        source_group = next(group for group in manifest["groups"] if group["kind"] == "chat"
                            and group["can_open_source"])
        hidden_group = next(group for group in manifest["groups"] if group["kind"] == "hidden_author")
        own_messages = {message["message_id"]: message for message in app.state.conversations[own].messages}
        deleted_target = notes["message_ids"][3]
        destination = source_group["source_conversation_id"]
        manifest["forward"] = {"group_id": notes["group_id"], "targets": targets,
                               "conversation_id": own, "destination": destination,
                               "other_group_id": hidden_group["group_id"],
                               "deleted_target": deleted_target, "deleted_text": own_messages[deleted_target]["text"]}
        old_destination_ids = {message["message_id"] for message in app.state.conversations[destination].messages}
        forward = app.chat_service.forward_message

        def observe_forward(**options):
            if options["source_conversation_id"] == own and options["actor_user_id"] == carol.actor:
                forward_attempts.append(dict(options))
            return forward(**options)

        app.chat_service.forward_message = observe_forward
    (evidence / "saved-groups-input.json").write_text(
        json.dumps(manifest, ensure_ascii=False), encoding="utf-8"
    )
    preferences = evidence / "Telegram-like"
    preferences.mkdir(exist_ok=False)
    (preferences / "app_desktop_workflow_test.ini").write_text(
        "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
        encoding="utf-8",
    )
    environment = dict(os.environ)
    environment["PATH"] = str(args.qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins/platforms")
    environment["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM"] = args.platform
    environment["QT_FORCE_STDERR_LOGGING"] = "1"
    environment["QT_SCALE_FACTOR"] = "1"
    environment.pop("QT_SCREEN_SCALE_FACTORS", None)
    command = [
        str(args.binary.resolve()), "--ui-saved-groups-smoke", "--host", str(endpoint[0]),
        "--port", str(endpoint[1]), "--user", "carol", "--password", "carol_pw",
        "--device", "saved-groups-desktop", "--conversation", manifest["conversation_id"],
        "--cache-file", "", "--smoke-save-dir", str(evidence),
    ]
    stopped = threading.Event()
    failures = []

    def send_live_note() -> None:
        try:
            ready = evidence / "saved-live-refresh-ready.txt"
            deadline = time.monotonic() + 120
            while not ready.exists() and not stopped.wait(0.025):
                if time.monotonic() >= deadline:
                    raise AssertionError("Actual desktop never requested the live Saved mutation")
            if stopped.is_set():
                return
            with Peer(endpoint) as writer:
                writer.login("carol")
                message = scenario.send(writer, manifest["conversation_id"], "Live note while browsing older Saved history")
            temporary = evidence / "saved-live-refresh-receipt.tmp"
            temporary.write_text(json.dumps(message), encoding="utf-8")
            temporary.replace(evidence / "saved-live-refresh-receipt.json")
            if args.actions:
                ready = evidence / "saved-actions-remote-ready.txt"
                while not ready.exists() and not stopped.wait(0.025):
                    if time.monotonic() >= deadline:
                        raise AssertionError("Actual desktop never requested the older remote deletion")
                if stopped.is_set():
                    return
                with Peer(endpoint) as writer:
                    writer.login("carol")
                    remote_target = manifest["actions"]["remote_target"]
                    scenario.expect(writer, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                        "conversation_id": own, "message_ids": [remote_target],
                        "for_everyone": True, "request_id": "5" * 32,
                    }, "message_delete_batch_response")
                temporary = evidence / "saved-actions-remote-receipt.tmp"
                temporary.write_text(json.dumps({"message_id": remote_target}), encoding="utf-8")
                temporary.replace(evidence / "saved-actions-remote-receipt.json")
            if args.forward:
                ready = evidence / "saved-forward-delete-ready.txt"
                while not ready.exists() and not stopped.wait(0.025):
                    if time.monotonic() >= deadline:
                        raise AssertionError("Desktop did not request the real deleted forward source")
                if stopped.is_set():
                    return
                with Peer(endpoint) as writer:
                    writer.login("carol")
                    scenario.expect(writer, MessageType.MESSAGE_DELETE_BATCH_REQUEST, {
                        "conversation_id": own, "message_ids": [deleted_target],
                        "for_everyone": True, "request_id": "6" * 32,
                    }, "message_delete_batch_response")
                temporary = evidence / "saved-forward-delete-receipt.tmp"
                temporary.write_text(json.dumps({"message_id": deleted_target}), encoding="utf-8")
                temporary.replace(evidence / "saved-forward-delete-receipt.json")
        except (AssertionError, OSError, ValueError) as error:
            failures.append(type(error).__name__ + ": " + str(error))

    writer_thread = threading.Thread(target=send_live_note, name="owned-saved-live-writer")
    writer_thread.start()
    try:
        result = subprocess.run(
            command, cwd=ROOT, env=environment, capture_output=True, text=True,
            encoding="utf-8", errors="replace", timeout=120, check=False,
        )
    except subprocess.TimeoutExpired as error:
        output = "".join(
            part.decode("utf-8", errors="replace") if isinstance(part, bytes) else part or ""
            for part in (error.stdout, error.stderr)
        )
        (evidence / "desktop-timeout.log").write_text(output, encoding="utf-8")
        raise
    finally:
        stopped.set()
        writer_thread.join(6)
        (evidence / "live-writer-errors.json").write_text(json.dumps(failures), encoding="utf-8")
        assert not writer_thread.is_alive(), "Owned Saved writer did not finish"
    (evidence / "desktop.log").write_text(result.stdout + result.stderr, encoding="utf-8")
    if args.actions:
        (evidence / "saved-actions-attempts.json").write_text(json.dumps({
            "attempts": attempts, "failed_save": failed_save.is_set(), "dropped_committed_reply": dropped.is_set(),
            "deleted_targets": [message["message_id"] for message in app.state.conversations[own].messages
                                if message["message_id"] in targets and message.get("deleted")],
            "ordinary_history_window": 50,
        }, indent=2) + "\n", encoding="utf-8")
    assert not failures, failures
    assert result.returncode == 0, (result.stdout + result.stderr)[-6000:]
    if args.actions:
        assert failed_save.is_set() and dropped.is_set(), "Saved durable failure/lost reply were not exercised"
        assert len(attempts) == 4 and all(set(attempt["ids"]) == set(targets)
                                       and attempt["conversation_id"] == own for attempt in attempts[:3]), attempts
        assert attempts[3]["ids"] == [forward_target] and attempts[3]["conversation_id"] == own
        assert len({attempt["request_id"] for attempt in attempts[:3]}) == 1
        assert attempts[3]["request_id"] != attempts[0]["request_id"]
        assert all(attempt["for_everyone"] for attempt in attempts)
        after = [(peer.conversation_id, message["message_id"], message.get("deleted", False), message.get("text", ""))
                 for peer in app.state.conversations.values() if peer.conversation_id != own
                 for message in peer.messages]
        assert after == originals, "Saved subset deletion changed original chats"
        storage = {"state_file" if args.storage == "json" else "db_file":
                   str(evidence / ("state.json" if args.storage == "json" else "state.sqlite3"))}
        restored = ServerApplication(**storage)
        deleted = {message["message_id"] for message in restored.state.conversations[own].messages
                   if message.get("deleted")}
        assert set(targets) | {forward_target} <= deleted, "Saved batch deletion was not durable"
        assert manifest["actions"]["remote_target"] in deleted
        proof = json.loads((evidence / "saved-actions-verification.json").read_text())
        assert proof["older_subset_absent_normal_store"] and proof["native_copy_cancel_delete"]
        (evidence / "saved-actions-service.json").write_text(json.dumps({
            "attempts": attempts, "failed_save": True, "dropped_committed_reply": True,
            "source_originals_unchanged": True, "durable_reload": True,
        }, indent=2) + "\n", encoding="utf-8")
    if args.forward:
        assert len(forward_attempts) == 3, forward_attempts
        assert [row["source_message_id"] for row in forward_attempts] == [*targets, deleted_target]
        assert all(row["source_conversation_id"] == own and row["target_conversation_id"] == destination
                   for row in forward_attempts)
        after_originals = {(peer.conversation_id, message["message_id"]):
                           (message.get("deleted", False), message.get("text", ""))
                           for peer in app.state.conversations.values() if peer.conversation_id != own
                           for message in peer.messages}
        assert all(after_originals[(peer, identifier)] == (removed, text)
                   for peer, identifier, removed, text in originals), "Forwarding changed original chat rows"
        storage = {"state_file" if args.storage == "json" else "db_file":
                   str(evidence / ("state.json" if args.storage == "json" else "state.sqlite3"))}
        restored = ServerApplication(**storage)
        delivered = [message for message in restored.state.conversations[destination].messages
                     if message["message_id"] not in old_destination_ids]
        assert len(delivered) == 3, delivered
        assert delivered[0]["text"] == "Saved recipient comment"
        assert [message.get("forwarded_from_message_id") for message in delivered[1:]] == targets
        assert all(message.get("forwarded_from_conversation_id") == own for message in delivered[1:])
        assert [message["text"] for message in delivered[1:]] == [own_messages[identifier]["text"] for identifier in targets]
        assert next(message for message in restored.state.conversations[own].messages
                    if message["message_id"] == deleted_target)["deleted"]
        assert all(json.loads((evidence / "saved-forward-verification.json").read_text()).values())
        (evidence / "saved-forward-service.json").write_text(json.dumps({
            "requests": forward_attempts, "durable_deliveries": 3, "deleted_source_not_delivered": True,
            "source_originals_unchanged": True, "durable_reload": True,
        }, indent=2) + "\n", encoding="utf-8")
    version = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", result.stdout + result.stderr)
    assert version and version.groups() == (args.expected_qt_version, args.expected_qt_version)
    assert "Actual native Saved groups list/bubbles/paging/back/source/sync isolation/context passed" in result.stdout
    frames = sorted(path.name for path in evidence.glob("*.png"))
    assert all(name in frames for name in (
        "saved-groups-info.png", "saved-group-hidden_author.png", "saved-group-live-range.png",
    ))
    (evidence / "native-verification.json").write_text(json.dumps({
        "binary_sha256": hashlib.sha256(args.binary.read_bytes()).hexdigest(),
        "theme": args.theme, "platform": args.platform, "storage": args.storage,
        "groups": len(manifest["groups"]), "notes_messages": len(notes["message_ids"]),
        "live_note_message_id": json.loads((evidence / "saved-live-refresh-receipt.json").read_text())["message_id"],
        "live_refresh_range_and_viewport": True,
        "frames": frames, "return_code": result.returncode,
        "boundary": "Actual Qt window and real Python TCP service; independently retained message IDs. Read/navigation only, remaining Saved actions are not accepted here.",
    }, indent=2) + "\n", encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--actions", action="store_true")
    parser.add_argument("--forward", action="store_true")
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--platform", choices=("windows", "offscreen"), default="windows")
    parser.add_argument("--storage", choices=("json", "sqlite"), default="sqlite")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    assert not (args.actions and args.forward), "Run independent Saved action scenarios separately"
    evidence = args.evidence_dir.resolve()
    assert not evidence.exists(), "Use fresh evidence; existing verification is preserved"
    option = "state_file" if args.storage == "json" else "db_file"
    filename = "state.json" if args.storage == "json" else "state.sqlite3"
    original = scenario.sdk_run
    initialize = ThreadedControlPlaneServer.__init__
    servers = []

    def capture_server(server, *values, **options):
        initialize(server, *values, **options)
        servers.append(server)

    def native_run(binary: Path, endpoint: tuple, manifest: Path, mode: str,
                   count: int, directory: Path) -> None:
        assert binary == args.binary and mode == "normal" and count == 1
        server = next(server for server in servers if server.server_address == endpoint)
        verify_desktop(args, endpoint, manifest, directory, server)

    scenario.sdk_run = native_run
    try:
        with patch.object(ThreadedControlPlaneServer, "__init__", capture_server):
            scenario.verify({option: str(evidence / filename)}, args.binary, evidence)
    finally:
        scenario.sdk_run = original
    print("Actual native Saved groups and durable service workflow passed", args.storage, args.theme)


if __name__ == "__main__":
    main()
