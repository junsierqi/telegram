"""Validate bounded QuickReply recovery with an actual Qt-free SDK and owned TCP service."""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_gif_library import GIF
from scripts.validation_media import upload_document
from server.server.app import ServerApplication
from server.server.protocol import MessageType


IDENTIFIER = "local:37500000-0000-4000-8000-000000000001"
CASES = ("normal", "create", "append", "gif", "newer", "removed", "dropped",
         "error", "malformed-original", "malformed-current", "read-timeout", "get", "rename")


def verify(binary: Path, mode: str, storage_kind: str, evidence: Path) -> dict:
    folder = evidence / storage_kind / mode
    folder.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="quick-reply-late-ack-") as temporary:
        root = Path(temporary)
        storage = {"state_file": str(root / "state.json")} if storage_kind == "json" else {
            "db_file": str(root / "state.sqlite"),
        }
        app = ServerApplication(**storage)
        app.state.account_features["u_alice"] = {"premium": True}
        armed = False
        sdk_session = ""
        mutation_correlation = ""
        dispatched = []
        dropped = []
        latest_change = []
        read_finished = threading.Event()
        original_dispatch = app.dispatch
        second: Peer | None = None

        def observe(message: dict, **kwargs) -> dict:
            nonlocal sdk_session, mutation_correlation
            payload = message.get("payload", {})
            kind = message.get("type")
            owned = armed and bool(sdk_session) and message.get("session_id") == sdk_session
            target = owned and payload.get("id") == IDENTIFIER
            if target:
                dispatched.append(kind)
                if kind == "quick_reply_update_request":
                    mutation_correlation = message["correlation_id"]
                elif kind == "quick_reply_get_request" and mode in ("newer", "removed"):
                    assert second is not None
                    current = second.request(MessageType.QUICK_REPLY_GET_REQUEST, {"id": IDENTIFIER})
                    assert current["type"] == "quick_reply_response", current
                    changed = second.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
                        "id": IDENTIFIER, "revision": current["payload"]["revision"],
                        "operation": "rename" if mode == "newer" else "delete",
                        "name": "newer_other_device",
                    })
                    assert changed["type"] == "quick_reply_response", changed
                    latest_change.append(changed["payload"]["revision"])
            if target and kind == "quick_reply_update_request" and mode == "append":
                time.sleep(3.45)
            response = original_dispatch(message, **kwargs)
            if (kind == "login_request"
                    and payload.get("device_id") == "quick-reply-late-ack-sdk"):
                assert response["type"] == "login_response", response
                sdk_session = response["payload"]["session_id"]
            if target:
                is_update = kind == "quick_reply_update_request"
                delay = is_update and mode not in ("normal", "dropped", "append")
                delay = delay or (kind == "quick_reply_get_request" and mode in ("get", "read-timeout"))
                if delay:
                    # An explicit fault, after the real mutation/read returned.
                    # The production RPC deadline stays at its original3000ms.
                    time.sleep(3.45)
                if mode == "malformed-original" and is_update:
                    response = {**response, "payload": {**response["payload"], "revision": 0}}
                if mode == "malformed-current" and kind == "quick_reply_get_request":
                    response = {**response, "payload": {**response["payload"], "id": "wrong-template"}}
                if kind == "quick_reply_get_request":
                    read_finished.set()
            return response

        app.dispatch = observe

        def configure(server) -> None:
            original_handler = server.RequestHandlerClass

            class Stream:
                def __init__(self, stream) -> None:
                    self.stream = stream

                def write(self, data: bytes) -> int:
                    response = json.loads(data)
                    if (mode == "dropped" and mutation_correlation
                            and response.get("correlation_id") == mutation_correlation):
                        dropped.append(response["type"])
                        return len(data)
                    return self.stream.write(data)

                def __getattr__(self, name):
                    return getattr(self.stream, name)

            class Handler(original_handler):
                def setup(self) -> None:
                    super().setup()
                    self.wfile = Stream(self.wfile)

            server.RequestHandlerClass = Handler

        with local_server(app, configure) as endpoint, Peer(endpoint) as seed, Peer(endpoint) as other:
            seed.login("alice")
            other.login("alice")
            second = other
            if mode != "create":
                response = seed.request(MessageType.QUICK_REPLY_UPDATE_REQUEST, {
                    "id": IDENTIFIER, "operation": "create", "revision": 1,
                    "name": "sdk_late_ack", "text": "first",
                })
                assert response["type"] == "quick_reply_response", response
            source_id = "-"
            if mode == "gif":
                source = upload_document(seed, conversation_id="conv_alice_bob", filename="late-ack.gif",
                    mime_type="image/gif", contents=GIF,
                    document={"kind": "animation", "width": 1, "height": 1, "duration_ms": 0})
                source_id = source["attachment_id"]
            armed = True
            started = time.monotonic()
            with (folder / "sdk.log").open("w", encoding="utf-8") as log:
                completed = subprocess.run([str(binary), str(endpoint[1]), mode, source_id],
                    stdout=log, stderr=subprocess.STDOUT, timeout=20)
            if mode in ("get", "read-timeout"):
                assert read_finished.wait(5), "Owned delayed read did not finish"
            assert completed.returncode == 0, (folder / "sdk.log").read_text()
            expected = (["quick_reply_get_request"] if mode == "get" else
                ["quick_reply_update_request"] if mode in ("normal", "rename") else
                ["quick_reply_update_request", "quick_reply_get_request"])
            assert dispatched == expected, (mode, dispatched, expected)
            assert len(dropped) == (1 if mode == "dropped" else 0), dropped
            assert latest_change == ([4] if mode in ("newer", "removed") else []), latest_change
            replies = deepcopy(app.state.account_features["u_alice"].get("quick_replies", {}))
            if mode == "removed":
                assert IDENTIFIER not in replies, "Recovery resurrected removed canonical state"
            else:
                reply = replies[IDENTIFIER]
                expected_count = 1 if mode in ("create", "error", "get", "rename") else 2
                assert len(reply["messages"]) == expected_count, "Extra/missing durable mutation"
                assert reply["revision"] == (4 if mode == "newer" else
                    2 if mode in ("create", "error", "get") else 3)
            elapsed = round(time.monotonic() - started, 3)
        restored = ServerApplication(**storage)
        assert restored.state.account_features["u_alice"].get("quick_replies", {}) == replies
        proof = {"storage": storage_kind, "case": mode, "passed": True, "seconds": elapsed,
            "sdk_exit": completed.returncode, "dispatched": dispatched, "dropped_originals": len(dropped),
            "other_device_revision": latest_change, "durable_reload_equal": True,
            "per_rpc_timeout_ms": 3000, "additional_get_limit": 1,
            "fault": "none" if mode == "normal" else "explicit owned delay/drop/canonical change/negative response",
            "boundary": "Actual SDK/authenticated TCP/Python JSON or SQLite; no synthetic positive ACK, mutation replay, permanent-loss/rootcause/full-stage claim."}
        (folder / "proof.json").write_text(json.dumps(proof, indent=2), encoding="utf-8")
        print(f"[ok ] {storage_kind} {mode}: exact dispatch count and durable canonical state", flush=True)
        return proof


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--backend", action="append", choices=("json", "sqlite"))
    parser.add_argument("--case", action="append", choices=CASES)
    args = parser.parse_args()
    binary = args.binary.resolve(strict=True)
    args.evidence_dir.mkdir(parents=True, exist_ok=False)
    results = [verify(binary, mode, backend, args.evidence_dir)
        for backend in (args.backend or ("json", "sqlite")) for mode in (args.case or CASES)]
    (args.evidence_dir / "proof.json").write_text(json.dumps({"passed": True, "cases": results}, indent=2),
        encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
