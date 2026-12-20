"""Original text-before-album ordering through portable Core and owned services.

Generated PNGs, typed/cache corruption and separate committed text/group ACK
loss are explicit fixtures. Native activation and live PostgreSQL remain open.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
from copy import deepcopy
import hashlib
import json
import multiprocessing
from pathlib import Path
import subprocess
import sys
import threading

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_chat_photo_album_forwards import bytes_for
from scripts.validate_chat_photo_albums import PHOTOS, send as send_album
from scripts.validate_connection_resume import Peer, drop_first_reply, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_saved_message_groups import expect
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType

PEER = "conv_alice_bob"


def serve(pipe, storage: dict, drop: str) -> None:
    app = ServerApplication(**storage)
    requests = []
    dispatch = app.dispatch

    def observed(message, **options):
        if message.get("type") in ("message_send", "message_send_formatted", "photo_album_forward_request"):
            requests.append({"kind": message["type"], "key": message["payload"]["request_id"]})
        return dispatch(message, **options)

    app.dispatch = observed
    dropped = []
    try:
        with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
            if drop:
                expected = "message_deliver" if drop == "text" else "photo_album_forward_response"
                dropped = drop_first_reply(server, lambda frame: frame.get("type") == expected, "request_id")
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            pipe.send((server.server_address[1], multiprocessing.current_process().pid))
            try:
                assert pipe.recv() == "stop"
            finally:
                server.shutdown()
                worker.join(5)
                assert not worker.is_alive()
        pipe.send({"dropped": list(dropped), "requests": requests})
    finally:
        pipe.close()


@contextmanager
def process_service(storage: dict, drop: str = ""):
    context = multiprocessing.get_context("spawn")
    parent, child = context.Pipe()
    process = context.Process(target=serve, args=(child, storage, drop))
    process.start()
    child.close()
    result = {}
    try:
        assert parent.poll(15)
        port, pid = parent.recv()
        result.update(port=port, pid=pid)
        yield result
    finally:
        if process.is_alive():
            parent.send("stop")
        process.join(10)
        assert not process.is_alive() and process.exitcode == 0
        assert parent.poll(2)
        result.update(parent.recv())
        parent.close()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--core-binary", type=Path, required=True)
    parser.add_argument("--previous-reader", type=Path)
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
        print("[ok] linked photo forward", name, flush=True)

    run("state")
    fixtures = evidence / "fixtures"
    run("emit", "emit", fixtures)
    pending = json.loads((fixtures / "linked-pending.json").read_text())
    confirmed = json.loads((fixtures / "linked-confirmed.json").read_text())

    def members(document: dict) -> list[dict]:
        return [row for room in document["conversations"] for row in room["messages"]
                if row.get("send_forward_source")]

    def comment_row(document: dict) -> dict:
        reference = members(document)[0]["send_forward_source"]["comment"]
        return next(row for room in document["conversations"] for row in room["messages"]
                    if row["message_id"] == reference["local_message_id"])

    quiet = json.loads((fixtures / "silent-linked-pending.json").read_text())
    run("valid-silent-linked-pending", "decode", fixtures / "silent-linked-pending.json", "accept")
    mutations = {}
    for document_name, document in (("audible-comment", deepcopy(quiet)), ("quiet-comment", deepcopy(pending))):
        comment_row(document)["silent"] = document_name == "quiet-comment"
        mutations["quiet-link-mismatch-" + document_name] = document
    for field, values in {
        "local_message_id": [None, "", "local_", "local_missing", "msg_canonical", "bad\0id"],
        "request_id": [None, "", "bad key", "foreign-key", 13],
        "confirmed_message_id": [None, True, "local_wrong", "bad\0id", "x" * 257, "msg_foreign"],
    }.items():
        for index, value in enumerate(values):
            document = deepcopy(pending)
            members(document)[0]["send_forward_source"]["comment"][field] = value
            mutations[f"bad-{field}-{index}"] = document
    for name, value in (("null", None), ("array", []), ("text", "wrong"), ("empty", {})):
        document = deepcopy(pending)
        members(document)[0]["send_forward_source"]["comment"] = value
        mutations["bad-comment-" + name] = document
    for field in ("local_message_id", "request_id", "confirmed_message_id"):
        document = deepcopy(pending)
        del members(document)[0]["send_forward_source"]["comment"][field]
        mutations["missing-" + field] = document
    document = deepcopy(pending)
    members(document)[0]["send_forward_source"]["comment"]["extra"] = True
    mutations["extra-comment-field"] = document
    document = deepcopy(pending)
    del members(document)[0]["send_forward_source"]["comment"]
    mutations["partial-link"] = document
    document = deepcopy(pending)
    reference = members(document)[0]["send_forward_source"]["comment"]
    reference["request_id"] = members(document)[0]["send_request_id"]
    mutations["group-text-key-collision"] = document
    for field, value in (("sender_user_id", "u_bob"), ("conversation_id", "foreign"),
                         ("send_request_id", "replaced-text-key"), ("attachment_id", "pending")):
        document = deepcopy(pending)
        comment_row(document)[field] = value
        mutations["bad-text-" + field] = document
    document = deepcopy(pending)
    original_id = comment_row(document)["message_id"]
    for room in document["conversations"]:
        room["messages"] = [row for row in room["messages"] if row["message_id"] != original_id]
    mutations["orphan-unconfirmed-link"] = document
    document = deepcopy(confirmed)
    comment = deepcopy(comment_row(pending))
    next(room for room in document["conversations"] if room["conversation_id"] == PEER)["messages"].append(comment)
    mutations["confirmed-with-original-placeholder"] = document
    document = deepcopy(confirmed)
    comment = deepcopy(comment_row(pending))
    comment["message_id"] = "local_replaced_original"
    next(room for room in document["conversations"] if room["conversation_id"] == PEER)["messages"].append(comment)
    mutations["confirmed-reused-text-key"] = document
    document = deepcopy(confirmed)
    members(document)[0]["send_forward_source"]["comment"]["confirmed_message_id"] = ""
    mutations["partial-confirmation"] = document
    for name, document in mutations.items():
        path = fixtures / (name + ".json")
        path.write_text(json.dumps(document), encoding="utf-8")
        before = path.read_bytes()
        run(name, "decode", path, "reject")
        assert path.read_bytes() == before
    for name in ("linked-pending", "linked-confirmed", "unlinked", "settled"):
        path = fixtures / (name + ".json")
        run("valid-" + name, "decode", path, "accept")
        if args.previous_reader:
            run("previous-" + name, "decode", path,
                "reject" if name.startswith("linked-") else "accept",
                executable=args.previous_reader.resolve())

    photos = []
    for index, photo in enumerate(PHOTOS):
        path = evidence / f"photo-{index}.png"
        path.write_bytes(photo[1])
        photos.append(path)
    configurations = [
        ("direct-two", 2, False, False, "", ""),
        ("direct-ten", 10, False, False, "", ""),
        ("direct-author", 2, True, False, "", ""),
        ("direct-captions", 2, True, True, "", ""),
        ("text-drop-edit", 2, False, False, "text", "comment-edit"),
        ("text-drop-source-edit", 10, False, False, "text", "source-edit"),
        ("group-drop-edit", 2, False, False, "group", "comment-edit"),
        ("group-drop-source-delete", 10, False, False, "group", "source-delete"),
        ("group-drop-partial", 2, True, False, "group", "partial"),
        ("group-drop-empty", 2, True, True, "group", "empty"),
        ("group-drop-comment-delete", 2, False, False, "group", "comment-delete"),
    ]
    runtime = []
    for backend in ("json", "sqlite"):
        for label, count, drop_author, drop_captions, loss, change in configurations:
            name = backend + "-" + label
            folder = evidence / name
            folder.mkdir()
            storage = {"attachment_dir": str(folder / "blobs")}
            storage["state_file" if backend == "json" else "db_file"] = str(folder / "state")
            app = ServerApplication(**storage)
            with local_server(app) as address, Peer(address) as alice:
                alice.login("alice")
                saved = open_chat(alice, alice.actor)["conversation_id"]
                source = send_album(alice, "linked-forward-source",
                                    [PHOTOS[index % 2] for index in range(count)], conversation_id=saved)
            app.drafts_service.save("u_alice", PEER, "Keep server draft")
            draft = app.drafts_service.get("u_alice", PEER)
            manifest = {"source": saved, "ids": source["message_ids"], "drop_author": drop_author,
                        "drop_media_captions": drop_captions, "visible_count": count,
                        "text_replayed": False, "group_replayed": False}
            path, cache = folder / "manifest.json", folder / "account.json"
            path.write_text(json.dumps(manifest), encoding="utf-8")
            with process_service(storage, loss) as first:
                run(name + "-create", "sdk", first["port"], loss + "-drop" if loss else "direct",
                    cache, path, *photos)
            current = ServerApplication(**storage)
            target_receipts = [value for value in current.state.message_send_receipts.values()
                               if value.conversation_id == PEER]
            text_receipt = next(value for value in target_receipts if not value.message_ids)
            groups = [value for value in target_receipts if value.message_ids]
            pids, phases = [first["pid"]], [first["requests"]]
            assert first["requests"][0]["key"] == text_receipt.request_id
            assert len(first["requests"]) == (1 if loss == "text" else 2)
            if loss:
                local = json.loads(cache.read_text())
                group_rows = members(local)
                assert len(group_rows) == count
                key = group_rows[0]["send_request_id"]
                reference = group_rows[0]["send_forward_source"]["comment"]
                assert reference["request_id"] == text_receipt.request_id
                assert bool(reference["confirmed_message_id"]) == (loss == "group")
                assert len(groups) == (0 if loss == "text" else 1)
                assert first["dropped"] == [text_receipt.request_id if loss == "text" else key]
                assert cache.read_text().count('"Original album comment"') == 1
                with local_server(current) as address, Peer(address) as alice:
                    alice.login("alice")
                    if change == "comment-edit":
                        expect(alice, MessageType.MESSAGE_EDIT,
                               {"conversation_id": PEER, "message_id": text_receipt.message_id,
                                "text": "Edited accepted comment"}, "message_edited")
                    elif change == "comment-delete":
                        expect(alice, MessageType.MESSAGE_DELETE,
                               {"conversation_id": PEER, "message_id": text_receipt.message_id}, "message_deleted")
                    elif change == "source-edit":
                        expect(alice, MessageType.MESSAGE_EDIT,
                               {"conversation_id": saved, "message_id": source["message_ids"][0],
                                "text": "Changed source caption"}, "message_edited")
                    elif change == "source-delete":
                        for identifier in source["message_ids"]:
                            expect(alice, MessageType.MESSAGE_DELETE,
                                   {"conversation_id": saved, "message_id": identifier}, "message_deleted")
                    elif change in ("partial", "empty"):
                        for identifier in groups[0].message_ids[:1] if change == "partial" else groups[0].message_ids:
                            expect(alice, MessageType.MESSAGE_DELETE,
                                   {"conversation_id": PEER, "message_id": identifier}, "message_deleted")
                before = dict(current.state.message_send_receipts)
                manifest.update(source="foreign-current-source", ids=["changed-one", "changed-two"],
                                drop_author=not drop_author, drop_media_captions=False,
                                text_replayed=loss == "text", group_replayed=loss == "group",
                                visible_count=1 if change == "partial" else 0 if change == "empty" else count)
                path.write_text(json.dumps(manifest), encoding="utf-8")
                with process_service(storage) as second:
                    run(name + "-resume", "sdk", second["port"], "resume", cache, path, *photos)
                pids.append(second["pid"])
                phases.append(second["requests"])
                expected = ([{"kind": first["requests"][0]["kind"], "key": text_receipt.request_id}]
                            if loss == "text" else [])
                expected.append({"kind": "photo_album_forward_request", "key": key})
                assert second["requests"] == expected and len(set(pids)) == 2
                current = ServerApplication(**storage)
                assert all(current.state.message_send_receipts[identity] == value for identity, value in before.items())
                assert len(current.state.message_send_receipts) == len(before) + (1 if loss == "text" else 0)
                groups = [value for value in current.state.message_send_receipts.values()
                          if value.conversation_id == PEER and value.message_ids]
            else:
                assert not first["dropped"] and len(groups) == 1
            assert len(groups) == 1 and len(groups[0].message_ids) == count
            cached = json.loads(cache.read_text())
            assert not members(cached)
            room = next(room for room in cached["conversations"] if room["conversation_id"] == PEER)
            comment = next(row for row in room["messages"] if row["message_id"] == text_receipt.message_id)
            if change == "comment-edit":
                assert comment["text"] == "Edited accepted comment"
            if change == "comment-delete":
                assert comment["deleted"]
            assert current.drafts_service.get("u_alice", PEER) == draft
            with local_server(current) as address, Peer(address) as bob:
                bob.login("bob")
                for index, identifier in enumerate(groups[0].message_ids):
                    row = next(row for row in current.state.conversations[PEER].messages
                               if row["message_id"] == identifier)
                    if not row.get("deleted"):
                        assert bytes_for(bob, row) == PHOTOS[index % 2][1]
                if change == "source-edit":
                    first_group = next(row for row in current.state.conversations[PEER].messages
                                       if row["message_id"] == groups[0].message_ids[0])
                    assert first_group["text"] == "Changed source caption"
            runtime.append({"name": name, "passed": True, "pids": pids, "requests_by_phase": phases,
                            "text_id": text_receipt.message_id, "group_ids": groups[0].message_ids})
    assert hashlib.sha256(binary.read_bytes()).hexdigest() == digest
    (evidence / "proof.json").write_text(json.dumps({"passed": True, "binary_sha256": digest,
        "cases": cases, "malformed_snapshots": len(mutations), "runtime": runtime,
        "boundary": ("Portable Core/account/SDK with actual TCP/JSON/SQLite and separate text/group ACK loss. "
                     "Generated PNG/typed/cache/wire fixtures explicit; no native/livePG/full-stage acceptance.")},
        indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
