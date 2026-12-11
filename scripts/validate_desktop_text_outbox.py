"""Actual desktop Send/protected cache/executable restart/Retry acceptance.

Owned TCP server drops one committed ACK explicitly; all other traffic uses the
production desktop, shared SDK, service permissions and SQLite persistence.
"""
from __future__ import annotations

import argparse
import base64
from contextlib import contextmanager
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.call_transport_fixture import _drop_first_reply
from scripts.validate_message_send_idempotency import PROCESS_TEXT, matching
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer


SOURCES = (
    "client/src/chat/chat_store.h", "client/src/chat/chat_store.cpp",
    "client/src/app_desktop/main.cpp", "client/src/app_desktop/bubble_list_view.cpp",
    "client/src/app_desktop/tests/text_outbox_smoke.h",
    "client/src/app_desktop/tests/text_outbox_smoke.cpp", "client/cmake/DesktopApplication.cmake",
    "client/src/transport/control_plane_client.cpp", "scripts/validate_desktop_text_outbox.py",
    "client/src/accounts/account_session.h", "client/src/accounts/account_session.cpp",
    "client/src/app_desktop/accounts/account_cache.h", "client/src/app_desktop/accounts/account_cache.cpp",
    "client/src/backend/backend_models.h", "client/src/backend/chat_backend.h",
    "server/server/app.py", "server/server/protocol.py", "server/server/services/chat.py",
)


def serve(pipe, database: str, port: int, drop: bool, media: bool = False) -> None:
    try:
        app = ServerApplication(db_file=database)
        sends = []
        original = app.dispatch

        def dispatch(message, **options):
            payload = message.get("payload", {})
            if ((media and message.get("type") == "attachment_upload_init_once_request")
                    or (not media and message.get("type") in {"message_send", "message_send_formatted"}
                        and payload.get("text") == PROCESS_TEXT)):
                sends.append(payload.get("request_id"))
            return original(message, **options)

        app.dispatch = dispatch
        with ThreadedControlPlaneServer(("127.0.0.1", port), app) as server:
            dropped = _drop_first_reply(server, lambda frame: (
                frame.get("type") == "message_deliver"
                and not frame.get("correlation_id", "").startswith("push_")
                and frame.get("payload", {}).get("text") == PROCESS_TEXT
            ), "message_id") if drop else []
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            pipe.send(("ready", server.server_address[1], os.getpid()))
            try:
                assert pipe.recv() == "stop"
            finally:
                server.shutdown()
                worker.join(5)
                assert not worker.is_alive()
        pipe.send(("stopped", {"sends": sends, "dropped": dropped}))
    finally:
        pipe.close()


@contextmanager
def service(database: Path, port: int = 0, *, drop: bool = False, media: bool = False):
    context = multiprocessing.get_context("spawn")
    parent, child = context.Pipe()
    process = context.Process(target=serve, args=(child, str(database), port, drop, media))
    process.start()
    child.close()
    try:
        assert parent.poll(15), "Owned native service did not start"
        kind, actual_port, pid = parent.recv()
        assert kind == "ready" and pid == process.pid
        state = {"port": actual_port, "pid": pid}
        yield state
    finally:
        if process.is_alive():
            parent.send("stop")
        process.join(10)
        if process.is_alive():
            process.terminate()  # Only the child created by this owned fixture.
            process.join(5)
            raise AssertionError("Owned native service did not stop")
        assert process.exitcode == 0 and parent.poll(3)
        kind, result = parent.recv()
        assert kind == "stopped"
        state["result"] = result
        parent.close()


