"""Actual desktop call cards and navigation over owned TCP/SQLite call results."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_call_messages import CONVERSATION, finish, invite
from scripts.call_history_transport_fixture import drop_first_call_history_reply
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType


ROOT = Path(__file__).resolve().parents[1]


def verify(binary: Path, evidence: Path, qt_bin: Path | None, expected_qt: str | None, theme: str) -> None:
    inputs = [
        ROOT / name for name in (
            "client/src/app_desktop/main.cpp", "client/src/app_desktop/bubble_list_view.cpp",
            "client/src/app_desktop/bubble_list_view.h", "client/src/app_desktop/tests/call_message_smoke.cpp",
            "client/src/app_desktop/tests/call_message_smoke.h", "client/src/chat/chat_store.cpp",
            "client/src/backend/backend_models.h", "client/src/transport/control_plane_client.cpp",
            "client/src/transport/call_message_codec.h", "client/cmake/DesktopApplication.cmake",
        )
    ]
    assert all(path.stat().st_mtime_ns <= binary.stat().st_mtime_ns for path in inputs), "Rebuild desktop call-message inputs"
    hashes = {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest() for path in inputs}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="desktop-call-messages-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        capture.mkdir()
        storage = {"db_file": str(folder / "service.sqlite3")}
        clock = [time.time()]
        app = ServerApplication(clock=lambda: clock[0], **storage)
        cards = []
        fixture = {"theme": theme}
        preferences = capture / "Telegram-like"
        preferences.mkdir()
        (preferences / "app_desktop_workflow_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
            encoding="utf-8",
        )
        group_ids, group_messages, attempts = [], [], []
        delete_batch = app.call_session_service.delete_history_batch

        def observed_delete(user_id, call_ids, for_everyone, *, request_id=""):
            assert user_id == "u_alice" and set(call_ids) == set(group_ids) and not for_everyone
            attempts.append(request_id)
            if len(attempts) == 1:
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned linked group failure")):
                    return delete_batch(user_id, call_ids, for_everyone, request_id=request_id)
            if len(attempts) == 3:
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("receipt replay must not save")):
                    return delete_batch(user_id, call_ids, for_everyone, request_id=request_id)
            assert len(attempts) == 2, "Unexpected linked deletion retry count"
            return delete_batch(user_id, call_ids, for_everyone, request_id=request_id)

        app.call_session_service.delete_history_batch = observed_delete
        initialize = ThreadedControlPlaneServer.__init__
        drops = []

        def owned_server(server, *args, **options):
            initialize(server, *args, **options)
            drops.append(drop_first_call_history_reply(server, removed_count=4))

        with (patch.object(ThreadedControlPlaneServer, "__init__", owned_server),
              local_server(app) as address, Peer(address) as alice, Peer(address) as bob):
            alice.login("alice")
            bob.login("bob")

            def seed(caller, callee, kind, outcome, title):
                identifier = invite(caller, callee, kind)
                if outcome == "ended":
                    assert callee.request(MessageType.CALL_ACCEPT_REQUEST, {"call_id": identifier})["type"] == "call_state"
                    clock[0] += 4
                    finish(caller, identifier)
                elif outcome == "declined":
                    assert callee.request(MessageType.CALL_DECLINE_REQUEST, {"call_id": identifier})["type"] == "call_state"
                elif outcome == "missed":
                    clock[0] += 46
                    app.expire_ringing_calls()
                else:
                    finish(caller, identifier)
                record = app.state.call_history[identifier]
                assert record.conversation_id == CONVERSATION and record.message_id
                cards.append({"call_id": identifier, "message_id": record.message_id, "title": title})
                return record

            record = seed(alice, bob, "video", "ended", "Outgoing video call")
            fixture["video_message_id"] = record.message_id
            clock[0] += 1
            record = seed(bob, alice, "audio", "ended", "Incoming call")
            fixture["incoming_message_id"] = record.message_id
            fixture["incoming_call_id"] = record.call_id
            clock[0] += 1
            seed(bob, alice, "video", "declined", "Declined video call")
            clock[0] += 1
            seed(alice, bob, "audio", "declined", "Outgoing call")
            clock[0] += 1
            seed(bob, alice, "video", "missed", "Missed video call")
            clock[0] += 1
            record = seed(alice, bob, "audio", "missed", "Canceled call")
            group_ids.append(record.call_id)
            group_messages.append(record.message_id)
            clock[0] += 1
            # Generate actual persisted records whose same-time opaque ID order
            # deliberately differs from the real message creation order.
            identifiers = [SimpleNamespace(hex=character * 32) for character in ("f", "e", "d")]
            with patch("server.server.services.call_session.uuid4", side_effect=identifiers):
                for _ in range(3):
                    record = seed(alice, bob, "video", "canceled", "Canceled video call")
                    group_ids.append(record.call_id)
                    group_messages.append(record.message_id)
            plain = alice.request(MessageType.MESSAGE_SEND, {
                "conversation_id": CONVERSATION, "text": "Outgoing video call",
            })
            fixture["plain_message_id"] = plain["payload"]["message_id"]
            reply = alice.request(MessageType.MESSAGE_SEND, {
                "conversation_id": CONVERSATION, "text": "Reply to the completed call",
                "reply_to_message_id": fixture["video_message_id"],
            })
            fixture["reply_message_id"] = reply["payload"]["message_id"]
            fixture["cards"] = cards
            fixture["group_message_ids"] = group_messages
            (capture / "fixture.json").write_text(json.dumps(fixture), encoding="utf-8")
            env = os.environ.copy()
            env["QT_QPA_PLATFORM"] = "offscreen"
            env["TELEGRAM_LIKE_THEME"] = theme
            if qt_bin is not None:
                env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
                env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
                env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
            command = [
                str(binary.resolve()), "--ui-call-message-smoke", "--host", address[0], "--port", str(address[1]),
                "--user", "alice", "--password", "alice_pw", "--device", "call-message-ui-" + theme,
                "--conversation", CONVERSATION, "--cache-file", "", "--smoke-save-dir", str(capture),
            ]
            try:
                result = subprocess.run(command, env=env, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, text=True, timeout=100)
            except subprocess.TimeoutExpired as failure:
                for picture in capture.glob("*.png"):
                    shutil.copy2(picture, evidence / picture.name)
                output = failure.stdout or ""
                if isinstance(output, bytes):
                    output = output.decode("utf-8", errors="replace")
                output = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", output)
                (evidence / "timeout-output.log").write_text(output, encoding="utf-8")
                print(output)
                raise AssertionError("Actual desktop call-message workflow timed out") from None
            for picture in capture.glob("*.png"):
                shutil.copy2(picture, evidence / picture.name)
            if result.returncode:
                print(re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", result.stdout))
            assert result.returncode == 0, "Actual desktop call-message workflow failed"
            assert "[ok] actual real call cards" in result.stdout
            assert len(attempts) == 3 and attempts[0] and len(set(attempts)) == 1
            assert drops and drops[0].is_set(), "Committed linked deletion acknowledgement was not dropped"
            versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", result.stdout)
            assert versions and versions[1] == versions[2], "Compiled/runtime Qt mismatch"
            if expected_qt is not None:
                assert versions[1] == expected_qt, "Unexpected Qt version"
            removed = fixture["incoming_message_id"]
            target = next(item for item in app.state.conversations[CONVERSATION].messages if item["message_id"] == removed)
            assert target["deleted"] and "call_action" not in target
            kept = {card["message_id"] for card in cards} - {removed}
            assert all(not item.get("deleted") for item in app.state.conversations[CONVERSATION].messages
                       if item["message_id"] in kept), "Shared deletion removed unrelated call messages"
        restored = ServerApplication(**storage)
        assert all(entry.call_id != fixture["incoming_call_id"]
                   for actor in ("u_alice", "u_bob")
                   for entry in restored.call_session_service.list_history(actor, "", 100).entries)
        assert all(entry.call_id not in group_ids
                   for entry in restored.call_session_service.list_history("u_alice", "", 100).entries)
        assert set(group_ids).issubset({entry.call_id for entry in
                                       restored.call_session_service.list_history("u_bob", "", 100).entries})
        assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
        assert hashes == {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest() for path in inputs}
        (evidence / "verification.json").write_text(json.dumps({
            "validation_type": "real-product-path; actual Qt controls with owned TCP/SQLite service",
            "binary_sha256": binary_hash, "source_sha256": hashes,
            "compiled_qt": versions[1], "runtime_qt": versions[2], "theme": theme,
            "settings_isolated": True, "preview_provider_used": False,
            "linked_calls_save_retry_and_lost_ack": True,
            "pixel_parity_accepted": False, "camera_hardware_accepted": False,
            "screenshots": {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in evidence.glob("*.png")},
        }, indent=2), encoding="utf-8")
    print("[ok] actual call-card geometry/menu, grouped message jump, kind-preserving redial and durable shared delete")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    if not args.binary.is_file():
        parser.error("--binary must be the built desktop application")
    with tempfile.TemporaryDirectory(prefix="desktop-call-message-evidence-") as temporary:
        verify(args.binary, args.evidence_dir or Path(temporary), args.qt_bin, args.expected_qt_version, args.theme)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
