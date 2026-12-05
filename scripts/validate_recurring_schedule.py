"""Real Qt-free SDK, service processes and durable recurring messages.

Grant setup, clock control, persistence faults and response corruption are fixtures.
They never fabricate a successful message or scheduled queue record.
"""

from __future__ import annotations

import argparse
import base64
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import subprocess
import sys
import time
from unittest import TestCase
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.message_sends import send_intent_fingerprint
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.state import InMemoryState

VIDEO_BASE64 = (
    "AAAAIGZ0eXBpc29tAAACAGlzb21pc28yYXZjMW1wNDEAAAMxbW9vdgAAAGxtdmhkAAAAAAAAAAAAAAAAAAAD6AAAA+gAAQAAAQAA"
    "AAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAgAA"
    "Alx0cmFrAAAAXHRraGQAAAADAAAAAAAAAAAAAAABAAAAAAAAA+gAAAAAAAAAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAABAAAA"
    "AAAAAAAAAAAAAABAAAAAAEAAAAAgAAAAAAAkZWR0cwAAABxlbHN0AAAAAAAAAAEAAAPoAAAAAAABAAAAAAHUbWRpYQAAACBtZGhk"
    "AAAAAAAAAAAAAAAAAABAAAAAQABVxAAAAAAALWhkbHIAAAAAAAAAAHZpZGUAAAAAAAAAAAAAAABWaWRlb0hhbmRsZXIAAAABf21p"
    "bmYAAAAUdm1oZAAAAAEAAAAAAAAAAAAAACRkaW5mAAAAHGRyZWYAAAAAAAAAAQAAAAx1cmwgAAAAAQAAAT9zdGJsAAAAt3N0c2QA"
    "AAAAAAAAAQAAAKdhdmMxAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAAAAEAAIABIAAAASAAAAAAAAAABFUxhdmM2MS4xOS4xMDAgbGli"
    "eDI2NAAAAAAAAAAAAAAAGP//AAAALWF2Y0MBQsAK/+EAFmdCwAraEWwEQAAAAwBAAAADAgPEiagBAARozg/IAAAAEHBhc3AAAAAB"
    "AAAAAQAAABRidHJ0AAAAAAAAO8AAADvAAAAAGHN0dHMAAAAAAAAAAQAAAAQAABAAAAAAFHN0c3MAAAAAAAAAAQAAAAEAAAAcc3Rz"
    "YwAAAAAAAAABAAAAAQAAAAQAAAABAAAAJHN0c3oAAAAAAAAAAAAAAAQAAAVJAAAAkQAAAMsAAADTAAAAFHN0Y28AAAAAAAAAAQAA"
    "A2EAAABhdWR0YQAAAFltZXRhAAAAAAAAACFoZGxyAAAAAAAAAABtZGlyYXBwbAAAAAAAAAAAAAAAACxpbHN0AAAAJKl0b28AAAAc"
    "ZGF0YQAAAAEAAAAATGF2ZjYxLjcuMTAwAAAACGZyZWUAAAeAbWRhdAAAAlMGBf//T9xF6b3m2Ui3lizYINkj7u94MjY0IC0gY29y"
    "ZSAxNjQgcjMxOTIgYzI0ZTA2YyAtIEguMjY0L01QRUctNCBBVkMgY29kZWMgLSBDb3B5bGVmdCAyMDAzLTIwMjQgLSBodHRwOi8v"
    "d3d3LnZpZGVvbGFuLm9yZy94MjY0Lmh0bWwgLSBvcHRpb25zOiBjYWJhYz0wIHJlZj0xIGRlYmxvY2s9MDowOjAgYW5hbHlzZT0w"
    "OjAgbWU9ZGlhIHN1Ym1lPTAgcHN5PTEgcHN5X3JkPTEuMDA6MC4wMCBtaXhlZF9yZWY9MCBtZV9yYW5nZT0xNiBjaHJvbWFfbWU9"
    "MSB0cmVsbGlzPTAgOHg4ZGN0PTAgY3FtPTAgZGVhZHpvbmU9MjEsMTEgZmFzdF9wc2tpcD0xIGNocm9tYV9xcF9vZmZzZXQ9MCB0"
    "aHJlYWRzPTEgbG9va2FoZWFkX3RocmVhZHM9MSBzbGljZWRfdGhyZWFkcz0wIG5yPTAgZGVjaW1hdGU9MSBpbnRlcmxhY2VkPTAg"
    "Ymx1cmF5X2NvbXBhdD0wIGNvbnN0cmFpbmVkX2ludHJhPTAgYmZyYW1lcz0wIHdlaWdodHA9MCBrZXlpbnQ9MjUwIGtleWludF9t"
    "aW49NCBzY2VuZWN1dD0wIGludHJhX3JlZnJlc2g9MCByYz1jcmYgbWJ0cmVlPTAgY3JmPTIzLjAgcWNvbXA9MC42MCBxcG1pbj0w"
    "IHFwbWF4PTY5IHFwc3RlcD00IGlwX3JhdGlvPTEuNDAgYXE9MACAAAAC7mWIhDoMYAFoAahi2FAaKJrU4AvHc+ADwf4lsZbRrv66"
    "ABUEovfVscSN33B+DxYCmEb7QW9c3kAAEQOF3MIAAgFawIAAQEwAMCjcAPBnQSpeFzyBXf2GLc2SQAPwALTkDh8M2EBMf9AhEJkx"
    "DAYFcpgWEYgAAg/AACMzwyAAIB4AAgoQwAEAAQTAABDmiMHAAEH4AASYuIAAIBoAAjexAABBoABYYwAEGXgLZRTBpUqW4WAAEFkX"
    "AAeTtFnyAuGG/tymRkht1MrP7AIXuJIBY+eA/4OY04nsewn1e//CAAIBBIA4EAAICYAHAGAACCEABftGkB9PAgS+DCM65yY94AFh"
    "YwrktDuI8uIiB8GBDRGmEXOZSkDCzgAIgAHQhygA7qSfwyZnJUcfwAHbEdJu7IitwxIACwJAAWANAA9QIETnhUAAx1AGAqc8IAAg"
    "Qy4WGHQACnCCJkDjwGA03apdcoEGJ/9ggABABAAEBIKBMIAA0AAIDYSDxtY/NdgGMIwDqtAW9k2EMwgGxcOy+8ptOjI0A1YIcEc2"
    "tBsQqOQIWDX8b84LYADFswADAAEBAZmWBAtCHiQP8UMkBIBkCHRsICYaWK3DgAFACAyWHAALACA6WBwQYQEAQAMAA4KMNLVS3Nxg"
    "ACAAAAMCAj4w7WDAgDUdokqWqluXQQBgAvw5IAAQADxgFnAAQRihVwANiiglMOBBCIP+IAAsCAALAGADkCn1PCgABXIA4JlPBAAY"
    "CgygABHYChcp4VAAbQKExngYAAgw0AAQSoQAAgRYAAQC7K3LK3LENjAOAHbtC3YAAgDgACA5qaqWtljbhhgJ7tDfgwoK/tBZwAEA"
    "jHDeDgRZ8Z9hSnKBIT+ABTZETG/QyO+HFBjcAIbRJhv0ZnLwhaoTsvdRR+RdSAADYAUD5YcAA6ACgJlhAACAeAAoEDAYAAgWAACA"
    "vJG2k8XeMYI8CNDL11FGBXBNLuLaSmbKLsvkdRIgNe2AtMs0lgAFQAEnCAAAAI1BmiKLwxFAANRQADUB5CSWB5CSWBgAUQFgA0Kl"
    "AqNXywRTYgBFWDz0f0xAOg8PfDEUAZuLvLYpiSyjhAYAaYKm8XLGOi3BYTHC8MRQADcUAA3AdMbywOjdZYHABXigBg1e+RmK8Esk"
    "IAJliToU6YkOg6LfDEUAMvFNLYoxAs2QHAw4S0s0FcHj3BUodKAAAADHQZpAqLwxFAAEASB0EBKAOQjElg/aE0YOEgABGhYABOQt"
    "+GrcsEGF4HAAIQLhEDqZnjMHIPQeD3wxBwFeFzQ3fGUqlibQUCAqZYyw4qG+V+CAAIRBGPxKsL6EyCmGAqxvgUGD+vDEsAAQBYHg"
    "wLQeIZ3lhDsx15hOAASoWAAQqUpYHkSlggaSAYAAjQ2RhFMHO46FoGiBWjwxBwO4UBoIDUhGltzBK0FwQGTL7LDt4m7PwMAAhB4Y"
    "lGCAg8CNg+PER0WhOcL6gAAAAM9BmmDovDESAAIATAGQjpgOQjElhzL1uhYABODBA6D0zctHE9zAycCAAEg6QUAXo5hhl51BqXjI"
    "ODFSB/+GJZih8MmAoAAQHTCwABAHgNabW/B4hiplgOAARgQIPLko4gWgYhYaCq4CEa2JQfDEQAAIArAGoZEwHEM5ZYbLpz8LAAJQ"
    "aQKihIpZZUsEDEogABEImFE4dBBqgDOS6QIKqNEFO8MSxig30RuMC4ABEZMLAAEASNlyc/B4SCIlgMAAQocIGN8oQOWPD3doCSkG"
    "gMA="
)
LEGACY_FINGERPRINT = "0a1d668ee6f679aa1311776443d4f85ac2d4705c87cac5de607c3d309e53eb11"
PEER = "conv_alice_bob"
PERIODS = (86400, 604800, 1209600, 2592000, 7862400, 15724800, 31536000)


