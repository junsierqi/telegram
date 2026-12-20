"""Portable original-reference album forwarding with real owned SDK/services.

Source/receipt/cache corruption, generated PNGs and committed ACK loss are
explicit fixtures. Native activation and live PostgreSQL remain separate work.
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

from scripts.validate_chat_photo_album_forwards import bytes_for, process_service
from scripts.validate_chat_photo_albums import PHOTOS, send as send_album
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_saved_message_groups import expect
from server.server.app import ServerApplication
from server.server.protocol import MessageType

PEER = "conv_alice_bob"


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--core-binary", type=Path, required=True)
    parser.add_argument("--legacy-reader", type=Path)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    binary = args.core_binary.resolve()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    cases = []

    def run(name: str, *arguments: object, executable: Path = binary) -> None:
        result = subprocess.run([str(executable), *map(str, arguments)],
                                capture_output=True, text=True, timeout=120)
        (evidence / (name + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, (name, result.stdout, result.stderr)
        cases.append({"name": name, "passed": True})
        (evidence / "completed.json").write_text(json.dumps(cases, indent=2), encoding="utf-8")
        print("[ok] portable album forward", name, flush=True)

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
        "send_album_size": [0, 1, 11, True, 2.5],
        "send_album_index": [-1, 2, True, 0.5],
        "size_bytes": [0, 0.5, 1e100, True],
        "created_at_ms": [0, 0.5, 1e100, True],
        "text": [42], "silent": [True, "true"], "scheduled": [True, "true"],
        "sender_user_id": ["u_bob"], "conversation_id": ["foreign-peer"],
        "send_body_key": ["foreign-body"], "attachment_id": ["pending", ""],
        "grouped_id": ["media_group_" + "f" * 32], "send_request_id": ["foreign-key"],
        "send_media_clear_draft": [False, True], "delivery_state": ["failed"],
        "scheduled_at_ms": [4102444800000, 0.5, True], "schedule_repeat_period": [0.5, True],
        "forwarded_from_name": [42, "Unconfirmed private name"],
        "forwarded_from_conversation_id": [42, "foreign-source"],
        "forwarded_from_sender_user_id": [42, "u_bob"],
        "forwarded_from_message_id": [42, "foreign-source-id"],
        "reply_to_message_id": [42, "msg_1"], "poll": [{}],
        "formatting": [{"spans": [{}], "blocks": []}],
        "send_forward_source": [None, [], "wrong-kind", {}, 17],
    }.items():
        for index, value in enumerate(values):
            document = deepcopy(original)
            members(document)[0][field] = value
            mutations[f"bad-{field}-{index}"] = document
    for field, values in {
        "conversation_id": [None, "", "foreign-source", "bad\0source", "x" * 129],
        "message_id": [None, "", "local_pending", "bad\0id", "x" * 257],
        "drop_author": [None, "false", True], "drop_media_captions": [None, "false", True],
    }.items():
        for index, value in enumerate(values):
            document = deepcopy(original)
            members(document)[0]["send_forward_source"][field] = value
            mutations[f"bad-source-{field}-{index}"] = document
    for field in ("conversation_id", "message_id", "drop_author", "drop_media_captions"):
        document = deepcopy(original)
        del members(document)[0]["send_forward_source"][field]
        mutations["missing-source-" + field] = document
    for field in ("send_album_size", "send_album_index", "send_forward_source", "send_request_id",
                  "conversation_id", "silent"):
        document = deepcopy(original)
        del members(document)[0][field]
        mutations["missing-" + field] = document
    document = deepcopy(original)
    members(document)[0]["send_forward_source"]["extra"] = True
    mutations["extra-source-field"] = document
    document = deepcopy(original)
    first_source_id = members(document)[0]["send_forward_source"]["message_id"]
    members(document)[1]["send_forward_source"]["message_id"] = first_source_id
    mutations["duplicate-original-source"] = document
    document = deepcopy(original)
    members(document)[1]["send_album_index"] = 0
    mutations["duplicate-index"] = document
    document = deepcopy(original)
    document["conversations"][-1]["messages"].pop()
    mutations["missing-member"] = document
    document = deepcopy(original)
    document["conversations"][-1]["messages"].reverse()
    mutations["reordered-members"] = document
    document = deepcopy(original)
    scalar = json.loads((fixtures / "scalar.json").read_text())["conversations"][0]["messages"][0]
    scalar["message_id"] = "local_colliding_scalar"
    scalar["send_request_id"] = members(document)[0]["send_request_id"]
    document["conversations"][-1]["messages"].append(scalar)
    mutations["scalar-operation-collision"] = document
    quiet = json.loads((fixtures / "silent-pending.json").read_text())
    for value in (False, None, 1, "true"):
        document = deepcopy(quiet)
        members(document)[0]["send_forward_source"]["silent"] = value
        mutations["quiet-original-type-" + str(value)] = document
    for field in ("silent", "send_forward_source"):
        document = deepcopy(quiet)
        if field == "silent":
            members(document)[0][field] = False
        else:
            del members(document)[0][field]["silent"]
        mutations["quiet-member-mismatch-" + field] = document
    run("valid-silent-pending", "decode", fixtures / "silent-pending.json", "accept")
    for name, document in mutations.items():
        path = fixtures / (name + ".json")
        path.write_text(json.dumps(document), encoding="utf-8")
        before = path.read_bytes()
        run(name, "decode", path, "reject")
        assert path.read_bytes() == before
    for name in ("pending", "canonical", "scalar"):
        path = fixtures / (name + ".json")
        run("valid-" + name, "decode", path, "accept")
        if args.legacy_reader:
            run("legacy-" + name, path, "reject" if name == "pending" else "accept",
                executable=args.legacy_reader.resolve())

    photos = []
    for index, photo in enumerate(PHOTOS):
        path = evidence / f"photo-{index}.png"
        path.write_bytes(photo[1])
        photos.append(path)
    runtime = []
    for backend in ("json", "sqlite"):
        configurations = [("direct-two", 2, False, False, "direct"),
                          ("direct-ten", 10, False, False, "direct"),
                          ("direct-author", 2, True, False, "direct"),
                          ("direct-captions", 2, True, True, "direct"),
                          ("restart-source-delete", 2, False, False, "source-delete"),
                          ("restart-edit", 10, False, False, "edit"),
                          ("restart-partial", 2, True, False, "partial"),
                          ("restart-empty", 2, True, True, "empty"),
                          ("restart-captions-edit", 2, True, True, "edit")]
        for label, count, drop_author, drop_captions, scenario in configurations:
            name = backend + "-" + label
            folder = evidence / name
            folder.mkdir()
            storage = {"attachment_dir": str(folder / "blobs")}
            storage["state_file" if backend == "json" else "db_file"] = str(folder / "state")
            app = ServerApplication(**storage)
            with local_server(app) as address, Peer(address) as alice:
                alice.login("alice")
                saved = open_chat(alice, alice.actor)["conversation_id"]
                source = send_album(alice, "owned-forward-outbox-source",
                                    [PHOTOS[index % 2] for index in range(count)], conversation_id=saved)
            app.drafts_service.save("u_alice", PEER, "Keep server draft")
            draft = app.drafts_service.get("u_alice", PEER)
            manifest = {"source": saved, "target": PEER, "ids": source["message_ids"],
                        "drop_author": drop_author, "drop_media_captions": drop_captions,
                        "visible_count": count}
            path, cache = folder / "manifest.json", folder / "account.json"
            path.write_text(json.dumps(manifest), encoding="utf-8")
            pids = []
            with process_service(storage, scenario != "direct") as first:
                run(name + "-create", "sdk", first["address"][1],
                    "direct" if scenario == "direct" else "create-drop", cache, path, *photos)
                pids.append(first["pid"])
            current = ServerApplication(**storage)
            receipt = next(value for value in current.state.message_send_receipts.values()
                           if value.conversation_id == PEER)
            if scenario != "direct":
                assert first["dropped"] == [receipt.request_id]
                pending = members(json.loads(cache.read_text()))
                assert len(pending) == count and all(row["delivery_state"] == "failed" for row in pending)
                assert all(row["send_request_id"] == receipt.request_id and "send_body_key" not in row
                           for row in pending)
                assert [row["send_forward_source"]["message_id"] for row in pending] == source["message_ids"]
                assert all(base64.b64encode(photo[1]).decode() not in cache.read_text() for photo in PHOTOS)
                with local_server(current) as address, Peer(address) as alice:
                    alice.login("alice")
                    if scenario == "source-delete":
                        for identifier in source["message_ids"]:
                            expect(alice, MessageType.MESSAGE_DELETE,
                                   {"conversation_id": saved, "message_id": identifier}, "message_deleted")
                    elif scenario == "edit":
                        expect(alice, MessageType.MESSAGE_EDIT,
                               {"conversation_id": PEER, "message_id": receipt.message_ids[0],
                                "text": "Current recipient caption"}, "message_edited")
                    else:
                        for identifier in receipt.message_ids[:1] if scenario == "partial" else receipt.message_ids:
                            expect(alice, MessageType.MESSAGE_DELETE,
                                   {"conversation_id": PEER, "message_id": identifier}, "message_deleted")
                visible = [row for row in current.state.conversations[PEER].messages
                           if row["message_id"] in receipt.message_ids and not row.get("deleted")]
                manifest.update(source="foreign-current-source", ids=["changed-current-one", "changed-current-two"],
                                drop_author=not drop_author, drop_media_captions=False,
                                visible_count=len(visible))
                path.write_text(json.dumps(manifest), encoding="utf-8")
                before = dict(current.state.message_send_receipts)
                with process_service(storage) as second:
                    run(name + "-resume", "sdk", second["address"][1], "resume", cache, path, *photos)
                    pids.append(second["pid"])
                current = ServerApplication(**storage)
                assert current.state.message_send_receipts == before and len(set(pids)) == 2
            cached = json.loads(cache.read_text())
            assert not members(cached)
            target = next(room for room in cached["conversations"] if room["conversation_id"] == PEER)
            live = [row for row in target["messages"]
                    if row["message_id"] in receipt.message_ids and not row.get("deleted")]
            expected_count = 1 if scenario == "partial" else 0 if scenario == "empty" else count
            assert len(live) == expected_count
            assert all(sum(row["message_id"] == identifier for row in target["messages"]) <= 1
                       for identifier in receipt.message_ids)
            if scenario == "edit":
                first_live = next(row for row in live if row["message_id"] == receipt.message_ids[0])
                assert first_live["text"] == "Current recipient caption"
            assert current.drafts_service.get("u_alice", PEER) == draft
            with local_server(current) as address, Peer(address) as bob:
                bob.login("bob")
                for index, identifier in enumerate(receipt.message_ids):
                    row = next(row for row in current.state.conversations[PEER].messages
                               if row["message_id"] == identifier)
                    if not row.get("deleted"):
                        assert bytes_for(bob, row) == PHOTOS[index % 2][1]
            runtime.append({"name": name, "passed": True, "pids": pids,
                            "full_ids": receipt.message_ids, "visible_count": expected_count})
    assert hashlib.sha256(binary.read_bytes()).hexdigest() == digest
    (evidence / "proof.json").write_text(json.dumps({"passed": True, "binary_sha256": digest,
        "cases": cases, "malformed_snapshots": len(mutations), "runtime": runtime,
        "boundary": ("Qt-free portable Core/account/SDK and real TCP/JSON/SQLite/new processes. "
                     "Explicit source/receipt/cache/PNG/ACK fixtures; "
                     "no native/livePG/full-feature/stage acceptance.")}, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
