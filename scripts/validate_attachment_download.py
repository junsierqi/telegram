"""Verify bounded ordinary attachment reads and portable stop/sink transfer.

Owned real TCP/SQLite fixtures only. Mutated responses are negative parser probes;
this does not certify desktop publication/cancellation or library asset ranges.
"""
from __future__ import annotations

import argparse
import base64
import itertools
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
from collections.abc import Iterator
from contextlib import contextmanager
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))

from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import (
    MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES,
    ErrorCode,
    MessageType,
    ServiceError,
    make_envelope,
)
from server.server.state import (
    ConversationHistoryView,
    ConversationRecord,
    InMemoryState,
)

BLOCK = MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES
SEQUENCE = itertools.count(1)


def data() -> bytes:
    return bytes((index * 37 + 11) % 256 for index in range(2 * BLOCK + 19))


def request(app: ServerApplication, actor: dict | None, kind: MessageType, payload: dict) -> dict:
    sequence = next(SEQUENCE)
    return app.dispatch({
        **make_envelope(kind, correlation_id=f"range_{sequence}", sequence=sequence,
                        session_id=actor["session_id"] if actor else "",
                        actor_user_id=actor["user_id"] if actor else ""),
        "payload": payload,
    })


def login(app: ServerApplication, name: str) -> dict:
    response = request(app, None, MessageType.LOGIN_REQUEST, {
        "username": name, "password": f"{name}_pw", "device_id": f"range-direct-{name}",
    })
    assert response["type"] == "login_response", response["type"]
    return response["payload"]


def upload(app: ServerApplication, actor: dict, contents: bytes) -> dict:
    response = request(app, actor, MessageType.MESSAGE_SEND_ATTACHMENT, {
        "conversation_id": "conv_alice_bob", "caption": "Range input", "filename": "range.bin",
        "mime_type": "application/octet-stream", "content_b64": base64.b64encode(contents).decode("ascii"),
        "size_bytes": len(contents),
    })
    assert response["type"] == "message_deliver", response["type"]
    return response["payload"]


def chunk(app: ServerApplication, actor: dict | None, identifier: str, offset: object = 0, limit: object = BLOCK) -> dict:
    return request(app, actor, MessageType.ATTACHMENT_FETCH_CHUNK_REQUEST, {
        "attachment_id": identifier, "offset_bytes": offset, "limit_bytes": limit,
    })


