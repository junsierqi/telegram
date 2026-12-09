"""Verify portable group pin options and typed service actions over real TCP."""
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

ACK_FAULTS = ("drop", "missing", "numeric", "string", "null", "payload", "wrong_type", "wrong_session",
              "missing_session", "wrong_actor", "missing_actor", "conversation", "message", "actor",
              "opposite", "error", "unsupported")
ACTION_FAULTS = ("numeric", "missing", "empty", "extra", "payload", "reply", "missing_reply", "silent",
                 "deleted", "scheduled", "call", "self", "peer", "kind")
CASES = ("normal", *("ack-" + fault for fault in ACK_FAULTS),
         *("action-" + fault for fault in ACTION_FAULTS),
         *("page-" + fault for fault in ("numeric", "reply", "silent", "self")),
         *("delta-" + fault for fault in ("numeric", "reply", "silent", "kind")))


def corrupt_action(message: dict[str, Any], fault: str) -> None:
    if fault == "numeric":
        message["pin_action"]["notify_members"] = 1
    elif fault == "missing":
        message["pin_action"].pop("message_id")
    elif fault == "empty":
        message["pin_action"]["message_id"] = ""
    elif fault == "extra":
        message["pin_action"]["user_id"] = "owned-other-user"
    elif fault == "payload":
        message["pin_action"] = []
    elif fault == "reply":
        message["reply_to_message_id"] = "owned-other-target"
    elif fault == "missing_reply":
        message.pop("reply_to_message_id")
    elif fault == "silent":
        message["silent"] = not message["silent"]
    elif fault == "deleted":
        message["deleted"] = True
    elif fault == "scheduled":
        message["scheduled"] = True
    elif fault == "call":
        message["call_action"] = {"call_id": "owned-conflicting-call"}
    elif fault == "self":
        message["pin_action"]["message_id"] = message["message_id"]
        message["reply_to_message_id"] = message["message_id"]
    elif fault == "kind":
        message["kind"] = "message_edited"
    else:
        raise AssertionError("Unknown owned action fault")


def verify(binary: Path, evidence: Path, storage_kind: str, mode: str) -> dict[str, Any]:
    evidence.mkdir(parents=True, exist_ok=False)
    injected = threading.Event()
    attempts: list[str] = []
    with TemporaryDirectory(prefix="group-pin-sdk-") as temporary:
        storage = {"state_file" if storage_kind == "json" else "db_file": str(Path(temporary) / "state")}
        app = ServerApplication(**storage)
        original_dispatch = app.dispatch

        def dispatch(request: dict[str, Any], **options: Any) -> dict[str, Any]:
            operation = request.get("type", "")
            target = operation == "message_pin_notify_request"
            if operation.startswith("message_pin"):
                attempts.append(operation)
            if mode == "ack-unsupported" and target and not injected.is_set():
                response = original_dispatch({**request, "type": "owned_unknown_group_pin"}, **options)
                response["payload"] = {"code": "unsupported_provider", "message": "Owned old provider"}
                injected.set()
                return response
            response = original_dispatch(request, **options)
            if (mode.startswith("ack-") and mode not in ("ack-drop", "ack-unsupported") and target
                    and not injected.is_set() and response.get("type") == "message_pin_updated"):
                injected.set()
                response = deepcopy(response)
                fault = mode[4:]
                if fault == "missing":
                    response["payload"].pop("pinned")
                elif fault in ("numeric", "string", "null"):
                    response["payload"]["pinned"] = {"numeric": 1, "string": "true", "null": None}[fault]
                elif fault == "payload":
                    response["payload"] = []
                elif fault == "wrong_type":
                    response["type"] = "profile_response"
                elif fault in ("wrong_session", "wrong_actor"):
                    response["session_id" if fault == "wrong_session" else "actor_user_id"] = "owned-other"
                elif fault in ("missing_session", "missing_actor"):
                    response.pop("session_id" if fault == "missing_session" else "actor_user_id")
                elif fault in ("conversation", "message", "actor"):
                    field = {"conversation": "conversation_id", "message": "message_id", "actor": "actor_user_id"}[fault]
                    response["payload"][field] = "owned-other-target"
                elif fault == "opposite":
                    response["payload"]["pinned"] = False
                elif fault == "error":
                    response["type"] = "error"
                    response["payload"] = {"code": "unknown", "message": "Owned group reply fixture"}
                else:
                    raise AssertionError("Unknown owned group acknowledgment fault")
            if (mode.startswith(("action-", "page-", "delta-")) and not injected.is_set()
                    and response.get("type") == "conversation_sync"):
                payload = request.get("payload", {})
                suitable = (mode.startswith("action-") and not payload.get("cursors") and not payload.get("history_limits")
                            or mode.startswith("page-") and bool(payload.get("history_limits"))
                            or mode.startswith("delta-") and bool(payload.get("cursors")))
                if suitable:
                    response = deepcopy(response)
                    for conversation in response["payload"]["conversations"]:
                        collection = conversation.get("changes" if mode.startswith("delta-") else "messages", [])
                        candidate = next((row for row in collection if row.get("pin_action")), None)
                        if candidate is not None:
                            fault = mode.split("-", 1)[1]
                            if fault == "peer":
                                conversation["peer_kind"] = "user"
                            else:
                                corrupt_action(candidate, fault)
                            injected.set()
                            break
            return response

        app.dispatch = dispatch
        with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
            if mode == "ack-drop":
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
                assert result.returncode == 0, f"Group SDK failed: {storage_kind}/{mode}; see {evidence / 'sdk.log'}"
                assert mode == "normal" or injected.is_set(), "Owned reply fixture was not exercised"
            finally:
                server.shutdown()
                thread.join(5)
                assert not thread.is_alive(), "Owned group SDK service failed to stop"
        restored = ServerApplication(**storage)
        group = next(peer for peer in restored.state.conversations.values() if peer.title == "Actual group notify SDK")
        actions = [message for message in group.messages if message.get("pin_action")]
        assert len(actions) == 3
        assert [message["pin_action"]["notify_members"] for message in actions] == [False, True, False]
        assert [message["silent"] for message in actions] == [True, False, True]
        assert attempts.count("message_pin") == 2, "Group request unexpectedly fell back to legacy pin"
        report = {"result": "PASS", "storage": storage_kind, "case": mode, "requests": attempts,
                  "injected": injected.is_set(), "validation_type": "real-product-path; named reply fixtures",
                  "boundary": "Actual static Qt-free SDK and real durable service; malformed/drop/old-provider"
                              " replies explicitly fixture-only. No store/cache/UI or live PostgreSQL acceptance."}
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
            print("[ok] actual group pin SDK", storage, mode, flush=True)
    (args.evidence_dir / "manifest.json").write_text(json.dumps({
        "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(), "cases": rows, "result": "PASS",
    }, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