def atomic_json(path: Path, value: object) -> None:
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")
    temporary.replace(path)


def service_boundaries(directory: Path) -> None:
    assert (
        send_intent_fingerprint(PEER, "legacy-中文", "msg_1", True, 4102444800000, None)
        == LEGACY_FINGERPRINT
    )
    for storage in ("json", "sqlite"):
        target = directory / ("boundaries-" + storage)
        target.mkdir()
        kwargs = {"db_file" if storage == "sqlite" else "state_file": str(target / "state")}
        app = ServerApplication(**kwargs)
        app.state.account_features["u_alice"] = {"premium": True}
        app.state.save_runtime_state()
        service = app.chat_service
        now = service._now_ms()
        service._now_ms = lambda: now
        due = now + 3600000
        first, _ = service.send_message_once(
            request_id="boundary-repeat",
            conversation_id=PEER,
            sender_user_id="u_alice",
            text="Review repeated data",
            scheduled_at_ms=due,
            schedule_repeat_period=86400,
            formatting={"spans": [{"offset": 0, "length": 6, "tags": "**"}]},
        )
        before = deepcopy(app.state.conversations[PEER].messages)
        revision = service._schedule_revision
        with patch.object(
            app.state, "save_runtime_state", side_effect=OSError("Owned save failure")
        ):
            assert service.release_due_scheduled(now_ms=due) == []
        assert (
            app.state.conversations[PEER].messages == before
            and service._schedule_revision == revision
        )
        assert service.list_scheduled(PEER, "u_alice").messages[0].message_id == first.message_id
        with ThreadPoolExecutor(max_workers=4) as workers:
            released = list(
                workers.map(lambda _: service.release_due_scheduled(now_ms=due), range(8))
            )
        assert sum(map(len, released)) == 1
        (next_row,) = service.list_scheduled(PEER, "u_alice").messages
        assert (
            next_row.message_id != first.message_id and next_row.scheduled_at_ms == due + 86400000
        )
        assert next_row.schedule_repeat_period == 86400
        old = deepcopy(app.state.conversations[PEER].messages)
        with patch.object(
            app.state, "save_runtime_state", side_effect=OSError("Owned edit failure")
        ):
            try:
                service.reschedule_message(
                    PEER,
                    next_row.message_id,
                    "u_alice",
                    due + 1,
                    schedule_repeat_period=604800,
                )
            except ServiceError:
                pass
            else:
                raise AssertionError("Failed recurring edit succeeded")
        assert app.state.conversations[PEER].messages == old
        for malformed_grant in (1, "true", False):
            app.state.account_features["u_alice"]["premium"] = malformed_grant
            try:
                service.send_message(
                    conversation_id=PEER,
                    sender_user_id="u_alice",
                    text="Invalid grant",
                    scheduled_at_ms=due,
                    schedule_repeat_period=86400,
                )
            except ServiceError as error:
                assert error.code == ErrorCode.SCHEDULE_REPEAT_PREMIUM_REQUIRED
            else:
                raise AssertionError("Malformed/nonpremium grant authorized a repeat")
        app.state.account_features["u_alice"]["premium"] = True
        for invalid in (-1, 1, 60, 300, True, False, None, "86400", 86400.5, [], {}):
            try:
                service.send_message(
                    conversation_id=PEER,
                    sender_user_id="u_alice",
                    text="Invalid period",
                    scheduled_at_ms=due,
                    schedule_repeat_period=invalid,
                )
            except ServiceError as error:
                assert error.code == ErrorCode.INVALID_INPUT_PAYLOAD
            else:
                raise AssertionError(("Invalid production period accepted", invalid))
        assert app.state.conversations[PEER].messages == old
        restored = ServerApplication(**kwargs)
        (persisted,) = restored.chat_service.list_scheduled(PEER, "u_alice").messages
        assert (
            persisted.message_id == next_row.message_id
            and persisted.schedule_repeat_period == 86400
        )
        # A late completed file must create a future repeat rather than lose that intent.
        upload, _ = service.init_upload(
            conversation_id=PEER,
            user_id="u_alice",
            filename="late.txt",
            mime_type="text/plain",
            total_size_bytes=4,
            options={"scheduled_at_ms": due, "schedule_repeat_period": 86400},
        )
        service.accept_upload_chunk(
            upload_id=upload,
            user_id="u_alice",
            sequence=0,
            content_b64=base64.b64encode(b"late").decode(),
        )
        service._now_ms = lambda: due + 1
        sent = service.complete_upload(upload_id=upload, user_id="u_alice", caption="Late upload")
        assert not sent.scheduled and sent.schedule_repeat_period == 0
        (late,) = [
            row
            for row in service.list_scheduled(PEER, "u_alice").messages
            if row.text == "Late upload"
        ]
        assert late.scheduled_at_ms == due + 1 + 86400000
        assert late.schedule_repeat_period == 86400 and late.attachment_id == sent.attachment_id
        # Callback failure must not convert a committed immediate send into an error.
        service._on_scheduled_queue_change = lambda *_: (_ for _ in ()).throw(
            OSError("Owned notification fault")
        )
        with TestCase().assertLogs("server.server.services.chat", level="ERROR") as captured:
            committed = service.send_message(
                conversation_id=PEER,
                sender_user_id="u_alice",
                text="Committed notification fault",
                scheduled_at_ms=due,
                schedule_repeat_period=86400,
            )
        assert len(captured.records) == 1 and "Could not publish" in captured.output[0]
        assert not committed.scheduled
        assert any(
            row.text == committed.text for row in service.list_scheduled(PEER, "u_alice").messages
        )
    atomic_json(
        directory / "service-boundaries.json",
        {
            "json_sqlite": True,
            "parallel_release": True,
            "rollback": True,
            "late_upload": True,
            "legacy_fingerprint": True,
        },
    )


