"""Check scheduled original uploads over owned durable TCP services.

Generated PNGs, instance clock offsets and reply-loss injection are explicit
fixtures. Queue publication, receipts, byte permissions and persistence are real.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_chat_photo_albums import PHOTOS, complete, payload, prepare, rejection, send
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_scheduled_photo_album_forward import expect, history, photo_bytes, queue
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType

TARGET = "conv_alice_bob"


def api_checks(records: list[dict]) -> None:
    for backend in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="owned-scheduled-album-upload-") as temporary:
            folder = Path(temporary)
            storage = {"state_file" if backend == "json" else "db_file": str(folder / "state"),
                       "attachment_dir": str(folder / "blobs")}
            offset = [0.0]
            clock = lambda: time.time() + offset[0]
            app = ServerApplication(clock=clock, **storage)
            app.chat_service._now_ms = lambda: int(clock() * 1000)
            groups = []
            with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                features = expect(alice, MessageType.ACCOUNT_FEATURES_GET_REQUEST,
                                  {}, "account_features_response")
                assert features["photo_album_send_schedule_supported"] is True
                app.drafts_service.save("u_alice", TARGET, "Keep upload cloud draft")
                draft = deepcopy(app.drafts_service.get("u_alice", TARGET))
                before = {row["message_id"] for row in history(bob)}
                due = int(clock() * 1000) + 120000
                for count in (2, 10):
                    for silent in (False, True):
                        photos = [PHOTOS[index % 2] for index in range(count)]
                        key = f"scheduled.upload.{count}.{int(silent)}"
                        options = {"scheduled_at_ms": due, "silent": silent,
                                   "reply_to_message_id": "msg_1", "clear_draft": False}
                        result = send(alice, key, photos, options=options)
                        assert not result["replayed"] and len(result["messages"]) == count
                        assert result["message_ids"] == [row["message_id"] for row in result["messages"]]
                        assert len({row["grouped_id"] for row in result["messages"]}) == 1
                        for row, photo in zip(result["messages"], photos):
                            assert row["scheduled"] and row["scheduled_at_ms"] == due
                            assert row["created_at_ms"] == due and row["silent"] is silent
                            assert row["text"] == photo[2] and row["reply_to_message_id"] == "msg_1"
                            assert photo_bytes(alice, row) == photo[1]
                            expect(bob, MessageType.ATTACHMENT_FETCH_REQUEST,
                                   {"attachment_id": row["attachment_id"]}, "error")
                        replay = send(alice, key, photos, options=options)
                        assert replay["replayed"] and replay["message_ids"] == result["message_ids"]
                        assert {row["message_id"] for row in history(bob)} == before
                        groups.append((key, photos, options, result))
                        records.append({"backend": backend, "case": key,
                                        "private_until_due": True, "exact_original_replay": True})
                queued = {identifier for _, _, _, result in groups for identifier in result["message_ids"]}
                assert {row["message_id"] for row in queue(alice)} == queued
                assert not queue(bob)
                for index, value in enumerate((True, 1.5, -1, 253402300800000,
                                               int(clock() * 1000) - 1)):
                    rejection(alice.request(MessageType.PHOTO_ALBUM_UPLOAD_INIT_REQUEST,
                        payload(f"scheduled.invalid.{index}", options={"scheduled_at_ms": value})))
                assert {row["message_id"] for row in queue(alice)} == queued
                key, photos, options, original = groups[0]
                conflict = complete(alice, prepare(alice, key, photos,
                    options={**options, "scheduled_at_ms": due + 1}), key)
                assert conflict["type"] == "error", conflict
                first, released = original["message_ids"]
                expect(alice, MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST,
                       {"conversation_id": TARGET, "message_id": first,
                        "scheduled_at_ms": due + 60000}, "message_deliver")
                expect(alice, MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
                       {"conversation_id": TARGET, "message_id": released}, "message_deliver")
                replay = send(alice, key, photos, options=options)
                assert replay["messages"][0]["scheduled_at_ms"] == due + 60000
                assert not replay["messages"][1]["scheduled"]
                deleted = set()
                for group_index, all_members in ((1, False), (2, True)):
                    key, photos, options, original = groups[group_index]
                    for identifier in original["message_ids"] if all_members else original["message_ids"][:1]:
                        expect(alice, MessageType.MESSAGE_DELETE,
                               {"conversation_id": TARGET, "message_id": identifier}, "message_deleted")
                        deleted.add(identifier)
                    replay = send(alice, key, photos, options=options)
                    assert replay["message_ids"] == original["message_ids"]
                    assert len(replay["messages"]) == (0 if all_members else len(photos) - 1)
                # Explicit zero retains historical ordinary receipt fingerprints.
                ordinary = send(alice, "scheduled.zero.compat")
                zero = send(alice, "scheduled.zero.compat", options={"scheduled_at_ms": 0})
                assert zero["replayed"] and zero["message_ids"] == ordinary["message_ids"]
                before.update(ordinary["message_ids"])
                # Admit future, then advance the instance clock before completing.
                elapsed_due = int(clock() * 1000) + 60000
                upload = prepare(alice, "scheduled.upload.elapsed",
                                 options={"scheduled_at_ms": elapsed_due})
                offset[0] = 70
                elapsed = complete(alice, upload, "scheduled.upload.elapsed")
                assert elapsed["type"] == "photo_album_send_response", elapsed
                elapsed = elapsed["payload"]
                assert not elapsed["replayed"]
                assert all(not row["scheduled"] and not row["scheduled_at_ms"]
                           and row["created_at_ms"] >= elapsed_due for row in elapsed["messages"])
                before.update(elapsed["message_ids"])
                assert app.drafts_service.get("u_alice", TARGET) == draft
                records.append({"backend": backend, "case": "authority-current-zero-elapsed",
                                "initial_elapsed_refuses": True, "accepted_elapsed_publishes": True,
                                "per_member_current_replay": True, "draft_preserved": True})
            restored = ServerApplication(clock=clock, **storage)
            restored.chat_service._now_ms = lambda: int(clock() * 1000)
            with local_server(restored) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                assert {row["message_id"] for row in queue(alice)} == queued - deleted - {released}
                offset[0] = 130
                restored.maintain()
                assert {row["message_id"] for row in queue(alice)} == {first}
                offset[0] = 200
                restored.maintain()
                assert not queue(alice)
                visible = history(bob)
                assert {row["message_id"] for row in visible} == before | (queued - deleted)
                assert len(visible) == len(before | (queued - deleted))
                for key, photos, options, original in groups:
                    replay = send(alice, key, photos, options=options)
                    assert replay["replayed"] and replay["message_ids"] == original["message_ids"]
                    for row in replay["messages"]:
                        index = original["message_ids"].index(row["message_id"])
                        assert not row["scheduled"] and not row["scheduled_at_ms"]
                        assert photo_bytes(bob, row) == photos[index][1]
                assert restored.drafts_service.get("u_alice", TARGET) == draft
                records.append({"backend": backend, "case": "restart-due-current-original-bytes",
                                "exact_once_members": len(queued - deleted)})
    app = ServerApplication()
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        before = {row["message_id"] for row in history(bob)}
        due = int(time.time() * 1000) + 1500
        result = send(alice, "scheduled.upload.wallclock", options={"scheduled_at_ms": due})
        assert all(row["scheduled"] for row in result["messages"])
        assert {row["message_id"] for row in history(bob)} == before
        deadline = time.monotonic() + 5
        while queue(alice) and time.monotonic() < deadline:
            time.sleep(0.05)
        assert not queue(alice)
        copies = [row for row in history(bob) if row["message_id"] not in before]
        assert [row["message_id"] for row in copies] == result["message_ids"]
        for row, photo in zip(copies, PHOTOS):
            assert photo_bytes(bob, row) == photo[1]
        records.append({"case": "real-wall-clock-upload-release", "members": len(copies),
                        "no_clock_override": True})


def atomic_authority_checks(records: list[dict]) -> None:
    for backend in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="owned-scheduled-upload-authority-") as temporary:
            folder = Path(temporary)
            storage = {"state_file" if backend == "json" else "db_file": str(folder / "state"),
                       "attachment_dir": str(folder / "blobs")}
            offset = [0.0]
            clock = lambda: time.time() + offset[0]
            app = ServerApplication(clock=clock, **storage)
            app.chat_service._now_ms = lambda: int(clock() * 1000)
            with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                due = int(clock() * 1000) + 120000
                options = {"scheduled_at_ms": due}
                baseline = {row["message_id"] for row in history(bob)}
                upload = prepare(alice, "scheduled.atomic.save", options=options)
                before = deepcopy(app.state._runtime_payload())
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned scheduled save fault")):
                    rejection(complete(alice, upload, "scheduled.atomic.save"), ErrorCode.UNKNOWN)
                assert app.state._runtime_payload() == before and not queue(alice)
                assert not list(Path(storage["attachment_dir"]).glob("*.bin"))
                put = app.chat_service._attachment_store.put
                calls = []

                def fail_second(identifier: str, content: bytes) -> str:
                    calls.append(identifier)
                    if len(calls) == 2:
                        raise OSError("Owned scheduled second blob fault")
                    return put(identifier, content)

                upload = prepare(alice, "scheduled.atomic.blob", options=options)
                with patch.object(app.chat_service._attachment_store, "put", side_effect=fail_second):
                    rejection(complete(alice, upload, "scheduled.atomic.blob"), ErrorCode.UNKNOWN)
                assert len(calls) == 2 and app.state._runtime_payload() == before
                assert not list(Path(storage["attachment_dir"]).glob("*.bin"))
                assert not ServerApplication(**storage).state.message_send_receipts

                def concurrent(_: int) -> dict:
                    with Peer(address) as other:
                        other.credential, other.actor = alice.credential, alice.actor
                        return send(other, "scheduled.atomic.race", options=options)

                with ThreadPoolExecutor(max_workers=4) as executor:
                    results = list(executor.map(concurrent, range(4)))
                ids = results[0]["message_ids"]
                assert all(result["message_ids"] == ids for result in results)
                assert sum(not result["replayed"] for result in results) == 1
                assert {row["message_id"] for row in queue(alice)} == set(ids)
                upload = prepare(alice, "scheduled.late.block", options=options)
                app.block_mute_service.block("u_bob", "u_alice")
                rejection(complete(alice, upload, "scheduled.late.block"), ErrorCode.BLOCKED_BY_RECIPIENT)
                offset[0] = 200
                app.maintain()
                assert {row["message_id"] for row in queue(alice)} == set(ids)
                assert {row["message_id"] for row in history(bob)} == baseline
                expect(bob, MessageType.ATTACHMENT_FETCH_REQUEST,
                       {"attachment_id": results[0]["messages"][0]["attachment_id"]}, "error")
                app.block_mute_service.unblock("u_bob", "u_alice")
                app.maintain()
                assert not queue(alice)
                assert {row["message_id"] for row in history(bob)} == baseline | set(ids)
                replay = send(alice, "scheduled.atomic.race", options=options)
                assert replay["replayed"] and replay["message_ids"] == ids
                records.append({"backend": backend, "case": "scheduled-atomic-and-authority",
                    "save_and_blob_fault_rollback": True, "racing_sessions_single_commit": True,
                    "late_complete_refuses_block": True, "due_block_defers_private_then_releases": True})


def sdk_checks(binary: Path, folder: Path, records: list[dict]) -> None:
    binary = binary.resolve()
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    paths = [folder / "first.png", folder / "second.png"]
    for path, photo in zip(paths, PHOTOS):
        path.write_bytes(photo[1])
    modes = ("scheduled-normal", "scheduled-ten", "scheduled-elapsed", "scheduled-drop",
             "scheduled-drop-due", "scheduled-old-capability", "scheduled-bad-bool",
             "scheduled-bad-date", "scheduled-bad-premature", "scheduled-bad-mixed",
             "scheduled-bad-repeat", "scheduled-bad-created")
    for backend in ("json", "sqlite"):
        for mode in modes:
            with tempfile.TemporaryDirectory(prefix="owned-scheduled-upload-sdk-") as temporary:
                directory = Path(temporary)
                storage = {"state_file" if backend == "json" else "db_file": str(directory / "state"),
                           "attachment_dir": str(directory / "blobs")}
                offset = [0.0]
                clock = lambda: time.time() + offset[0]
                app = ServerApplication(clock=clock, **storage)
                app.chat_service._now_ms = lambda: int(clock() * 1000)
                original = app.dispatch
                requests = []
                responses = []

                def dispatch(message: dict, **options) -> dict:
                    requests.append(deepcopy(message))
                    response = original(message, **options)
                    kind = response.get("type")
                    if kind == "account_features_response" and mode == "scheduled-old-capability":
                        response = deepcopy(response)
                        response["payload"].pop("photo_album_send_schedule_supported", None)
                    elif kind == "attachment_upload_init_response" and mode == "scheduled-elapsed":
                        offset[0] = 200
                    elif kind == "photo_album_send_response":
                        responses.append(deepcopy(response))
                        if mode == "scheduled-drop-due":
                            offset[0] = 200
                            app.maintain()
                        if mode.startswith("scheduled-bad-"):
                            response = deepcopy(response)
                            row = response["payload"]["messages"][0]
                            if mode == "scheduled-bad-bool":
                                row["scheduled"] = 1
                            elif mode == "scheduled-bad-date":
                                row["scheduled_at_ms"] = True
                            elif mode == "scheduled-bad-premature":
                                for member in response["payload"]["messages"]:
                                    member.update(scheduled=False, scheduled_at_ms=0,
                                                  created_at_ms=int(time.time() * 1000))
                            elif mode == "scheduled-bad-mixed":
                                row.update(scheduled=False, scheduled_at_ms=0)
                            elif mode == "scheduled-bad-repeat":
                                row["schedule_repeat_period"] = 86400
                            elif mode == "scheduled-bad-created":
                                row["created_at_ms"] -= 1
                    return response

                app.dispatch = dispatch
                dropped = []

                def configure(server) -> None:
                    nonlocal dropped
                    if mode in {"scheduled-drop", "scheduled-drop-due"}:
                        dropped = drop_first_reply(server, lambda frame: (
                            frame.get("type") == "photo_album_send_response"
                            and not frame.get("correlation_id", "").startswith("push_")
                        ), "request_id")

                with local_server(app, configure) as address:
                    with (folder / f"{backend}-{mode}.log").open("w", encoding="utf-8") as log:
                        result = subprocess.run([str(binary), str(address[1]), mode,
                            *map(str, paths)], stdout=log, stderr=subprocess.STDOUT, timeout=45)
                    assert result.returncode == 0, (backend, mode, result.returncode)
                init = [row for row in requests if row.get("type") == "photo_album_upload_init_request"]
                if mode == "scheduled-old-capability":
                    assert not init and not app.state.message_send_receipts
                else:
                    assert init and responses
                    dates = [row["payload"]["options"]["scheduled_at_ms"] for row in init]
                    assert len(set(dates)) == 1 and dates[0] > 0
                    assert len(app.state.message_send_receipts) == 1
                    if len(init) > 1:
                        assert all(row["payload"] == init[0]["payload"] for row in init)
                    if dropped:
                        assert len(dropped) == 1 and responses[-1]["payload"]["replayed"]
                assert hashlib.sha256(binary.read_bytes()).hexdigest() == digest
                records.append({"backend": backend, "case": mode, "exit": 0,
                                "binary_sha256": digest, "upload_init_count": len(init),
                                "fixtures": "Owned clock/reply-loss/raw malformed or old capability as named"})


def core_checks(binary: Path, folder: Path, records: list[dict]) -> None:
    binary = binary.resolve()
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    paths = [folder / "core-first.png", folder / "core-second.png"]
    for path, photo in zip(paths, PHOTOS):
        path.write_bytes(photo[1])
    for backend in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="owned-scheduled-upload-core-") as temporary:
            directory = Path(temporary)
            storage = {"state_file" if backend == "json" else "db_file": str(directory / "state"),
                       "attachment_dir": str(directory / "blobs")}
            cache = directory / "original.json"
            identity = None
            for phase in ("scheduled-stage", "scheduled-resume"):
                app = ServerApplication(**storage)
                with local_server(app) as address:
                    with (folder / f"core-{backend}-{phase}.log").open("w", encoding="utf-8") as log:
                        result = subprocess.run([str(binary), "sdk", str(address[1]), phase,
                            *map(str, paths), str(cache)], stdout=log, stderr=subprocess.STDOUT, timeout=45)
                    assert result.returncode == 0, (backend, phase, result.returncode)
                receipt = app.state.message_send_receipts
                assert len(receipt) == 1
                current = next(iter(receipt.values()))
                if identity is None:
                    identity = current
                else:
                    assert current == identity
                assert all(row.get("scheduled") for row in app.state.conversations[TARGET].messages
                           if row["message_id"] in current.message_ids)
            assert hashlib.sha256(binary.read_bytes()).hexdigest() == digest
            records.append({"backend": backend, "case": "core-original-process-recovery",
                            "binary_sha256": digest, "same_receipt_after_service_reconstruction": True,
                            "boundary": "Fresh Core/SDK processes and metadata cache; generated original PNGs are retained fixtures, native tests separately verify encrypted body ownership."})


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--core-binary", type=Path)
    parser.add_argument("--sdk-only", action="store_true")
    args = parser.parse_args()
    if args.sdk_only and not (args.sdk_binary or args.core_binary):
        parser.error("--sdk-only requires --sdk-binary or --core-binary")
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    records = []
    passed = False
    failure = None
    try:
        if not args.sdk_only:
            api_checks(records)
            atomic_authority_checks(records)
        if args.sdk_binary:
            sdk_checks(args.sdk_binary, args.evidence_dir, records)
        if args.core_binary:
            core_checks(args.core_binary, args.evidence_dir, records)
        passed = True
    except Exception as error:
        failure = {"type": type(error).__name__, "message": str(error)}
        raise
    finally:
        (args.evidence_dir / "proof.json").write_bytes(json.dumps({
            "passed": passed, "cases": records, "error": failure,
            "fixtures": "Generated PNGs and instance clock offsets",
            "validation_type": "real-product-path owned TCP JSON/SQLite with fixture-only clocks",
            "whole_stages_accepted": False,
        }, indent=2).encode("utf-8"))
    print("[ok] scheduled original photo upload API", len(records), flush=True)


if __name__ == "__main__":
    main()
