"""Exercise original forwarding through owned durable scheduled services."""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import sys
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_desktop_photo_album_forward import PHOTOS, open_chat
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.message_sends import forward_intent_fingerprint, intent_fingerprint
from server.server.protocol import MessageType

TARGET = "conv_alice_bob"


def expect(peer: Peer, kind: MessageType, payload: dict, response: str) -> dict:
    result = peer.request(kind, payload)
    assert result["type"] == response, result
    return result["payload"]


def history(peer: Peer) -> list[dict]:
    result = expect(peer, MessageType.CONVERSATION_SYNC, {"conversation_ids": [TARGET]}, "conversation_sync")
    return next(room["messages"] for room in result["conversations"] if room["conversation_id"] == TARGET)


def queue(peer: Peer) -> list[dict]:
    return expect(peer, MessageType.SCHEDULED_MESSAGES_LIST_REQUEST,
        {"conversation_id": TARGET}, "scheduled_messages_response")["messages"]


def api_checks(records: list[dict]) -> None:
    legacy = {"operation": "message_forward", "source_conversation_id": "source",
        "source_message_id": "message", "target_conversation_id": TARGET,
        "drop_author": False, "drop_media_captions": False}
    assert forward_intent_fingerprint("source", "message", TARGET, False, False) == intent_fingerprint(legacy)
    assert forward_intent_fingerprint("source", "message", TARGET, False, False, False, 0) == intent_fingerprint(legacy)
    for backend in ("json", "sqlite"):
        with tempfile.TemporaryDirectory(prefix="scheduled-original-" + backend + "-") as temporary:
            root = Path(temporary)
            storage = {"state_file": str(root / "state.json")} if backend == "json" else {"db_file": str(root / "state.sqlite")}
            offset = [0.0]
            clock = lambda: time.time() + offset[0]
            app = ServerApplication(clock=clock, **storage)
            app.chat_service._now_ms = lambda: int(clock() * 1000)
            originals = []
            with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                features = expect(alice, MessageType.ACCOUNT_FEATURES_GET_REQUEST, {}, "account_features_response")
                assert features["message_forward_schedule_supported"] is True
                source = open_chat(alice, alice.actor)["conversation_id"]
                text = expect(alice, MessageType.MESSAGE_SEND, {"conversation_id": source,
                    "text": "Original scheduled text"}, "message_deliver")
                photo = upload_document(alice, conversation_id=source, filename="scheduled-source.png",
                    mime_type="image/png", contents=PHOTOS[0][1], caption="Original photo caption")
                baseline = {row["message_id"] for row in history(bob)}
                due = int(clock() * 1000) + 60_000
                for name, original, silent, drop in (("text", text, False, False),
                        ("quiet-text", text, True, False), ("photo", photo, False, False),
                        ("caption", photo, True, True)):
                    request = {"source_conversation_id": source, "source_message_id": original["message_id"],
                        "target_conversation_id": TARGET, "request_id": "scheduled.api." + name,
                        "silent": silent, "drop_author": drop, "drop_media_captions": drop,
                        "scheduled_at_ms": due}
                    result = expect(alice, MessageType.MESSAGE_FORWARD, request, "message_deliver")
                    assert result["scheduled"] and result["scheduled_at_ms"] == due
                    assert result["created_at_ms"] == due and result["silent"] == silent and not result["replayed"]
                    assert result["text"] == ("" if drop else original["text"])
                    assert result["attachment_id"] == original.get("attachment_id", "")
                    assert bool(result["forwarded_from_message_id"]) != drop
                    replay = expect(alice, MessageType.MESSAGE_FORWARD, request, "message_deliver")
                    assert replay["replayed"] and replay["message_id"] == result["message_id"]
                    assert {row["message_id"] for row in history(bob)} == baseline
                    originals.append((request, result))
                    records.append({"backend": backend, "case": name, "message_id": result["message_id"],
                        "queued_only": True, "original_replay_once": True})
                assert {row["message_id"] for row in queue(alice)} == {row[1]["message_id"] for row in originals}
                for index, invalid in enumerate((True, 1.5, "123", -1, int(clock() * 1000) - 1,
                        253_402_300_800_000)):
                    request = {**originals[0][0], "request_id": "scheduled.invalid." + str(index),
                        "scheduled_at_ms": invalid}
                    expect(alice, MessageType.MESSAGE_FORWARD, request, "error")
                    records.append({"backend": backend, "case": "invalid-time-" + str(index), "rejected": True})
                expect(alice, MessageType.MESSAGE_FORWARD,
                    {**originals[0][0], "scheduled_at_ms": due + 1000}, "error")
                expect(alice, MessageType.MESSAGE_FORWARD,
                    {**originals[0][0], "request_id": "scheduled.foreign.target", "target_conversation_id": "unknown"},
                    "error")
                bob_source = open_chat(bob, bob.actor)["conversation_id"]
                bob_text = expect(bob, MessageType.MESSAGE_SEND, {"conversation_id": bob_source,
                    "text": "Private Bob source"}, "message_deliver")
                expect(alice, MessageType.MESSAGE_FORWARD, {**originals[0][0],
                    "request_id": "scheduled.foreign.source", "source_conversation_id": bob_source,
                    "source_message_id": bob_text["message_id"]}, "error")
                new_due = due + 10_000
                expect(alice, MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST,
                    {"conversation_id": TARGET, "message_id": originals[0][1]["message_id"],
                        "scheduled_at_ms": new_due}, "message_deliver")
                current = expect(alice, MessageType.MESSAGE_FORWARD, originals[0][0], "message_deliver")
                assert current["replayed"] and current["scheduled_at_ms"] == new_due
                removed_id = originals[1][1]["message_id"]
                expect(alice, MessageType.MESSAGE_DELETE,
                    {"conversation_id": TARGET, "message_id": removed_id}, "message_deleted")
                expect(alice, MessageType.MESSAGE_FORWARD, originals[1][0], "error")
                assert {row["message_id"] for row in history(bob)} == baseline
                records.append({"backend": backend, "case": "current-reschedule-delete-and-authority",
                    "original_changed_time_conflicts": True, "reschedule_is_current": True,
                    "deleted_copy_not_resurrected": True, "foreign_source_target_rejected": True})
            del app
            restored = ServerApplication(clock=clock, **storage)
            restored.chat_service._now_ms = lambda: int(clock() * 1000)
            with local_server(restored) as address, Peer(address) as alice, Peer(address) as bob:
                alice.login("alice")
                bob.login("bob")
                expected = {row[1]["message_id"] for row in originals} - {removed_id}
                assert {row["message_id"] for row in queue(alice)} == expected
                assert {row["message_id"] for row in history(bob)} == baseline
                offset[0] = 90.0
                deadline = time.monotonic() + 5
                while queue(alice) and time.monotonic() < deadline:
                    time.sleep(0.05)
                assert not queue(alice)
                delivered = [row for row in history(bob) if row["message_id"] not in baseline]
                assert {row["message_id"] for row in delivered} == expected and len(delivered) == len(expected)
                for request, original in originals:
                    response = alice.request(MessageType.MESSAGE_FORWARD, request)
                    if original["message_id"] == removed_id:
                        assert response["type"] == "error", response
                    else:
                        assert response["type"] == "message_deliver", response
                        result = response["payload"]
                        assert result["replayed"] and not result["scheduled"] and not result["scheduled_at_ms"]
                        assert result["message_id"] == original["message_id"]
                assert len(history(bob)) == len(baseline) + len(expected)
                records.append({"backend": backend, "case": "durable-restart-maintenance-release",
                    "controlled_clock_offset_seconds": 90, "real_maintain_loop": True,
                    "exact_once_delivered": sorted(expected), "late_original_replay_current": True})
    with local_server(ServerApplication()) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")
        source = open_chat(alice, alice.actor)["conversation_id"]
        original = expect(alice, MessageType.MESSAGE_SEND, {"conversation_id": source,
            "text": "Wall clock scheduled original"}, "message_deliver")
        baseline = {row["message_id"] for row in history(bob)}
        due = int(time.time() * 1000) + 1500
        result = expect(alice, MessageType.MESSAGE_FORWARD, {"source_conversation_id": source,
            "source_message_id": original["message_id"], "target_conversation_id": TARGET,
            "request_id": "scheduled.wall.clock", "scheduled_at_ms": due}, "message_deliver")
        assert result["scheduled"] and {row["message_id"] for row in history(bob)} == baseline
        deadline = time.monotonic() + 5
        while queue(alice) and time.monotonic() < deadline:
            time.sleep(0.05)
        assert not queue(alice)
        copies = [row for row in history(bob) if row["message_id"] not in baseline]
        assert len(copies) == 1 and copies[0]["message_id"] == result["message_id"]
        records.append({"case": "real-wall-clock-maintenance-release", "one_delivery": True,
            "time_fixture": False})


