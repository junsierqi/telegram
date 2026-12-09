"""Verify the portable pin scope SDK against real durable local TCP services."""
from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
import threading
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.message_pins import pinned_for_viewer

CASES = ("normal", "drop", "missing", "numeric", "string", "null", "payload", "wrong_type",
         "wrong_session", "missing_session", "wrong_actor", "missing_actor", "conversation",
         "message", "actor", "opposite", "error", "unsupported")


def verify(binary: Path, evidence: Path, storage_kind: str, mode: str) -> dict[str, Any]:
    evidence.mkdir(parents=True, exist_ok=False)
    injected = threading.Event()
    attempts: list[str] = []
    with TemporaryDirectory(prefix="pin-scope-sdk-") as temporary:
        storage = {"state_file" if storage_kind == "json" else "db_file": str(Path(temporary) / "state")}
        app = ServerApplication(**storage)
        original_dispatch = app.dispatch

        def dispatch(request: dict[str, Any], **options: Any) -> dict[str, Any]:
            operation = request.get("type", "")
            target = operation == "message_pin_scoped_request"
            if operation.startswith("message_pin"):
                attempts.append(operation)
            if mode == "unsupported" and target and not injected.is_set():
                # Explicit old-provider fixture rejects before mutation. The
                # client must never retry this request as a global legacy pin.
                response = original_dispatch({**request, "type": "owned_unknown_pin_request"}, **options)
                response["payload"] = {"code": "unsupported_provider", "message": "Owned old provider"}
                injected.set()
                return response
            response = original_dispatch(request, **options)
            if (mode not in ("normal", "drop", "unsupported") and target and not injected.is_set()
                    and response.get("type") == "message_pin_updated"):
                injected.set()
                response = deepcopy(response)
                if mode == "missing":
                    response["payload"].pop("pinned")
                elif mode in ("numeric", "string", "null"):
                    response["payload"]["pinned"] = {"numeric": 1, "string": "true", "null": None}[mode]
                elif mode == "payload":
                    response["payload"] = []
                elif mode == "wrong_type":
                    response["type"] = "profile_response"
                elif mode == "wrong_session":
                    response["session_id"] = "owned-other-session"
                elif mode == "missing_session":
                    response.pop("session_id")
                elif mode == "wrong_actor":
                    response["actor_user_id"] = "u_bob"
                elif mode == "missing_actor":
                    response.pop("actor_user_id")
                elif mode in ("conversation", "message", "actor"):
                    key = {"conversation": "conversation_id", "message": "message_id", "actor": "actor_user_id"}[mode]
                    response["payload"][key] = "owned-other-target"
                elif mode == "opposite":
                    response["payload"]["pinned"] = False
                elif mode == "error":
                    response["type"] = "error"
                    response["payload"] = {"code": "unknown", "message": "Owned reply fixture"}
                else:
                    raise AssertionError("Unknown owned pin reply fixture")
            return response

        app.dispatch = dispatch
        with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
            if mode == "drop":
                original_handler = server.RequestHandlerClass

                class Stream:
                    def __init__(self, stream: Any) -> None:
                        self.stream = stream

                    def write(self, frame: bytes) -> int:
                        response = json.loads(frame)
                        if (not injected.is_set() and response.get("type") == "message_pin_updated"
                                and response.get("correlation_id", "").startswith("rpc_")):
                            injected.set()
                            return len(frame)
                        return self.stream.write(frame)

                    def __getattr__(self, name: str) -> Any:
                        return getattr(self.stream, name)

                class Handler(original_handler):
                    def setup(self) -> None:
                        super().setup()
                        self.wfile = Stream(self.wfile)

                server.RequestHandlerClass = Handler
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                command = [str(binary), str(server.server_address[1]), mode]
                result = subprocess.run(command, capture_output=True, text=True, encoding="utf-8",
                                        errors="replace", timeout=120, check=False)
                (evidence / "sdk.log").write_text(result.stdout + result.stderr, encoding="utf-8")
                assert result.returncode == 0, f"SDK case failed: {storage_kind}/{mode}; see {evidence / 'sdk.log'}"
                assert mode == "normal" or injected.is_set(), "Reply fixture was not exercised"
            finally:
                server.shutdown()
                thread.join(5)
                assert not thread.is_alive(), "Owned SDK service did not stop"
        reloaded = ServerApplication(**storage)
        conversation = reloaded.state.conversations["conv_alice_bob"]
        target = next(message for message in conversation.messages
                      if message.get("text") == "Actual SDK private pin")
        assert pinned_for_viewer(conversation, target, "u_alice")
        assert not pinned_for_viewer(conversation, target, "u_bob")
        assert attempts.count("message_pin") == 1, "Scoped request unexpectedly fell back to global pin"
        report = {"validation_type": "real-product-path; first-reply faults explicitly fixture-only",
                  "storage": storage_kind, "case": mode, "injected": injected.is_set(),
                  "requests": attempts, "result": "PASS",
                  "boundary": "Actual Qt-free SDK and real service/durable reload. No desktop UI,"
                              " independent process restart or live PostgreSQL claim."}
        (evidence / "manifest.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        return report


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--storage", choices=("json", "sqlite", "both"), default="both")
    parser.add_argument("--case", choices=CASES)
    args = parser.parse_args()
    binary = args.binary.resolve(strict=True)
    rows = []
    for storage in ("json", "sqlite") if args.storage == "both" else (args.storage,):
        for mode in (args.case,) if args.case else CASES:
            rows.append(verify(binary, args.evidence_dir / (storage + "-" + mode), storage, mode))
            print("[ok] actual pin scope SDK", storage, mode, flush=True)
    (args.evidence_dir / "manifest.json").write_text(json.dumps({
        "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(), "cases": rows, "result": "PASS",
    }, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