def serve(database: str, blobs: str, initial_clock: int, connection) -> None:
    app = ServerApplication(db_file=database, attachment_dir=blobs)
    clock = [initial_clock]
    app.chat_service._now_ms = lambda: clock[0]
    dispatch = app.dispatch
    requests = []
    faults = []

    def observe(message: dict, **kwargs) -> dict:
        session = app.state.sessions.get(message.get("session_id", ""))
        device = session.device_id if session else ""
        kind = message.get("type")
        record = None
        if kind in (
            MessageType.MESSAGE_SEND,
            MessageType.MESSAGE_SEND_FORMATTED,
            MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST,
            MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST,
            MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST,
            MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
        ):
            record = {
                "type": kind,
                "actor": message.get("actor_user_id"),
                "device": device,
                "payload": deepcopy(message.get("payload")),
            }
            requests.append(record)
        response = dispatch(message, **kwargs)
        if record is not None:
            record["response_type"] = response.get("type")
            record["error_code"] = response.get("payload", {}).get("code", "")
        if kind == MessageType.ACCOUNT_FEATURES_GET_REQUEST and device == "recurring-old-server":
            response["payload"].pop("scheduled_repeats_supported", None)
            faults.append("old-capability")
        if kind == MessageType.SCHEDULED_MESSAGES_LIST_REQUEST and device == "recurring-malformed":
            assert response["payload"]["messages"]
            response["payload"]["messages"][0]["schedule_repeat_period"] = True
            faults.append("malformed-real-row")
        return response

    app.dispatch = observe
    with local_server(app) as address:
        connection.send({"address": address, "pid": os.getpid()})
        while True:
            operation, value = connection.recv()
            if operation == "stop":
                connection.send({"requests": requests, "faults": faults})
                break
            try:
                if operation == "release":
                    # Background code sees the old clock until the explicit production
                    # tick finishes. No outer delivery lock is held over callbacks.
                    events = app.chat_service.release_due_scheduled(now_ms=value)
                    clock[0] = value
                    result = {"delivered": len(events)}
                elif operation == "revoke":
                    with app.state.account_settings_lock, app.state.persistence_guard():
                        app.state.account_features["u_alice"]["premium"] = False
                        app.state.save_runtime_state()
                    result = {"revoked": True}
                else:
                    raise AssertionError("Unexpected fixture command")
                connection.send(result)
            except Exception as error:
                connection.send({"error": repr(error)})
    connection.close()


