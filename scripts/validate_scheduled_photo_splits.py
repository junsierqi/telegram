"""Verify native scheduled 11/12/20-photo compositions over owned SQLite services.

PNG inputs, captured Stash options, clock offsets, disconnect and dropped replies
are fixtures. Native controls, protected originals, TCP and durable receipts are real.
"""
from __future__ import annotations

import argparse
from copy import deepcopy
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

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_attachment_send_once import complete as complete_single, prepare as prepare_single
from scripts.validate_chat_photo_albums import PHOTOS, send
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_desktop_photo_album_outbox import SOURCES, service
from scripts.validate_scheduled_photo_album_forward import expect, history, photo_bytes, queue
from server.server.app import ServerApplication
from server.server.protocol import MessageType

TARGET = "conv_alice_bob"
INPUTS = tuple(dict.fromkeys((*SOURCES, "scripts/validate_scheduled_photo_splits.py",
                             "client/src/chat/photo_album_outbox_test.cpp",
                             "docs/architecture/desktop-ui-delivery-plan.md")))


def api_checks(records: list[dict]) -> None:
    for backend in ("json", "sqlite"):
        for count in (11, 12, 20):
            with tempfile.TemporaryDirectory(prefix="owned-scheduled-split-api-") as temporary:
                folder = Path(temporary)
                storage = {"state_file" if backend == "json" else "db_file": str(folder / "state"),
                           "attachment_dir": str(folder / "blobs")}
                offset = [0.0]
                clock = lambda: time.time() + offset[0]
                due = int(clock() * 1000) + 120000
                app = ServerApplication(clock=clock, **storage)
                app.chat_service._now_ms = lambda: int(clock() * 1000)
                originals = []
                with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    before = deepcopy(history(bob))
                    for start in range(0, count, 10):
                        size = min(10, count - start)
                        key = f"scheduled.split.{count}.{start}"
                        photos = [PHOTOS[index % 2] for index in range(start, start + size)]
                        options = {"scheduled_at_ms": due, "silent": True,
                                   "reply_to_message_id": "msg_1", "clear_draft": False}
                        if size == 1:
                            upload = prepare_single(alice, key, contents=photos[0][1],
                                filename=photos[0][0], mime_type="image/png", options=options)
                            result = complete_single(alice, upload, key, caption=photos[0][2])
                            assert result["type"] == "message_deliver", result
                            rows = [result["payload"]]
                        else:
                            result = send(alice, key, photos, options=options)
                            rows = result["messages"]
                            replay = send(alice, key, photos, options=options)
                            assert replay["replayed"] and replay["message_ids"] == result["message_ids"]
                        assert len(rows) == size
                        for row, photo in zip(rows, photos):
                            assert row["scheduled"] and row["scheduled_at_ms"] == due
                            assert row["silent"] and row["reply_to_message_id"] == "msg_1"
                            assert row["text"] == photo[2] and photo_bytes(alice, row) == photo[1]
                            expect(bob, MessageType.ATTACHMENT_FETCH_REQUEST,
                                   {"attachment_id": row["attachment_id"]}, "error")
                            originals.append((row, photo[1]))
                        assert not queue(bob) and history(bob) == before
                    ids = {row["message_id"] for row, _ in originals}
                    assert len(ids) == count
                    assert {row["message_id"] for row in queue(alice)} == ids
                    receipts = deepcopy(app.state.message_send_receipts)
                    assert len(receipts) == 2
                restored = ServerApplication(clock=clock, **storage)
                restored.chat_service._now_ms = lambda: int(clock() * 1000)
                with local_server(restored) as address, Peer(address) as alice, Peer(address) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    assert {row["message_id"] for row in queue(alice)} == ids
                    assert history(bob) == before
                    offset[0] = 180
                    restored.maintain()
                    assert not queue(alice)
                    visible = [row for row in history(bob) if row["message_id"] in ids]
                    assert len(visible) == count
                    by_id = {row["message_id"]: content for row, content in originals}
                    for row in visible:
                        assert not row["scheduled"] and not row["scheduled_at_ms"]
                        assert photo_bytes(bob, row) == by_id[row["message_id"]]
                    assert restored.state.message_send_receipts == receipts
                records.append({"case": "api-composition-restart-due", "backend": backend,
                                "count": count, "partition": [10, count - 10], "passed": True})
                print("[ok] scheduled split API", backend, count, flush=True)


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify(args: argparse.Namespace, records: list[dict]) -> dict:
    binary = args.binary.resolve()
    qt_bin = args.qt_bin.resolve()
    evidence = args.evidence_dir.resolve()
    assert binary.is_file() and qt_bin.is_dir()
    frozen = {name: digest(ROOT / name) for name in INPUTS}
    binary_hash = digest(binary)
    environment = os.environ.copy()
    environment.update(QT_QPA_PLATFORM=args.platform, QT_SCALE_FACTOR="1",
                       PYTHONIOENCODING="utf-8")
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    cases = [(case, count) for case in ("ordinary", "stash", "lost-first", "offline")
             for count in (11, 12, 20)]
    cases.extend((case, 20) for case in ("cache", "cancel", "old-cap"))
    selected = [(case, count) for case, count in cases
                if (not args.case or case in args.case)
                and (not args.count or count in args.count)]
    assert selected, "No scheduled split cases selected"
    for case, count in selected:
        label = f"{case}-{count}"
        destination = evidence / label
        destination.mkdir()
        silent = (count == 12) != (case == "stash")
        with tempfile.TemporaryDirectory(prefix="owned-scheduled-photo-split-") as temporary:
            directory = Path(temporary).resolve()
            ui = directory / "ui"
            preferences = ui / "Telegram-like"
            preferences.mkdir(parents=True)
            (preferences / "app_desktop_workflow_test.ini").write_bytes((
                "[appearance]\ntheme_name="
                + ("Tinted" if args.theme == "dark" else "Classic") + "\n").encode("utf-8"))
            database = directory / "service.sqlite"
            due = ((int(time.time() * 1000) + 179999) // 60000) * 60000
            client_pids = []
            service_pids = []

            def launch(phase: str, port: int) -> dict:
                config = {"phase": phase, "case": case, "count": count,
                          "scheduled_at_ms": due, "silent": silent,
                          "schedule_control": {"cancel": "cancel",
                                               "old-cap": "old-capability"}.get(case, "")}
                (ui / "photo-album-input.json").write_bytes(json.dumps(config).encode("utf-8"))
                command = [str(binary), "--ui-photo-album-outbox-smoke", "--host", "127.0.0.1",
                           "--port", str(port), "--user", "alice", "--password", "alice_pw",
                           "--device", "owned-scheduled-photo-split", "--cache-file",
                           str(ui / "owned-cache"), "--smoke-save-dir", str(ui)]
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
                result = json.loads((ui / f"photo-album-{phase}.json").read_text("utf-8"))
                if "client_pid" in result:
                    client_pids.append(result["client_pid"])
                return result

            def check_private(port: int) -> None:
                with Peer(("127.0.0.1", port)) as bob:
                    bob.login("bob")
                    assert not queue(bob)
                    assert not any(row.get("filename", "").startswith("album-source-")
                                   for row in history(bob))

            def sender_queue(port: int) -> list[dict]:
                with Peer(("127.0.0.1", port)) as alice:
                    alice.login("alice")
                    return queue(alice)

            with service(database, drop=case == "lost-first",
                         old_schedule_capability=case == "old-cap") as first:
                service_pids.append(first["pid"])
                sent = launch("first", first["port"])
                check_private(first["port"])
                queued = sender_queue(first["port"])
            (destination / "first-service.json").write_bytes(
                json.dumps(first, indent=2).encode("utf-8"))
            if case in {"cache", "cancel", "old-cap"}:
                assert sent["refused"]
                assert not first["result"]["init_keys"] and not first["result"]["scalar_init"]
                assert not ServerApplication(db_file=str(database)).state.message_send_receipts
            else:
                original = json.loads((destination / "photo-album-split-original.json").read_text("utf-8"))
                originals = original["members"]
                by_name = {member["filename"]: member for member in originals}
                keys = list(dict.fromkeys(member["request_id"] for member in originals))
                assert len(originals) == len(by_name) == count and len(keys) == 2
                assert [member["filename"] for member in originals] == [
                    f"album-source-{index}.png" for index in range(count)]
                assert [member["request_id"] for member in originals] == (
                    [keys[0]] * 10 + [keys[1]] * (count - 10))
                assert original["scheduled_at_ms"] == due
                if case in {"lost-first", "offline"}:
                    assert sent["remaining_count"] == (count if case == "offline" else 10)
                    initial = ServerApplication(db_file=str(database)).state.message_send_receipts
                    assert len(initial) == (0 if case == "offline" else 2)
                    with service(database, port=first["port"]) as recovery:
                        service_pids.append(recovery["pid"])
                        sent = launch("recover", recovery["port"])
                        check_private(recovery["port"])
                        queued = sender_queue(recovery["port"])
                    (destination / "recovery-service.json").write_bytes(
                        json.dumps(recovery, indent=2).encode("utf-8"))
                    assert recovery["result"]["replays"] == (
                        [True] if case == "lost-first" else [False] * (1 if count == 11 else 2))
                    assert recovery["result"]["scalar_init"] == int(case == "offline" and count == 11)
                state = ServerApplication(db_file=str(database)).state
                receipts = state.message_send_receipts
                assert set(receipts) == {("u_alice", key) for key in keys}
                ordered_ids = [identifier for key in keys
                               for identifier in (receipts[("u_alice", key)].message_ids
                                                  or [receipts[("u_alice", key)].message_id])]
                identifiers = set(ordered_ids)
                assert len(identifiers) == count and sent["message_ids"] == ordered_ids
                members = [row for row in queued if row["message_id"] in identifiers]
                assert len(members) == count
                assert [row["message_id"] for row in members] == ordered_ids
                grouped = {}
                for row in members:
                    expected = by_name[row["filename"]]
                    assert row["scheduled"] and row["scheduled_at_ms"] == due
                    assert row.get("silent", False) is silent and row["reply_to_message_id"] == "msg_1"
                    assert row["text"] == expected["text"]
                    assert bool((row.get("formatting") or {}).get("spans")) is expected["bold"]
                    grouped.setdefault(row.get("grouped_id", ""), []).append(row)
                assert sorted(map(len, grouped.values())) == [count - 10, 10]
                with service(database, port=first["port"], clock_offset=240) as released:
                    service_pids.append(released["pid"])
                    delivered = launch("due", released["port"])
                    assert delivered["message_ids"] == sent["message_ids"]
                    with Peer(("127.0.0.1", released["port"])) as bob:
                        bob.login("bob")
                        visible = [row for row in history(bob) if row["message_id"] in identifiers]
                        assert len(visible) == count and not queue(bob)
                        for row in visible:
                            assert not row["scheduled"] and not row["scheduled_at_ms"]
                            body = photo_bytes(bob, row)
                            assert hashlib.sha256(body).hexdigest() == by_name[row["filename"]]["body_sha256"]
                (destination / "due-service.json").write_bytes(
                    json.dumps(released, indent=2).encode("utf-8"))
                assert len(set(service_pids)) == len(service_pids)
                assert len(set(client_pids)) == len(client_pids)
            records.append({"case": label, "count": count, "silent": silent, "passed": True,
                            "scheduled_at_ms": due, "client_pids": client_pids,
                            "service_pids": service_pids})
            (evidence / "completed.json").write_bytes(json.dumps(records, indent=2).encode("utf-8"))
            print("[ok] scheduled split", label, flush=True)
    assert frozen == {name: digest(ROOT / name) for name in INPUTS}
    assert digest(binary) == binary_hash
    return {"binary_sha256": binary_hash, "source_sha256": frozen}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--qt-bin", type=Path)
    parser.add_argument("--api-only", action="store_true")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--platform", default="offscreen")
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--case", action="append")
    parser.add_argument("--count", type=int, choices=(11, 12, 20), action="append")
    args = parser.parse_args()
    if not args.api_only and not (args.binary and args.qt_bin):
        parser.error("Native validation requires --binary and --qt-bin")
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    records = []
    proof = {"passed": False, "cases": records, "whole_stages_accepted": False,
             "validation_type": "real-product-path native Qt/Core/SDK/TCP/SQLite/restarts",
             "fixtures": "Generated PNGs, captured Stash options, owned faults and due clock offset"}
    try:
        if args.api_only:
            api_checks(records)
        else:
            proof.update(verify(args, records))
        proof["passed"] = True
    except BaseException as error:
        proof["error"] = {"type": type(error).__name__, "message": str(error)}
        raise
    finally:
        (args.evidence_dir / "proof.json").write_bytes(json.dumps(proof, indent=2).encode("utf-8"))


if __name__ == "__main__":
    main()