def direct_checks() -> int:
    contents = data()
    with tempfile.TemporaryDirectory(prefix="attachment-range-direct-") as temporary:
        app = ServerApplication(db_file=str(Path(temporary) / "service.sqlite3"),
                                attachment_dir=str(Path(temporary) / "blobs"))
        alice, bob = login(app, "alice"), login(app, "bob")
        sent = upload(app, alice, contents)
        identifier = sent["attachment_id"]
        record = app.state.attachments[identifier]
        assert record.storage_key and not record.content_b64
        store = app.chat_service._attachment_store
        reads = []
        get_range = store.get_range

        def bounded(key: str, offset: int, length: int) -> bytes:
            reads.append((offset, length))
            assert 0 <= length <= BLOCK
            return get_range(key, offset, length)

        with patch.object(store, "get", side_effect=AssertionError("Whole blob read in range path")), patch.object(store, "get_range", bounded):
            for offset in (0, 1, 2, 3, BLOCK - 1, len(contents) - 1, len(contents)):
                for limit in (1, 2, 17, BLOCK):
                    response = chunk(app, bob, identifier, offset, limit)
                    assert response["type"] == "attachment_fetch_chunk_response", response["type"]
                    payload = response["payload"]
                    expected = contents[offset:offset + limit]
                    assert base64.b64decode(payload["content_b64"], validate=True) == expected
                    assert payload["offset_bytes"] == offset and payload["size_bytes"] == len(contents)
                    assert payload["complete"] is (offset + len(expected) == len(contents))
                    assert payload["filename"] == "range.bin"
        assert len(reads) == 28
        full = request(app, bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifier})
        assert base64.b64decode(full["payload"]["content_b64"]) == contents
        for offset, limit in ((True, 1), (0.5, 1), ("0", 1), (-1, 1), (0, 0), (0, True), (0, BLOCK + 1), (len(contents) + 1, 1)):
            response = chunk(app, alice, identifier, offset, limit)
            assert response["type"] == "error" and response["payload"]["code"] == ErrorCode.INVALID_ATTACHMENT_PAYLOAD
        for offset, limit in ((True, 1), (0, True)):
            try:
                app.chat_service.fetch_attachment_chunk(attachment_id=identifier, requester_user_id="u_alice",
                                                        offset_bytes=offset, limit_bytes=limit)
                raise AssertionError("Direct service accepted a boolean byte range")
            except ServiceError as error:
                assert error.code == ErrorCode.INVALID_ATTACHMENT_PAYLOAD
        assert chunk(app, None, identifier)["type"] == "error"
        mismatch = dict(alice, user_id="u_bob")
        assert chunk(app, mismatch, identifier)["payload"]["code"] == ErrorCode.SESSION_ACTOR_MISMATCH
        view_key = ("u_bob", "conv_alice_bob")
        app.state.history_views[view_key] = ConversationHistoryView("u_bob", "conv_alice_bob", 1, False, {sent["message_id"]})
        assert chunk(app, bob, identifier)["payload"]["code"] == ErrorCode.ATTACHMENT_ACCESS_DENIED
        assert request(app, bob, MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": identifier})["type"] == "error"
        del app.state.history_views[view_key]
        peer = app.state.conversations["conv_alice_bob"]
        message = next(value for value in peer.messages if value["message_id"] == sent["message_id"])
        original = deepcopy(message)
        message["deleted"] = True
        assert chunk(app, bob, identifier)["payload"]["code"] == ErrorCode.ATTACHMENT_ACCESS_DENIED
        message.clear()
        message.update(original)
        message.update(scheduled=True, scheduled_at_ms=4102444800000)
        assert chunk(app, bob, identifier)["payload"]["code"] == ErrorCode.ATTACHMENT_ACCESS_DENIED
        assert chunk(app, alice, identifier)["type"] == "attachment_fetch_chunk_response"
        message.clear()
        message.update(original)
        peer.participant_user_ids.remove("u_bob")
        assert chunk(app, bob, identifier)["payload"]["code"] == ErrorCode.ATTACHMENT_ACCESS_DENIED
        app.state.conversations["range_forward"] = ConversationRecord(
            conversation_id="range_forward", participant_user_ids=["u_bob"], peer_kind="user",
            messages=[dict(original, message_id="range_forwarded")],
        )
        assert chunk(app, bob, identifier)["type"] == "attachment_fetch_chunk_response"
        peer.participant_user_ids.append("u_bob")
        path = store._root_dir / record.storage_key
        path.write_bytes(contents[:-1])
        assert chunk(app, alice, identifier, len(contents) - 1, 1)["payload"]["code"] == ErrorCode.UNKNOWN_ATTACHMENT
        path.write_bytes(contents)
        try:
            store.get_range("../outside", 0, 1)
            raise AssertionError("A blob range escaped the safe-key/root boundary")
        except FileNotFoundError:
            pass
        try:
            store.get_range(record.storage_key, True, 1)
            raise AssertionError("The blob store accepted a boolean offset")
        except ValueError:
            pass
    inline = ServerApplication()
    actor = login(inline, "alice")
    sent = upload(inline, actor, contents)
    identifier = sent["attachment_id"]
    record = inline.state.attachments[identifier]
    assert record.content_b64 and not record.storage_key
    for offset in (0, 1, 2, 3, BLOCK - 1, len(contents) - 1, len(contents)):
        response = chunk(inline, actor, identifier, offset, 17)
        assert base64.b64decode(response["payload"]["content_b64"], validate=True) == contents[offset:offset + 17]
    record.content_b64 = "!!!!"
    assert chunk(inline, actor, identifier)["payload"]["code"] == ErrorCode.UNKNOWN_ATTACHMENT
    print("[ok] direct ranges: disk/inline bounds, legacy bytes, strict inputs, auth/visibility, forward and corruption")
    return 14


def serve(root: Path, phase: str, legacy: bool) -> None:
    app = ServerApplication(db_file=str(root / "service.sqlite3"), attachment_dir=str(root / "blobs"))
    dispatch = app.dispatch
    events = []
    lock = threading.Lock()

    def observed(message: dict, *, business_replies=None) -> dict:
        response = dispatch(message, business_replies=business_replies)
        payload = message.get("payload", {})
        kind = message.get("type", "")
        if kind == MessageType.ATTACHMENT_FETCH_CHUNK_REQUEST:
            if legacy:
                response = dict(response, type="error", payload={"code": "unsupported_message_type", "message": "Legacy fixture"})
            elif response.get("type") == "attachment_fetch_chunk_response":
                record = app.state.attachments[payload["attachment_id"]]
                fault = record.filename.removeprefix("fixture-").removesuffix(".bin") if record.filename.startswith("fixture-") else ""
                body = dict(response["payload"])
                response = dict(response, payload=body)
                if fault == "offset":
                    body["offset_bytes"] += 1
                elif fault == "id":
                    body["attachment_id"] = "wrong_owned_fixture"
                elif fault == "size_bool":
                    body["size_bytes"] = True
                elif fault == "size_fraction":
                    body["size_bytes"] += 0.5
                elif fault == "complete":
                    body["complete"] = "false"
                elif fault == "encoding":
                    alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
                    encoded = body["content_b64"]
                    body["content_b64"] = encoded[:-3] + alphabet[alphabet.index(encoded[-3]) | 1] + encoded[-2:]
                elif fault == "short":
                    body["content_b64"] = base64.b64encode(base64.b64decode(body["content_b64"])[:-3]).decode("ascii")
                elif fault == "early":
                    body["complete"] = True
                elif fault == "missing":
                    del body["mime_type"]
                elif fault == "metadata" and payload["offset_bytes"]:
                    body["filename"] = "changed-owned-fixture.bin"
                elif fault == "server" and payload["offset_bytes"]:
                    response = dict(response, type="error", payload={"code": "fixture_chunk_failure", "message": "Owned fault"})
        with lock:
            events.append({"type": kind, "attachment_id": payload.get("attachment_id", ""),
                           "offset": payload.get("offset_bytes"), "limit": payload.get("limit_bytes"),
                           "response_type": response.get("type", ""),
                           "error_code": response.get("payload", {}).get("code", "")})
            pending = root / f"events-{phase}.tmp"
            pending.write_text(json.dumps(events), encoding="utf-8")
            os.replace(pending, root / f"events-{phase}.json")
        return response

    app.dispatch = observed
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        pending_ready = root / f"ready-{phase}.tmp"
        pending_ready.write_text(
            json.dumps({"address": server.server_address, "pid": os.getpid()}), encoding="utf-8"
        )
        os.replace(pending_ready, root / f"ready-{phase}.json")
        server.serve_forever()


def read_service_ready(ready: Path, process: subprocess.Popen, deadline: float) -> dict:
    while process.poll() is None and time.monotonic() < deadline:
        try:
            return json.loads(ready.read_text())
        except (FileNotFoundError, PermissionError):
            # Windows may expose the name before the replacement handle is readable.
            # Malformed JSON is a failed fixture, not a reason to keep polling.
            time.sleep(0.05)
    raise AssertionError("The owned service process did not start")


@contextmanager
def service_process(root: Path, phase: str, legacy: bool = False) -> Iterator[dict]:
    root.mkdir(parents=True, exist_ok=True)
    ready = root / f"ready-{phase}.json"
    assert not ready.exists(), "Each owned fixture phase must be fresh"
    with (root / f"service-{phase}.log").open("w", encoding="utf-8") as output:
        command = [sys.executable, str(Path(__file__).resolve()), "--serve", str(root), "--phase", phase]
        if legacy:
            command.append("--legacy")
        process = subprocess.Popen(command, cwd=REPO, stdout=output, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 15
            yield read_service_ready(ready, process, deadline)
        finally:
            if process.poll() is None:
                process.terminate()
            process.wait(timeout=10)


def portable_checks(binary: Path, evidence: Path) -> dict:
    root = evidence / "owned-service"
    identity = evidence / "attachment.id"
    checks, pids = [], []
    for phase in ("prepare", "resume"):
        with service_process(root, phase) as info:
            pids.append(info["pid"])
            result = subprocess.run([str(binary.resolve()), info["address"][0], str(info["address"][1]),
                                     str(identity), phase], cwd=REPO, capture_output=True, text=True, timeout=60, check=False)
        (evidence / f"{phase}.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        assert result.returncode == 0, result.stdout + result.stderr
        checks.append({"phase": phase, "return_code": result.returncode})
    assert len(set(pids)) == 2
    identifier = identity.read_text().strip()
    events = json.loads((root / "events-prepare.json").read_text())
    ranges = [event for event in events if event["type"] == "attachment_fetch_chunk_request" and event["attachment_id"] == identifier]
    assert [event["offset"] for event in ranges] == [5, 0, BLOCK, 2 * BLOCK, 0, 0, 0, 0, BLOCK, 2 * BLOCK], ranges
    assert sum(event["type"] == "attachment_fetch_request" and event["attachment_id"] == identifier for event in events) == 1
    restored = InMemoryState(db_file=str(root / "service.sqlite3"), seed_defaults=False)
    record = restored.attachments[identifier]
    assert record.storage_key and not record.content_b64 and record.size_bytes == len(data())
    with service_process(evidence / "legacy-service", "legacy", True) as info:
        result = subprocess.run([str(binary.resolve()), info["address"][0], str(info["address"][1]),
                                 str(identity), "legacy"], cwd=REPO, capture_output=True, text=True, timeout=30, check=False)
    (evidence / "legacy.log").write_text(result.stdout + result.stderr, encoding="utf-8")
    assert result.returncode == 0, result.stdout + result.stderr
    checks.append({"phase": "legacy", "return_code": result.returncode})
    print("[ok] portable ranges: real upload/stop/sink/authority, strict negative responses and two service processes")
    return {"checks": checks, "service_processes": pids, "ordinary_chunk_requests": ranges,
            "sqlite_blob_reload": True, "negative_response_fixtures": 11,
            "boundary": "Ordinary API/Core only; desktop publication and library asset ranges remain required"}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--serve", type=Path)
    parser.add_argument("--phase", default="prepare")
    parser.add_argument("--legacy", action="store_true")
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    if args.serve:
        serve(args.serve, args.phase, args.legacy)
        return 0
    if args.binary and (not args.binary.is_file() or not args.evidence_dir):
        parser.error("A built attachment_download_test and a new evidence directory are required")
    count = direct_checks()
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=False)
        (args.evidence_dir / "direct-result.json").write_text(json.dumps({"return_code": 0, "cases": count}) + "\n")
        if args.binary:
            result = portable_checks(args.binary, args.evidence_dir)
            (args.evidence_dir / "result.json").write_text(json.dumps(result, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