class ServiceProcess:
    def __init__(self, evidence: Path, initial_clock: int):
        context = multiprocessing.get_context("spawn")
        self.connection, child = context.Pipe()
        self.process = context.Process(
            target=serve,
            args=(
                str(evidence / "service.sqlite3"),
                str(evidence / "blobs"),
                initial_clock,
                child,
            ),
        )
        self.process.start()
        child.close()
        assert self.connection.poll(20), "Service process did not start"
        self.ready = self.connection.recv()

    def command(self, operation: str, value: int) -> dict:
        self.connection.send((operation, value))
        assert self.connection.poll(20), "Service fixture command timed out"
        return self.connection.recv()

    def stop(self) -> dict:
        result = self.command("stop", 0)
        self.process.join(20)
        assert not self.process.is_alive() and self.process.exitcode == 0
        self.connection.close()
        return result


def run_phase(binary: Path, phase: str, evidence: Path, service: ServiceProcess) -> None:
    address = service.ready["address"]
    command = [str(binary), str(address[0]), str(address[1]), phase, str(evidence)]
    handled = set()
    with (evidence / (phase + "-sdk.log")).open("w", encoding="utf-8") as output:
        process = subprocess.Popen(command, cwd=ROOT, stdout=output, stderr=subprocess.STDOUT)
        limit = time.monotonic() + 70
        try:
            while process.poll() is None and time.monotonic() < limit:
                for name, operation in (
                    ("release", "release"),
                    ("final-tick", "release"),
                    ("revoke", "revoke"),
                ):
                    marker = evidence / (name + "-request.json")
                    if marker.exists() and name not in handled:
                        request = json.loads(marker.read_text())
                        result = service.command(operation, request["now_ms"])
                        atomic_json(evidence / (name + "-done.json"), result)
                        handled.add(name)
                time.sleep(0.01)
            assert process.poll() is not None, "Core SDK process timed out"
            assert process.returncode == 0, (evidence / (phase + "-sdk.log")).read_text(
                encoding="utf-8"
            )[-5000:]
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(10)