def sdk_checks(binary: Path, folder: Path, records: list[dict]) -> None:
    binary = binary.resolve()
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    modes = ("text", "quiet-text", "photo", "caption", "lost-ack", "lost-after-due",
        "rescheduled", "removed", "target-revoked", "changed-intent", "old-capability")
    malformed = ("scheduled-type", "fractional-date", "fractional-created", "negative-date",
        "incoherent-state", "repeat-type")
    scenarios = [(mode, "") for mode in modes] + [("malformed-temporal", variant) for variant in malformed]
    for backend in ("json", "sqlite"):
        for mode, variant in scenarios:
            case = mode + ("-" + variant if variant else "")
            evidence = folder / "sdk" / backend / case
            evidence.mkdir(parents=True)
            with tempfile.TemporaryDirectory(prefix="scheduled-sdk-") as temporary:
                root = Path(temporary)
                storage = {"state_file": str(root / "state.json")} if backend == "json" else {"db_file": str(root / "state.sqlite")}
                offset = [0.0]
                clock = lambda: time.time() + offset[0]
                app = ServerApplication(clock=clock, **storage)
                app.chat_service._now_ms = lambda: int(clock() * 1000)
                original_dispatch = app.dispatch
                observed = {"forwards": [], "corruptions": [], "feature_refusals": 0}

                def dispatch(message, **options):
                    response = original_dispatch(message, **options)
                    kind = message.get("type")
                    if kind == MessageType.ACCOUNT_FEATURES_GET_REQUEST and mode == "old-capability":
                        response = deepcopy(response)
                        response["payload"]["message_forward_schedule_supported"] = False
                        observed["feature_refusals"] += 1
                    if kind != MessageType.MESSAGE_FORWARD:
                        return response
                    record = {"request": deepcopy(message["payload"]), "actual_response": deepcopy(response["payload"]),
                        "response_type": response["type"]}
                    observed["forwards"].append(record)
                    if response["type"] == "message_deliver" and not response["payload"]["replayed"]:
                        if mode == "lost-after-due":
                            offset[0] = 90.0
                        if mode == "malformed-temporal" and not observed["corruptions"]:
                            response = deepcopy(response)
                            payload = response["payload"]
                            if variant == "scheduled-type":
                                payload["scheduled"] = "true"
                            elif variant == "fractional-date":
                                payload["scheduled_at_ms"] += 0.5
                            elif variant == "fractional-created":
                                payload["created_at_ms"] += 0.5
                            elif variant == "negative-date":
                                payload["scheduled_at_ms"] = -1
                            elif variant == "incoherent-state":
                                payload["scheduled"] = False
                            else:
                                payload["schedule_repeat_period"] = "0"
                            observed["corruptions"].append(variant)
                            record["wire_response"] = deepcopy(payload)
                    return response

                app.dispatch = dispatch
                dropped = []

                def configure(server):
                    nonlocal dropped
                    if mode in ("lost-ack", "lost-after-due"):
                        dropped = drop_first_reply(server,
                            lambda response: response.get("type") == "message_deliver"
                                and "source_message_id" in response.get("payload", {})
                                and not response["payload"].get("replayed", False), "request_id")

                with local_server(app, configure=configure) as address, Peer(address) as alice, Peer(address) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    source = open_chat(alice, alice.actor)["conversation_id"]
                    target = TARGET
                    if mode == "target-revoked":
                        target = expect(bob, MessageType.CONVERSATION_CREATE, {"peer_kind": "group",
                            "title": "Owned scheduled authority", "participant_user_ids": ["u_alice", "u_bob"]},
                            "conversation_updated")["conversation_id"]
                    if mode in ("photo", "caption"):
                        seeded = upload_document(alice, conversation_id=source, filename="scheduled-sdk.png",
                            mime_type="image/png", contents=PHOTOS[0][1], caption="Original SDK photo caption")
                    else:
                        seeded = expect(alice, MessageType.MESSAGE_SEND, {"conversation_id": source,
                            "text": "Original SDK scheduled text"}, "message_deliver")

                    def target_history(peer):
                        sync = expect(peer, MessageType.CONVERSATION_SYNC,
                            {"conversation_ids": [target]}, "conversation_sync")
                        return next(room["messages"] for room in sync["conversations"]
                            if room["conversation_id"] == target)

                    baseline = {row["message_id"] for row in target_history(bob)}
                    due = int(clock() * 1000) + 60_000
                    command = [str(binary), str(address[1]), source, seeded["message_id"], target,
                        str(due), mode, str(root / "core-original.json")]
                    with (evidence / "sdk.log").open("w", encoding="utf-8") as stream:
                        result = subprocess.run(command, cwd=ROOT, stdout=stream, stderr=subprocess.STDOUT, timeout=45)
                    observed["dropped_request_ids"] = list(dropped)
                    (evidence / "observed.json").write_bytes(json.dumps(observed, indent=2).encode("utf-8"))
                    assert result.returncode == 0, (case, (evidence / "sdk.log").read_text())
                    for suffix in ("", ".original", ".failed"):
                        cache = root / ("core-original.json" + suffix)
                        if cache.exists():
                            (evidence / cache.name).write_bytes(cache.read_bytes())
                    forwards = observed["forwards"]
                    if mode == "old-capability":
                        assert not forwards and observed["feature_refusals"]
                        assert {row["message_id"] for row in target_history(bob)} == baseline
                        records.append({"backend": backend, "case": "sdk-" + case, "exit": 0,
                            "forward_dispatches": 0, "binary_sha256": digest})
                        continue
                    requests = [row["request"] for row in forwards]
                    assert len({row["request_id"] for row in requests}) == 1
                    assert all(row["source_message_id"] == seeded["message_id"]
                        and row["target_conversation_id"] == target for row in requests)
                    assert all(row["scheduled_at_ms"] == due or (mode == "changed-intent"
                        and row["scheduled_at_ms"] == due + 1) for row in requests)
                    committed = [row["actual_response"] for row in forwards
                        if row["response_type"] == "message_deliver"]
                    assert len({row["message_id"] for row in committed}) == 1
                    assert sum(not row["replayed"] for row in committed) == 1
                    canonical = committed[0]["message_id"]
                    visible = {row["message_id"] for row in target_history(bob)} - baseline
                    assert visible == ({canonical} if mode == "lost-after-due" else set())
                    if mode in ("lost-ack", "lost-after-due"):
                        assert len(dropped) == 1 and len(requests) == 2 and requests[0] == requests[1]
                        assert dropped == [requests[0]["request_id"]]
                    if mode == "malformed-temporal":
                        assert observed["corruptions"] == [variant]
                        assert len(requests) == 2 and requests[0] == requests[1]
                restored = ServerApplication(clock=clock, **storage)
                restored.chat_service._now_ms = lambda: int(clock() * 1000)
                with local_server(restored) as address, Peer(address) as alice, Peer(address) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    if mode == "target-revoked":
                        expect(alice, MessageType.SCHEDULED_MESSAGES_LIST_REQUEST,
                            {"conversation_id": target}, "error")
                    else:
                        queued = expect(alice, MessageType.SCHEDULED_MESSAGES_LIST_REQUEST,
                            {"conversation_id": target}, "scheduled_messages_response")["messages"]
                        expected_queue = set() if mode in ("removed", "lost-after-due") else {canonical}
                        assert {row["message_id"] for row in queued} == expected_queue
                    offset[0] = 90.0
                    deadline = time.monotonic() + 5
                    expected_ids = set() if mode in ("removed", "target-revoked") else {canonical}
                    not_before = time.monotonic() + 1 if not expected_ids else 0
                    while time.monotonic() < deadline:
                        sync = expect(bob, MessageType.CONVERSATION_SYNC,
                            {"conversation_ids": [target]}, "conversation_sync")
                        room = next(row for row in sync["conversations"] if row["conversation_id"] == target)
                        copies = [row for row in room["messages"] if row["message_id"] not in baseline]
                        if {row["message_id"] for row in copies} == expected_ids and time.monotonic() >= not_before:
                            break
                        time.sleep(0.05)
                    assert {row["message_id"] for row in copies} == expected_ids and len(copies) == len(expected_ids)
                    if copies:
                        copy = copies[0]
                        assert copy["silent"] == (mode in ("quiet-text", "caption"))
                        assert copy["text"] == ("" if mode == "caption" else seeded["text"])
                        assert copy["attachment_id"] == seeded.get("attachment_id", "")
                        if copy["attachment_id"]:
                            body = expect(bob, MessageType.ATTACHMENT_FETCH_REQUEST,
                                {"attachment_id": copy["attachment_id"]}, "attachment_fetch_response")
                            assert base64.b64decode(body["content_b64"]) == PHOTOS[0][1]
                assert hashlib.sha256(binary.read_bytes()).hexdigest() == digest
                records.append({"backend": backend, "case": "sdk-" + case, "exit": 0,
                    "original_request_id": requests[0]["request_id"], "forward_dispatches": len(requests),
                    "canonical_ids": sorted(expected_ids), "restart_and_actual_maintain": True,
                    "declared_clock_offset_seconds": 90, "binary_sha256": digest})


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--api-only", action="store_true")
    parser.add_argument("--sdk-binary", type=Path)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    if args.api_only and args.sdk_binary:
        parser.error("--api-only cannot include --sdk-binary")
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    records = []
    try:
        api_checks(records)
        if args.sdk_binary:
            sdk_checks(args.sdk_binary, args.evidence_dir, records)
    except Exception as error:
        (args.evidence_dir / "proof.json").write_bytes(json.dumps({"passed": False,
            "completed": records, "error": str(error)}, indent=2).encode("utf-8"))
        raise
    proof = {"passed": True, "validation_type": "real-product-path", "cases": records,
        "fixtures": "Owned temporary JSON/SQLite/TCP, generated photo, explicit90s clock offset plus separate real-wall-clock control; SDK only when its binary was supplied, no native acceptance.",
        "sdk_binary_supplied": bool(args.sdk_binary)}
    (args.evidence_dir / "proof.json").write_bytes(json.dumps(proof, indent=2).encode("utf-8"))
    print("Scheduled original API checks passed", len(records), flush=True)


if __name__ == "__main__":
    main()
