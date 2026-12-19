"""Exercise original scalar reference Core/account/SDK recovery with real services.

Owned source data, strict snapshot mutations and one precisely lost committed
reply are fixtures. Actual SDK, account settlement, JSON/SQLite receipts and
current service authorization supply product outcomes. Native mixed UI is next.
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
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_chat_photo_albums import PHOTOS, send as send_album
from scripts.validate_connection_resume import Peer
from scripts.validate_direct_conversations import open_chat
from scripts.validate_message_forward_once import expect, service
from server.server.app import ServerApplication
from server.server.protocol import MessageType

CASES = ("text", "names", "photo", "caption", "fragment", "forward-lost", "comment-lost",
         "source-gone", "source-revoked", "target-edited", "target-gone", "target-revoked")
CASES += ("file-plain", "file-names", "file-caption", "file-forward-lost", "file-comment-lost",
          "file-source-gone", "file-source-revoked", "file-target-edited", "file-target-gone", "file-target-revoked")
FILE_BYTES = b"Owned original file reference\x00\r\n\xff"
SOURCES = (
    "client/src/chat/chat_store.h", "client/src/chat/chat_store.cpp",
    "client/src/accounts/account_session.h", "client/src/accounts/account_session.cpp",
    "client/src/chat/message_forward_outbox_test.cpp", "client/core/CMakeLists.txt",
    "client/src/transport/control_plane_client.cpp", "scripts/validate_message_forward_outbox.py",
    "scripts/validate_message_forward_once.py", "server/server/app.py", "server/server/protocol.py",
    "server/server/services/chat.py", "server/server/message_sends.py",
)


def verify(args: argparse.Namespace) -> dict:
    binary = args.binary.resolve()
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    sha = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
    inputs = {n: sha(ROOT / n) for n in SOURCES}
    digest = sha(binary)
    records = []

    def run(name: str, *values: object, executable: Path = binary) -> int:
        path = evidence / (name + ".log")
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("w", encoding="utf-8") as log:
            process = subprocess.Popen([str(executable), *map(str, values)], cwd=ROOT,
                stdout=log, stderr=subprocess.STDOUT)
            try:
                code = process.wait(timeout=120)
            finally:
                if process.poll() is None:
                    process.terminate()  # Only this directly created validation child.
                    process.wait(timeout=5)
        assert code == 0, (name, path.read_text(encoding="utf-8", errors="replace"))
        return process.pid

    if not args.skip_codec:
        run("core-state")
        fixtures = evidence / "fixtures"
        run("emit", "emit", fixtures)
        for name in ("text", "photo", "file"):
            path = fixtures / (name + ".json")
            run("current-" + name, "decode", path, "accept")
            if args.legacy_reader:
                run("older-" + name, path, "reject", executable=args.legacy_reader.resolve())
            if args.forward_reader:
                run("forward343-" + name, "decode", path, "reject", executable=args.forward_reader.resolve())
            if name == "file" and args.previous_scalar_reader:
                run("scalar350-file", "decode", path, "reject", executable=args.previous_scalar_reader.resolve())
            original = json.loads(path.read_text())
            mutations = {
                "source-null": ("send_forward_source", None),
                "source-string": ("send_forward_source", "bad"),
                "missing-group": ("grouped_id", None),
                "foreign-binding": ("forwarded_from_message_id", "foreign"),
                "wrong-actor": ("sender_user_id", "u_bob"),
                "foreign-target": ("conversation_id", "foreign"),
                "bad-key": ("send_request_id", "with space"),
                "bad-state": ("delivery_state", "sent"),
                "size-bool": ("size_bytes", True),
                "timestamp-fraction": ("created_at_ms", 0.5),
                "album-singleton": ("send_album_size", 1),
                "unprotected-body": ("send_body_key", "foreign-body"),
                "unsupported-card": ("contact_card", {"display_name": "Foreign"}),
                "unsupported-poll": ("poll", False),
                "unsupported-document": ("document_media", {"kind": "bad"}),
                "invalid-format": ("formatting", {"spans": [{"offset": -1, "length": 2, "tags": "**"}], "blocks": []}),
            }
            if name == "file":
                mutations.update({"size-over-limit": ("size_bytes", 64 * 1024 * 1024 + 1),
                    "filename-empty": ("filename", ""), "mime-empty": ("mime_type", ""),
                    "attachment-pending": ("attachment_id", "pending"),
                    "filename-nul": ("filename", "bad\0name"), "mime-nul": ("mime_type", "text/plain\0"),
                    "attachment-nul": ("attachment_id", "bad\0id"),
                    "file-group": ("grouped_id", "media_group_" + "a" * 32)})
            for label, (field, value) in mutations.items():
                changed = deepcopy(original)
                row = next(m for room in changed["conversations"] for m in room["messages"]
                           if m.get("send_forward_source"))
                row[field] = value
                path = fixtures / (name + "-" + label + ".json")
                path.write_text(json.dumps(changed), encoding="utf-8")
                before = path.read_bytes()
                run(name + "-" + label, "decode", path, "reject")
                assert path.read_bytes() == before

    for engine in args.storage or ("sqlite", "json"):
        for selected_case in args.case or CASES:
            ordinary_file = selected_case.startswith("file-")
            case = selected_case.removeprefix("file-") if ordinary_file else selected_case
            folder = evidence / engine / selected_case
            folder.mkdir(parents=True)
            photo = not ordinary_file and case in {"photo", "caption", "fragment", "source-gone", "target-edited"}
            comment = case in {"photo", "caption", "fragment", "comment-lost"} or (
                ordinary_file and case in {"plain", "names"})
            lost = case in {"forward-lost", "comment-lost", "source-gone", "source-revoked",
                            "target-edited", "target-gone", "target-revoked"}
            manifest = {"drop_author": case in {"names", "caption", "target-edited"},
                        "drop_captions": case in {"caption", "target-edited"},
                        "with_comment": comment, "expect_rejection": False,
                        "forward_replayed": False, "comment_replayed": False}
            path = folder / "manifest.json"
            cache = folder / "original-cache.json"
            with tempfile.TemporaryDirectory(prefix="owned-scalar-reference-") as temporary:
                root = Path(temporary)
                storage = {"db_file" if engine == "sqlite" else "state_file": str(root / "state")}
                with service(storage, fault="drop" if lost else "") as first:
                    first["evidence"] = folder / "first-service.json"
                    with Peer(("127.0.0.1", first["port"])) as actor:
                        actor.login("alice")
                        source_id = open_chat(actor, actor.actor)["conversation_id"]
                        target_id = "conv_alice_bob"
                        payload = {"conversation_id": source_id, "text": "Original scalar text"}
                        kind = MessageType.MESSAGE_SEND
                        if photo or ordinary_file:
                            content = FILE_BYTES if ordinary_file else PHOTOS[0][1]
                            payload = {"conversation_id": source_id, "caption": "Original scalar caption",
                                "filename": "owned.bin" if ordinary_file else "owned.png",
                                "mime_type": "application/octet-stream" if ordinary_file else "image/png",
                                "content_b64": base64.b64encode(content).decode("ascii"), "size_bytes": len(content)}
                            kind = MessageType.MESSAGE_SEND_ATTACHMENT
                        if case == "source-revoked":
                            with Peer(("127.0.0.1", first["port"])) as owner:
                                owner.login("bob")
                                source_id = expect(owner, MessageType.CONVERSATION_CREATE, {
                                    "peer_kind": "group", "title": "Owned scalar source",
                                    "participant_user_ids": ["u_alice", "u_bob"]}, "conversation_updated")["conversation_id"]
                                payload["conversation_id"] = source_id
                                source_message = expect(owner, kind, payload, "message_deliver")["message_id"]
                        elif case == "fragment":
                            source_message = send_album(actor, "owned-source-group", conversation_id=source_id)["message_ids"][0]
                        else:
                            source_message = expect(actor, kind, payload, "message_deliver")["message_id"]
                        if case == "target-revoked":
                            with Peer(("127.0.0.1", first["port"])) as owner:
                                owner.login("bob")
                                target_id = expect(owner, MessageType.CONVERSATION_CREATE, {
                                    "peer_kind": "group", "title": "Owned scalar target",
                                    "participant_user_ids": ["u_alice", "u_bob"]}, "conversation_updated")["conversation_id"]
                    manifest.update(source=source_id, source_message=source_message, target=target_id)
                    path.write_text(json.dumps(manifest), encoding="utf-8")
                    mode = "comment-drop" if case == "comment-lost" else "forward-drop" if lost else "normal"
                    first_pid = run(engine + "/" + selected_case + "/first", "sdk", first["port"], mode, cache, path)
                state = ServerApplication(**storage)
                original_cache = json.loads(cache.read_text())
                pending = [m for room in original_cache["conversations"] for m in room["messages"]
                           if m.get("send_forward_source") and not m.get("send_album_size")]
                if lost:
                    assert len(pending) == 1
                    original_key = pending[0]["send_request_id"]
                    original_intent = deepcopy(pending[0]["send_forward_source"])
                    assert len(first["observed"]["dropped"]) == 1
                    if case == "comment-lost":
                        assert not first["observed"]["requests"]
                        assert first["observed"]["dropped"] == [original_intent["comment"]["request_id"]]
                        target_message = ""
                    else:
                        assert len(first["observed"]["requests"]) == 1
                        assert first["observed"]["requests"][0]["request_id"] == original_key
                        target_message = state.state.message_send_receipts[("u_alice", original_key)].message_id
                    with service(storage, first["port"]) as restored:
                        restored["evidence"] = folder / "restore-service.json"
                        with Peer(("127.0.0.1", restored["port"])) as actor:
                            actor.login("alice")
                            if case == "source-gone":
                                expect(actor, MessageType.MESSAGE_DELETE, {"conversation_id": source_id,
                                    "message_id": source_message}, "message_deleted")
                            elif case in {"source-revoked", "target-revoked"}:
                                expect(actor, MessageType.CONVERSATION_LEAVE_REQUEST, {
                                    "conversation_id": source_id if case == "source-revoked" else target_id,
                                    "confirmed": True}, "conversation_updated")
                            elif case == "target-edited":
                                expect(actor, MessageType.MESSAGE_EDIT, {"conversation_id": target_id,
                                    "message_id": target_message, "text": "Current scalar target edit"}, "message_edited")
                            elif case == "target-gone":
                                expect(actor, MessageType.MESSAGE_DELETE, {"conversation_id": target_id,
                                    "message_id": target_message}, "message_deleted")
                        manifest.update(expect_rejection=case in {"target-gone", "target-revoked"},
                            forward_replayed=case != "comment-lost", comment_replayed=case == "comment-lost")
                        path.write_text(json.dumps(manifest), encoding="utf-8")
                        second_pid = run(engine + "/" + selected_case + "/resume", "sdk", restored["port"], "resume", cache, path)
                    assert first_pid != second_pid and first["pid"] != restored["pid"]
                    assert len(restored["observed"]["requests"]) == 1
                    assert restored["observed"]["requests"][0]["request_id"] == original_key
                    if manifest["expect_rejection"]:
                        failed_cache = json.loads(cache.read_text())
                        failed = next(m for room in failed_cache["conversations"] for m in room["messages"]
                                      if m.get("send_request_id") == original_key)
                        assert failed["send_forward_source"] == original_intent
                else:
                    assert not pending and len(first["observed"]["requests"]) == 1
                    original_key = first["observed"]["requests"][0]["request_id"]
                state = ServerApplication(**storage)
                receipt = state.state.message_send_receipts[("u_alice", original_key)]
                assert receipt.message_id and not receipt.message_ids
                destination = state.state.conversations[target_id]
                copies = [m for m in destination.messages if m["message_id"] == receipt.message_id]
                assert len(copies) == 1 and not copies[0].get("grouped_id")
                if case == "target-gone":
                    assert copies[0]["deleted"]
                if case == "target-edited":
                    assert copies[0]["text"] == "Current scalar target edit"
                if comment:
                    comments = [m for m in destination.messages if m["text"] == "One original scalar comment"]
                    assert len(comments) == 1
                if (photo or ordinary_file) and not manifest["expect_rejection"]:
                    with service(storage) as recipient_service:
                        with Peer(("127.0.0.1", recipient_service["port"])) as recipient:
                            recipient.login("bob")
                            fetched = expect(recipient, MessageType.ATTACHMENT_FETCH_REQUEST,
                                {"attachment_id": copies[0]["attachment_id"]}, "attachment_fetch_response")
                            assert base64.b64decode(fetched["content_b64"], validate=True) == (
                                FILE_BYTES if ordinary_file else PHOTOS[0][1])
                            if ordinary_file:
                                assert fetched["filename"] == "owned.bin"
                                assert fetched["mime_type"] == "application/octet-stream"
                                assert fetched["size_bytes"] == len(FILE_BYTES)
                records.append({"storage": engine, "case": selected_case, "passed": True,
                    "request_key": original_key, "service_pid": first["pid"], "sdk_pid": first_pid})
                (evidence / "completed.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
                print("[ok] portable scalar reference", engine, selected_case, flush=True)
    assert digest == sha(binary) and inputs == {n: sha(ROOT / n) for n in SOURCES}
    return {"passed": True, "cases": records, "binary_sha256": digest, "source_sha256": inputs,
        "validation_type": "real-product-path portable Core/accepted account/SDK/authenticated durable Python",
        "fixtures": "Owned data, exact committed reply loss, strict cache mutations and earlier compiled readers",
        "native_mixed_accepted": False, "whole_stages_accepted": False}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--legacy-reader", type=Path)
    parser.add_argument("--forward-reader", type=Path)
    parser.add_argument("--previous-scalar-reader", type=Path)
    parser.add_argument("--storage", action="append", choices=("sqlite", "json"))
    parser.add_argument("--case", action="append", choices=CASES)
    parser.add_argument("--skip-codec", action="store_true")
    args = parser.parse_args()
    report = verify(args)
    (args.evidence_dir / "verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