def raw_boundaries(service: ServiceProcess) -> None:
    with Peer(tuple(service.ready["address"])) as peer:
        peer.login("alice")
        for invalid in (-1, 1, 60, 300, True, False, None, "86400", 86400.5, [], {}):
            time.sleep(0.22)
            response = peer.request(
                MessageType.MESSAGE_SEND,
                {
                    "conversation_id": PEER,
                    "text": "Invalid raw period",
                    "scheduled_at_ms": 4102444800000,
                    "schedule_repeat_period": invalid,
                },
            )
            assert (
                response["type"] == MessageType.ERROR
                and response["payload"]["code"] == "invalid_input_payload"
            )
        for invalid_time in (True, "4102444800000", None, -1):
            time.sleep(0.22)
            response = peer.request(
                MessageType.MESSAGE_SEND,
                {
                    "conversation_id": PEER,
                    "text": "Invalid raw time",
                    "scheduled_at_ms": invalid_time,
                    "schedule_repeat_period": 86400,
                },
            )
            assert (
                response["type"] == MessageType.ERROR
                and response["payload"]["code"] == "invalid_input_payload"
            )
    with Peer(tuple(service.ready["address"])) as peer:
        peer.login("bob")
        time.sleep(0.22)
        response = peer.request(MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST, {"premium": True})
        assert (
            response["type"] == MessageType.ACCOUNT_FEATURES_RESPONSE
            and not response["payload"]["premium"]
        )
        time.sleep(0.22)
        response = peer.request(
            MessageType.MESSAGE_SEND,
            {
                "conversation_id": PEER,
                "text": "Self-grant denied",
                "scheduled_at_ms": 4102444800000,
                "schedule_repeat_period": 86400,
            },
        )
        assert (
            response["type"] == MessageType.ERROR
            and response["payload"]["code"] == "schedule_repeat_premium_required"
        )


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk-binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    assert not any(evidence.iterdir()), "Use fresh evidence; existing data is preserved"
    binary = args.sdk_binary.resolve()
    assert binary.is_file()
    service_boundaries(evidence)
    video = base64.b64decode(VIDEO_BASE64, validate=True)
    assert b"ftyp" in video[:24]
    (evidence / "animation.mp4").write_bytes(video)
    initial = int(time.time() * 1000)
    plan = {
        "clock_base_ms": initial,
        "due_ms": initial + 3600000,
        "release_ms": initial + 20 * 86400000,
        "final_tick_ms": initial + 420 * 86400000,
    }
    atomic_json(evidence / "plan.json", plan)
    state = InMemoryState(db_file=str(evidence / "service.sqlite3"))
    state.account_features["u_alice"] = {"premium": True}
    state.save_runtime_state()
    first = ServiceProcess(evidence, initial)
    try:
        run_phase(binary, "seed", evidence, first)
        raw_boundaries(first)
    finally:
        first_wire = first.stop()
        atomic_json(evidence / "first-wire.json", first_wire)
    assert not any(row["device"] == "recurring-old-server" for row in first_wire["requests"])
    assert first_wire["faults"].count("old-capability") == 2
    assert first_wire["faults"].count("malformed-real-row") == 1
    second = ServiceProcess(evidence, initial)
    try:
        run_phase(binary, "restore", evidence, second)
    finally:
        atomic_json(evidence / "second-wire.json", second.stop())
    assert first.ready["pid"] != second.ready["pid"]
    restored = InMemoryState(db_file=str(evidence / "service.sqlite3"), seed_defaults=False)
    assert restored.account_features["u_alice"]["premium"] is False
    rows = restored.conversations[PEER].messages
    assert not any(row.get("scheduled") and not row.get("deleted") for row in rows)
    delivered = [
        row
        for row in rows
        if not row.get("scheduled")
        and not row.get("deleted")
        and (
            row["text"].startswith("Recurring period ")
            or row["text"].startswith("Review recurring ")
            or row["text"].startswith("Revoke ")
        )
    ]
    assert len(delivered) == 13 and all(not row.get("schedule_repeat_period") for row in delivered)
    assert len({row["message_id"] for row in rows}) == len(rows)
    seed = json.loads((evidence / "seed.json").read_text())
    assert seed["queue"] == 9 and seed["owner_events"] == 9
    for key in ("file_id", "animation_id"):
        attachment = restored.attachments[seed[key]]
        assert attachment.storage_key and (evidence / "blobs" / attachment.storage_key).is_file()
    atomic_json(
        evidence / "verification.json",
        {
            "sdk_binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
            "distinct_service_processes": True,
            "initial_queue": 9,
            "delivered": 13,
            "final_queue": 0,
            "all_production_periods": True,
            "real_blob_reload": True,
            "owner_privacy": True,
            "old_server_preflight": True,
            "malformed_response_rejected": True,
            "typed_nonpremium_denial": True,
            "revocation_final_once": True,
            "service_boundaries": True,
        },
    )
    print(
        "Real recurring SDK/TCP/two service processes/SQLite/blob/replay/edit/delete/rights/privacy checks passed"
    )


if __name__ == "__main__":
    main()