def verify(binary: Path, qt_bin: Path, evidence: Path, theme: str, expected_qt: str,
           media: bool = False, cases: set[str] | None = None, platform: str = "offscreen") -> dict:
    frozen = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    environment = os.environ.copy()
    environment.update(QT_QPA_PLATFORM=platform, QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    records = []
    evidence.mkdir(parents=True, exist_ok=True)
    for case, scheduled in (("ordinary", False), ("scheduled", True), ("offline", False),
                            ("cache-save-failure", False), ("corrupt-body", False), ("remove-outbox", False)):
        if case in {"corrupt-body", "remove-outbox"} and not media:
            continue
        if cases is not None and case not in cases:
            continue
        destination = evidence / case
        destination.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="owned-native-text-outbox-") as temporary:
            directory = Path(temporary).resolve()
            ui = directory / "ui"
            preferences = ui / "Telegram-like"
            preferences.mkdir(parents=True)
            (preferences / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
                encoding="utf-8",
            )
            database = directory / "service.sqlite"
            versions = []

            def launch(phase: str, port: int) -> dict:
                (ui / "text-outbox-input.json").write_text(
                    json.dumps({"phase": phase, "scheduled": scheduled, "case": case, "media": media}), encoding="utf-8")
                command = [str(binary), "--ui-text-outbox-smoke", "--host", "127.0.0.1", "--port", str(port),
                           "--user", "alice", "--password", "alice_pw", "--device", "owned-native-text-outbox",
                           "--cache-file", str(ui / "owned-chat-cache"), "--smoke-save-dir", str(ui)]
                with (destination / (phase + ".log")).open("w", encoding="utf-8") as output:
                    result = subprocess.run(command, cwd=ROOT, env=environment, stdout=output,
                                            stderr=subprocess.STDOUT, timeout=90)
                for path in ui.glob("text-outbox-*"):
                    if path.is_file():
                        shutil.copy2(path, destination / path.name)
                assert result.returncode == 0, f"Native {case}/{phase} failed; see {destination / (phase + '.log')}"
                log = (destination / (phase + ".log")).read_text(encoding="utf-8")
                version = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", log)
                assert version and version[1] == version[2] == expected_qt
                versions.append({"compiled": version[1], "runtime": version[2]})
                return json.loads((ui / ("text-outbox-" + phase + ".json")).read_text(encoding="utf-8"))

            committed_loss = case in {"ordinary", "scheduled", "corrupt-body"}
            with service(database, drop=committed_loss, media=media) as first:
                sent = launch("first", first["port"])
            key = sent["request_id"]
            durable = ServerApplication(db_file=str(database))
            previous_receipt = None
            if committed_loss:
                assert first["result"]["sends"] == [key] and len(first["result"]["dropped"]) == 1
                previous_receipt = durable.state.message_send_receipts[("u_alice", key)]
                assert first["result"]["dropped"] == [previous_receipt.message_id]
                assert len(matching(durable, PROCESS_TEXT)) == 1
            else:
                assert first["result"] == {"sends": [], "dropped": []}
                assert not matching(durable, PROCESS_TEXT) and not durable.state.message_send_receipts
            if case == "cache-save-failure":
                assert sent["cache_save_failed"] and sent["composer_kept"] and sent["existing_protected_cache_kept"]
                records.append({"case": case, "passed": True, "actual_send_control": True,
                                "no_send_rpc_or_server_effect": True, "composer_kept": True,
                                "existing_protected_cache_kept": True, "qt_versions": versions})
                print("[ok]", theme, case, "actual native send stopped before transport", flush=True)
                continue
            if case == "corrupt-body":
                bodies = list(ui.rglob("send-*.bin"))
                assert len(bodies) == 1
                body = bodies[0].resolve()
                assert body.is_relative_to(ui.resolve()) and body.is_file() and not body.is_symlink()
                sealed = body.read_bytes()
                assert sealed.startswith(b"TLCC") and b"Owned media draft policy bytes" not in sealed
                shutil.copy2(body, destination / "original-body.protected")
                body.write_bytes(sealed[:-1] + bytes([sealed[-1] ^ 1]))
            with service(database, first["port"], media=media) as restored:
                recovered = launch("restore", restored["port"])
            assert first["pid"] != restored["pid"] and sent["client_pid"] != recovered["client_pid"]
            if case == "remove-outbox":
                assert recovered["local_operation_removed"] and recovered["request_id"] == key
                assert restored["result"] == {"sends": [], "dropped": []}
                final = ServerApplication(db_file=str(database))
                assert not matching(final, PROCESS_TEXT) and not final.state.message_send_receipts
                assert not final.state.attachments
                records.append({"case": case, "passed": True, "actual_local_removal_action": True,
                                "prepared_body_retired": True, "no_service_effect": True, "qt_versions": versions})
                continue
            if case == "corrupt-body":
                assert recovered["body_read_refused"] and recovered["request_id"] == key
                assert restored["result"] == {"sends": [], "dropped": []}
                final = ServerApplication(db_file=str(database))
                assert final.state.message_send_receipts[("u_alice", key)] == previous_receipt
                assert len(matching(final, PROCESS_TEXT)) == 1 and len(final.state.attachments) == 1
                records.append({"case": case, "passed": True, "actual_retry_action": True,
                                "corrupt_sealed_body_refused_before_upload": True,
                                "original_key_retained": True, "no_additional_service_effect": True,
                                "qt_versions": versions})
                continue
            assert restored["result"]["sends"] == [key], "Repeated native Retry click produced another RPC"
            final = ServerApplication(db_file=str(database))
            messages = matching(final, PROCESS_TEXT)
            receipt = final.state.message_send_receipts[("u_alice", key)]
            assert len(messages) == 1 and messages[0]["message_id"] == receipt.message_id == recovered["message_id"]
            if previous_receipt is not None:
                assert receipt == previous_receipt
            assert recovered["request_id"] == key and recovered["one_local_message"]
            assert sent["protected_cache_verified"] and recovered["protected_cache_verified"]
            if media:
                attachment = final.state.attachments[messages[0]["attachment_id"]]
                assert attachment.filename == "draft-policy.txt" and attachment.mime_type == "text/plain"
                fetched = final.chat_service.fetch_attachment(attachment_id=attachment.attachment_id,
                                                              requester_user_id="u_alice")
                assert base64.b64decode(fetched.content_b64, validate=True) == b"Owned media draft policy bytes"
                assert len(final.state.attachments) == 1
            records.append({
                "case": case, "passed": True, "actual_send_control": sent["actual_send_control"],
                "actual_retry_action": recovered["actual_retry_action"], "qt_versions": versions,
                "client_pids": [sent["client_pid"], recovered["client_pid"]],
                "service_pids": [first["pid"], restored["pid"]],
                "committed_ack_dropped": committed_loss,
                "one_durable_and_local_message": True, "original_key_and_schedule_preserved": True,
                "double_click_did_not_repeat_rpc": True, "protected_cache_verified": True,
            })
            print("[ok]", theme, case, "actual native send/cache/process/retry", flush=True)
    assert frozen == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
    return {"passed": True, "cases": records, "source_sha256": frozen, "executable_sha256": binary_hash,
            "validation_type": "real-product-path native Qt/SDK/TCP/SQLite/cache/processes",
            "fixture_only": "Committed ACK drop, explicit SDK disconnection, owned cache replacement denial and process paths",
            "physical_flash_accepted": False, "whole_ui_alignment_accepted": False}


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--media", action="store_true")
    parser.add_argument("--case", action="append", choices=(
        "ordinary", "scheduled", "offline", "cache-save-failure", "corrupt-body", "remove-outbox",
    ))
    parser.add_argument("--platform", choices=("offscreen", "windows"), default="offscreen")
    args = parser.parse_args()
    report = verify(args.binary.resolve(), args.qt_bin.resolve(), args.evidence_dir, args.theme,
                    args.expected_qt_version, media=args.media,
                    cases=set(args.case) if args.case else None, platform=args.platform)
    (args.evidence_dir / "verification.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
