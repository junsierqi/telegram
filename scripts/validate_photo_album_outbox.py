"""Portable album metadata checks; PNG inputs and interrupted settlement are explicit fixtures.

The real compiled Core/SDK uses owned TCP services and actual JSON/SQLite process
restarts. Protected frontend body storage and native UI acceptance are separate.
"""
from __future__ import annotations

import argparse
import base64
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_message_send_idempotency import process_service
from scripts.validate_template_photo_batch import PHOTOS
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--core-binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--legacy-reader", type=Path)
    args = parser.parse_args()
    binary = args.core_binary.resolve()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    cases = []

    def run(name: str, *arguments: object, executable: Path = binary) -> None:
        result = subprocess.run([str(executable), *map(str, arguments)],
                                capture_output=True, text=True, timeout=120)
        (evidence / f"{name}.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (name, result.stdout, result.stderr)
        cases.append(name)

    run("state")
    fixtures = evidence / "fixtures"
    run("emit", "emit", fixtures)
    original = json.loads((fixtures / "pending.json").read_text())

    def members(value: dict) -> list[dict]:
        return [message for room in value["conversations"] for message in room["messages"]
                if message.get("send_album_size")]

    assert len(members(original)) == 2
    mutations = {}
    for field, values in {
        "send_album_size": [1, 11, True, 2.5],
        "send_album_index": [-1, 2, True, 0.5],
        "size_bytes": [0, 0.5, 1e100, True],
        "created_at_ms": [0, 0.5, 1e100, True],
        "text": [42], "silent": ["true"], "scheduled": ["true"],
        "sender_user_id": ["u_bob"], "conversation_id": ["foreign-peer"],
        "send_body_key": ["foreign-body"], "grouped_id": ["media_group_" + "f" * 32],
        "send_request_id": ["foreign-key"], "send_media_clear_draft": [True],
        "delivery_state": ["failed"], "scheduled_at_ms": [4102444800000, 0.5, True],
        "schedule_repeat_period": [0.5, True], "forwarded_from_name": [42],
        "forwarded_from_conversation_id": [42], "forwarded_from_sender_user_id": [42],
        "forwarded_from_message_id": [42], "reply_to_message_id": [42],
        "poll": [{}], "formatting": [{"spans": [{}], "blocks": []}],
    }.items():
        for index, value in enumerate(values):
            document = deepcopy(original)
            members(document)[0][field] = value
            mutations[f"bad-{field}-{index}"] = document
    for field in ("send_album_size", "send_album_index", "send_media_clear_draft"):
        document = deepcopy(original)
        del members(document)[0][field]
        mutations[f"missing-{field}"] = document
    document = deepcopy(original)
    members(document)[1]["send_album_index"] = 0
    mutations["duplicate-index"] = document
    document = deepcopy(original)
    document["conversations"][0]["messages"].pop()
    mutations["missing-member"] = document
    document = deepcopy(original)
    document["conversations"][0]["messages"].reverse()
    mutations["reordered-members"] = document
    document = deepcopy(original)
    scalar = json.loads((fixtures / "scalar.json").read_text())["conversations"][0]["messages"][0]
    scalar["message_id"] = "local_foreign_scalar"
    scalar["send_request_id"] = scalar["send_body_key"] = members(document)[0]["send_request_id"]
    document["conversations"][0]["messages"].append(scalar)
    mutations["scalar-operation-collision"] = document
    for name, document in mutations.items():
        path = fixtures / f"{name}.json"
        path.write_text(json.dumps(document), encoding="utf-8")
        before = path.read_bytes()
        run(name, "decode", path, "reject")
        assert path.read_bytes() == before
    for name in ("pending", "scalar", "canonical"):
        run(f"valid-{name}", "decode", fixtures / f"{name}.json", "accept")
        if args.legacy_reader:
            run(f"legacy-{name}", fixtures / f"{name}.json",
                "reject" if name == "pending" else "accept", executable=args.legacy_reader.resolve())

    photos = []
    for index, photo in enumerate(PHOTOS):
        path = evidence / f"photo-{index}.png"
        path.write_bytes(photo[1])
        photos.append(path)

    def verify_delivery(address: tuple[str, int], identifiers: tuple[str, ...]) -> None:
        with Peer(address) as bob:
            bob.login("bob")
            response = bob.request(MessageType.CONVERSATION_SYNC, {"conversation_ids": ["conv_alice_bob"]})
            assert response["type"] == "conversation_sync", response
            room = next(item for item in response["payload"]["conversations"]
                        if item["conversation_id"] == "conv_alice_bob")
            rows = [item for item in room["messages"] if item["message_id"] in identifiers]
            assert [item["message_id"] for item in rows] == list(identifiers)
            assert len({item["grouped_id"] for item in rows}) == 1
            for index, row in enumerate(rows):
                assert row["text"] == ("First" if index % 2 == 0 else "Second")
                assert row["silent"] and row["reply_to_message_id"] == "msg_1"
                fetched = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST,
                                      {"attachment_id": row["attachment_id"]})
                assert fetched["type"] == "attachment_fetch_response", fetched
                assert base64.b64decode(fetched["payload"]["content_b64"], validate=True) == PHOTOS[index % 2][1]

    for mode in ("normal", "ten"):
        app = ServerApplication(state_file=str(evidence / f"{mode}-state.json"),
                                attachment_dir=str(evidence / f"{mode}-blobs"))
        with local_server(app) as address:
            run(mode, "sdk", address[1], mode, *photos, evidence / f"{mode}-cache.json")
            verify_delivery(address, list(app.state.message_send_receipts.values())[0].message_ids)
        receipts = list(app.state.message_send_receipts.values())
        assert len(receipts) == 1 and len(receipts[0].message_ids) == (10 if mode == "ten" else 2)

    restarts = []
    for kind in ("json", "sqlite"):
        storage = {"state_file": str(evidence / "restart-state.json")} if kind == "json" else {
            "db_file": str(evidence / "restart-state.sqlite3")}
        storage["attachment_dir"] = str(evidence / f"restart-{kind}-blobs")
        cache = evidence / f"restart-{kind}-cache.json"
        with process_service(storage) as (address, first_pid, _):
            run(f"stage-{kind}", "sdk", address[1], "stage", *photos, cache)
        first = ServerApplication(**storage)
        receipt = list(first.state.message_send_receipts.values())
        assert len(receipt) == 1 and len(receipt[0].message_ids) == 2
        with process_service(storage) as (address, second_pid, _):
            run(f"resume-{kind}", "sdk", address[1], "resume", *photos, cache)
            verify_delivery(address, receipt[0].message_ids)
        second = ServerApplication(**storage)
        assert first_pid != second_pid and list(second.state.message_send_receipts.values()) == receipt
        restarts.append({"storage": kind, "first_pid": first_pid, "second_pid": second_pid,
                         "message_ids": receipt[0].message_ids})
    proof = {"passed": True, "cases": cases, "malformed_cache_cases": len(mutations),
             "process_restarts": restarts, "binary": str(binary),
             "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
             "boundary": "Portable metadata and explicit PNG fixtures; no protected frontend body or GUI acceptance."}
    (evidence / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
    print(json.dumps(proof), flush=True)


if __name__ == "__main__":
    main()
