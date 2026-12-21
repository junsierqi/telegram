"""Actual native album controls, protected recovery and owned durable service.

Generated photos, committed reply loss, explicit disconnect and owned snapshot
replacement denial are fixtures. Production UI/Core/SDK/permissions/SQLite and
fresh client/service processes execute every accepted send and retry.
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
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, drop_first_reply
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType

PEER = "conv_alice_bob"
SOURCES = (
    "client/src/accounts/account_session.h", "client/src/accounts/account_session.cpp",
    "client/src/accounts/account_session_test.cpp", "client/src/app_desktop/main.cpp",
    "client/src/app_desktop/bubble_list_view.cpp",
    "client/src/app_desktop/tests/photo_album_outbox_smoke.h",
    "client/src/app_desktop/tests/photo_album_outbox_smoke.cpp", "client/cmake/DesktopApplication.cmake",
    "scripts/validate_desktop_photo_album_outbox.py", "client/src/chat/chat_store.h",
    "client/src/chat/chat_store.cpp", "client/src/app_desktop/accounts/account_cache.h",
    "client/src/app_desktop/accounts/account_cache.cpp", "client/src/backend/backend_models.h",
    "client/src/backend/chat_backend.h", "client/src/transport/control_plane_client.cpp",
    "server/server/app.py", "server/server/protocol.py", "server/server/services/chat.py",
)


def serve(pipe, database: str, port: int, drop: bool, clock_offset: float = 0,
          old_schedule_capability: bool = False) -> None:
    try:
        clock = lambda: time.time() + clock_offset
        app = ServerApplication(db_file=database, clock=clock)
        app.chat_service._now_ms = lambda: int(clock() * 1000)
        if clock_offset:
            app.maintain()
        original = app.dispatch
        observations = {"init_keys": [], "replays": [], "scalar_init": 0}

        def dispatch(message: dict, **options) -> dict:
            kind = message.get("type")
            if kind == "photo_album_upload_init_request":
                observations["init_keys"].append(message.get("payload", {}).get("request_id"))
            elif kind == "attachment_upload_init_once_request":
                observations["scalar_init"] += 1
            response = original(message, **options)
            if old_schedule_capability and response.get("type") == "account_features_response":
                response["payload"].pop("photo_album_send_schedule_supported", None)
            if response.get("type") == "photo_album_send_response":
                observations["replays"].append(response["payload"]["replayed"])
            return response

        app.dispatch = dispatch
        with ThreadedControlPlaneServer(("127.0.0.1", port), app) as server:
            dropped = drop_first_reply(server, lambda frame: (
                frame.get("type") == "photo_album_send_response"
                and not frame.get("correlation_id", "").startswith("push_")
            ), "request_id") if drop else []
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            pipe.send(("ready", server.server_address[1], os.getpid()))
            try:
                assert pipe.recv() == "stop"
            finally:
                server.shutdown()
                worker.join(5)
                assert not worker.is_alive()
        pipe.send(("stopped", {**observations, "dropped": dropped}))
    finally:
        pipe.close()


@contextmanager
def service(database: Path, port: int = 0, *, drop: bool = False, clock_offset: float = 0,
            old_schedule_capability: bool = False):
    context = multiprocessing.get_context("spawn")
    parent, child = context.Pipe()
    process = context.Process(target=serve,
        args=(child, str(database), port, drop, clock_offset, old_schedule_capability))
    process.start()
    child.close()
    try:
        assert parent.poll(15), "Owned native album service did not start"
        kind, actual_port, pid = parent.recv()
        assert kind == "ready" and pid == process.pid
        state = {"port": actual_port, "pid": pid}
        yield state
    finally:
        if process.is_alive():
            parent.send("stop")
        process.join(10)
        if process.is_alive():
            process.terminate()  # Only this fixture's own newly spawned child.
            process.join(5)
            raise AssertionError("Owned album service did not stop")
        assert process.exitcode == 0 and parent.poll(3)
        kind, result = parent.recv()
        assert kind == "stopped"
        state["result"] = result
        parent.close()


def verify(args: argparse.Namespace) -> dict:
    binary = args.binary.resolve()
    qt_bin = args.qt_bin.resolve()
    evidence = args.evidence_dir.resolve()
    assert binary.is_file() and qt_bin.is_dir()
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    frozen = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    evidence.mkdir(parents=True, exist_ok=False)
    environment = os.environ.copy()
    environment.update(QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    records = []
    cases = [("ordinary", 2), ("ordinary", 10), ("stash", 2), ("stash", 10),
             ("offline", 2), ("cache-save-failure", 2), ("corrupt-body", 2), ("remove-outbox", 2)]
    for case, count in cases:
        if (args.case and case not in args.case) or (args.count and count not in args.count):
            continue
        destination = evidence / f"{case}-{count}"
        destination.mkdir()
        with tempfile.TemporaryDirectory(prefix="owned-native-album-outbox-") as temporary:
            directory = Path(temporary).resolve()
            ui = directory / "ui"
            preferences = ui / "Telegram-like"
            preferences.mkdir(parents=True)
            (preferences / "app_desktop_workflow_test.ini").write_text(
                "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic") + "\n",
                encoding="utf-8",
            )
            database = directory / "service.sqlite"
            versions = []

            def launch(phase: str, port: int) -> dict:
                (ui / "photo-album-input.json").write_text(json.dumps({
                    "phase": phase, "case": case, "count": count,
                }), encoding="utf-8")
                command = [str(binary), "--ui-photo-album-outbox-smoke", "--host", "127.0.0.1",
                           "--port", str(port), "--user", "alice", "--password", "alice_pw",
                           "--device", "owned-native-photo-album", "--cache-file", str(ui / "owned-album-cache"),
                           "--smoke-save-dir", str(ui)]
                with (destination / f"{phase}.log").open("w", encoding="utf-8") as output:
                    result = subprocess.run(command, cwd=ROOT, env=environment, stdout=output,
                                            stderr=subprocess.STDOUT, timeout=90)
                for path in ui.glob("photo-album-*"):
                    if path.is_file():
                        shutil.copy2(path, destination / path.name)
                assert result.returncode == 0, f"Native album {case}/{phase} failed; see {destination}"
                log = (destination / f"{phase}.log").read_text(encoding="utf-8")
                version = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", log)
                assert version and version[1] == version[2] == args.expected_qt_version
                versions.append({"compile": version[1], "runtime": version[2]})
                return json.loads((ui / f"photo-album-{phase}.json").read_text(encoding="utf-8"))

            lost_reply = case in {"ordinary", "stash", "corrupt-body"}
            with service(database, drop=lost_reply) as first:
                sent = launch("first", first["port"])
            first_observation = first["result"]
            assert first_observation["scalar_init"] == 0
            if case == "cache-save-failure":
                assert first_observation == {"init_keys": [], "replays": [], "scalar_init": 0, "dropped": []}
                assert sent["cache_save_failed"] and sent["prepared_sheet_kept"] and sent["existing_protected_cache_kept"]
                records.append({"case": case, "count": count, "passed": True, "no_send_rpc": True,
                                "prepared_sheet_and_snapshot_kept": True, "qt_versions": versions})
                (evidence / "completed.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
                print("[ok]", args.theme, case, count, "native admission refused before transport", flush=True)
                continue
            key = sent["request_id"]
            assert sent["member_count"] == count and sent["protected_cache_verified"] and sent["original_sources_removed"]
            assert sent["pending_original_previews_verified"]
            before = ServerApplication(db_file=str(database))
            receipt = before.state.message_send_receipts.get(("u_alice", key))
            if lost_reply:
                assert receipt and len(receipt.message_ids) == count
                assert first_observation == {"init_keys": [key], "replays": [False], "scalar_init": 0, "dropped": [key]}
            else:
                assert receipt is None and first_observation == {
                    "init_keys": [], "replays": [], "scalar_init": 0, "dropped": [],
                }
            with service(database, port=first["port"]) as restored:
                recovered = launch("restore", restored["port"])
                if case not in {"corrupt-body", "remove-outbox"}:
                    with Peer(("127.0.0.1", restored["port"])) as bob:
                        bob.login("bob")
                        synced = bob.request(MessageType.CONVERSATION_SYNC, {"conversation_ids": [PEER]})
                        assert synced["type"] == "conversation_sync", synced
                        room = next(item for item in synced["payload"]["conversations"] if item["conversation_id"] == PEER)
                        identifiers = recovered["message_ids"]
                        members = [item for item in room["messages"] if item["message_id"] in identifiers]
                        assert [item["message_id"] for item in members] == identifiers and len(members) == count
                        assert len({item["grouped_id"] for item in members}) == 1
                        for index, member in enumerate(members):
                            assert member["silent"] and member["reply_to_message_id"] == "msg_1"
                            expected = "Album caption retained" if index + 1 == count else (
                                "First album caption" if index == 0 else f"Photo {index}")
                            assert member["text"] == expected
                            if index in {0, count - 1}:
                                assert member["formatting"]["spans"] == [{"offset": 0, "length": 5, "tags": "**"}]
                            fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                                  {"attachment_id": member["attachment_id"]})
                            assert fetched["type"] == "attachment_fetch_response", fetched
                            body = base64.b64decode(fetched["payload"]["content_b64"], validate=True)
                            assert hashlib.sha256(body).hexdigest() == sent["body_sha256"][index]
            assert first["pid"] != restored["pid"] and sent["client_pid"] != recovered["client_pid"]
            assert recovered["request_id"] == key and restored["result"]["scalar_init"] == 0
            after = ServerApplication(db_file=str(database))
            current_receipt = after.state.message_send_receipts.get(("u_alice", key))
            if case in {"corrupt-body", "remove-outbox"}:
                assert restored["result"] == {"init_keys": [], "replays": [], "scalar_init": 0, "dropped": []}
                assert current_receipt == receipt
                if case == "corrupt-body":
                    assert recovered["body_read_refused"]
                else:
                    assert recovered["local_operation_removed"]
                    assert recovered["restored_pending_previews_verified"]
            else:
                assert restored["result"] == {"init_keys": [key], "replays": [lost_reply], "scalar_init": 0, "dropped": []}
                assert current_receipt and list(current_receipt.message_ids) == recovered["message_ids"]
                assert len(set(recovered["message_ids"])) == count and recovered["actual_retry_action"]
                assert recovered["restored_pending_previews_verified"] and recovered["canonical_previews_verified"]
                if receipt:
                    assert current_receipt == receipt
                rows = [item for item in after.state.conversations[PEER].messages
                        if item.get("message_id") in current_receipt.message_ids and not item.get("deleted")]
                assert [item["message_id"] for item in rows] == recovered["message_ids"]
            assert len(after.state.message_send_receipts) == (0 if case == "remove-outbox" else 1)
            records.append({"case": case, "count": count, "passed": True, "request_id": key,
                            "committed_reply_dropped": lost_reply, "protected_original_bytes": True,
                            "same_operation_retry": case not in {"corrupt-body", "remove-outbox"},
                            "client_pids": [sent["client_pid"], recovered["client_pid"]],
                            "service_pids": [first["pid"], restored["pid"]], "qt_versions": versions})
            (evidence / "completed.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
            print("[ok]", args.theme, case, count, "actual native/protected cache/GUI and service restart", flush=True)
    assert records
    assert frozen == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
    return {"passed": True, "cases": records, "source_sha256": frozen, "binary_sha256": binary_hash,
            "validation_type": "real-product-path native Qt/Core/SDK/TCP/SQLite/protected cache/processes",
            "fixtures": "Generated PNGs, committed reply loss, explicit disconnect, owned snapshot denial/corruption",
            "whole_stage_accepted": False, "other_platforms_accepted": False, "os_key_store_accepted": False}


def verify_scheduled(args: argparse.Namespace) -> dict:
    binary = args.binary.resolve()
    qt_bin = args.qt_bin.resolve()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    frozen = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    environment = os.environ.copy()
    environment.update(QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1", PYTHONIOENCODING="utf-8")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    records = []
    cases = (("ordinary", 2, False, ""), ("ordinary", 10, True, ""),
             ("stash", 2, True, ""), ("stash", 10, False, ""),
             ("retry", 2, True, ""), ("ordinary", 2, False, "cancel"),
             ("ordinary", 2, False, "old-capability"))
    for case, count, silent, control in cases:
        label = f"{case}-{count}-{control or 'send'}"
        destination = evidence / label
        destination.mkdir()
        with tempfile.TemporaryDirectory(prefix="owned-native-scheduled-album-") as temporary:
            directory = Path(temporary).resolve()
            ui = directory / "ui"
            preferences = ui / "Telegram-like"
            preferences.mkdir(parents=True)
            (preferences / "app_desktop_workflow_test.ini").write_bytes((
                "[appearance]\ntheme_name=" + ("Tinted" if args.theme == "dark" else "Classic")
                + "\n").encode("utf-8"))
            database = directory / "service.sqlite"
            due = ((int(time.time() * 1000) + 179999) // 60000) * 60000

            def launch(phase: str, port: int) -> dict:
                config = {"phase": phase, "case": case, "count": count, "scheduled_at_ms": due,
                          "silent": silent, "schedule_control": control, "lost_reply": case == "retry"}
                (ui / "photo-album-input.json").write_bytes(json.dumps(config).encode("utf-8"))
                command = [str(binary), "--ui-photo-album-outbox-smoke", "--host", "127.0.0.1",
                           "--port", str(port), "--user", "alice", "--password", "alice_pw",
                           "--device", "owned-native-scheduled-album", "--cache-file", str(ui / "owned-cache"),
                           "--smoke-save-dir", str(ui)]
                with (destination / (phase + ".log")).open("w", encoding="utf-8") as log:
                    result = subprocess.run(command, cwd=ROOT, env=environment, stdout=log,
                                            stderr=subprocess.STDOUT, timeout=90)
                for path in ui.glob("photo-album-*"):
                    if path.is_file():
                        shutil.copy2(path, destination / path.name)
                assert result.returncode == 0, (label, phase, result.returncode, str(destination))
                log = (destination / (phase + ".log")).read_text(encoding="utf-8")
                version = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", log)
                assert version and version[1] == version[2] == args.expected_qt_version
                return json.loads((ui / f"photo-album-{phase}.json").read_text(encoding="utf-8"))

            with service(database, drop=case == "retry",
                         old_schedule_capability=control == "old-capability") as first:
                sent = launch("first", first["port"])
                with Peer(("127.0.0.1", first["port"])) as bob:
                    bob.login("bob")
                    response = bob.request(MessageType.CONVERSATION_SYNC,
                        {"conversation_ids": [PEER], "history_limits": {PEER: 100}})
                    assert response["type"] == "conversation_sync", response
                    assert not any(row.get("filename", "").startswith("album-source-")
                        for row in response["payload"]["conversations"][0]["messages"])
            assert first["result"]["scalar_init"] == 0
            if control:
                assert sent["refused"] and not first["result"]["init_keys"]
                assert not ServerApplication(db_file=str(database)).state.message_send_receipts
            else:
                original = json.loads((destination / "photo-album-original.json").read_text())
                key = original["request_id"]
                assert original["scheduled_at_ms"] == due and original["newer_composer_kept"]
                state = ServerApplication(db_file=str(database)).state
                receipt = state.message_send_receipts[("u_alice", key)]
                assert list(receipt.message_ids) == sent["message_ids"]
                members = [row for row in state.conversations[PEER].messages
                           if row["message_id"] in receipt.message_ids]
                assert len(members) == count and len({row["grouped_id"] for row in members}) == 1
                assert all(row["scheduled"] and row["scheduled_at_ms"] == due
                           and row.get("silent", False) is silent for row in members)
                for index, row in enumerate(members):
                    expected = "Album caption retained" if index + 1 == count else (
                        "First album caption" if index == 0 else "Photo " + str(index))
                    assert row["text"] == expected and row["reply_to_message_id"] == "msg_1"
                    if index == 0 or index + 1 == count:
                        assert row["formatting"]["spans"] == [{"offset": 0, "length": 5, "tags": "**"}]
                assert first["result"]["init_keys"] == [key] * (2 if case == "retry" else 1)
                assert first["result"]["replays"] == ([False, True] if case == "retry" else [False])
                with service(database, port=first["port"], clock_offset=240) as second:
                    delivered = launch("due", second["port"])
                    assert delivered["message_ids"] == sent["message_ids"]
                    with Peer(("127.0.0.1", second["port"])) as bob:
                        bob.login("bob")
                        for index, member in enumerate(members):
                            fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                {"attachment_id": member["attachment_id"]})
                            assert fetched["type"] == "attachment_fetch_response", fetched
                            body = base64.b64decode(fetched["payload"]["content_b64"], validate=True)
                            assert hashlib.sha256(body).hexdigest() == original["body_sha256"][index]
                assert first["pid"] != second["pid"]
                assert delivered["client_pid"] != sent["client_pid"]
            records.append({"case": label, "count": count, "silent": silent, "passed": True,
                            "scheduled_at_ms": due, "fixture": "Captured Stash options and due service clock offset"})
            (evidence / "completed.json").write_bytes(json.dumps(records, indent=2).encode("utf-8"))
            print("[ok] scheduled native uploaded album", label, flush=True)
    assert frozen == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    assert hashlib.sha256(binary.read_bytes()).hexdigest() == binary_hash
    return {"passed": True, "cases": records, "binary_sha256": binary_hash,
            "source_sha256": frozen, "whole_stages_accepted": False,
            "boundary": "Actual date/quiet/Retry/native queue and due with durable service restart; owned PNGs, captured Stash and due clock are fixtures."}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--case", action="append", choices=(
        "ordinary", "stash", "offline", "cache-save-failure", "corrupt-body", "remove-outbox"))
    parser.add_argument("--count", action="append", type=int, choices=(2, 10))
    parser.add_argument("--platform", choices=("offscreen", "windows"), default="offscreen")
    parser.add_argument("--scheduled", action="store_true")
    args = parser.parse_args()
    report = verify_scheduled(args) if args.scheduled else verify(args)
    (args.evidence_dir / "verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
