"""Verify the Qt-free call settings SDK against real durable local TCP services."""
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

FAULTS = ("missing", "numeric", "string", "null", "payload", "wrong_type", "wrong_session",
          "missing_session", "wrong_actor", "missing_actor", "error")
CASES = ("normal", "update-drop", *(operation + "-" + fault
                                  for operation in ("get", "update") for fault in FAULTS))


def verify(binary: Path, evidence: Path, storage_kind: str, mode: str) -> dict[str, Any]:
    evidence.mkdir(parents=True, exist_ok=False)
    attempts: list[str] = []
    injected = threading.Event()
    with TemporaryDirectory(prefix="call-settings-sdk-") as temporary:
        storage = {"state_file" if storage_kind == "json" else "db_file": str(Path(temporary) / "state")}
        app = ServerApplication(**storage)
        original_dispatch = app.dispatch

        def dispatch(request: dict[str, Any], **options: Any) -> dict[str, Any]:
            response = original_dispatch(request, **options)
            operation = request.get("type", "")
            if operation.startswith("session_call_settings_"):
                attempts.append(operation)
            target = "session_call_settings_" + ("update_request" if mode.startswith("update-") else "get_request")
            if (mode not in ("normal", "update-drop") and not injected.is_set()
                    and operation == target and response.get("type") == "session_call_settings"):
                injected.set()
                response = deepcopy(response)
                fault = mode.split("-", 1)[1]
                if fault == "missing":
                    response["payload"].pop("calls_disabled")
                elif fault in ("numeric", "string", "null"):
                    response["payload"]["calls_disabled"] = {"numeric": 1, "string": "false", "null": None}[fault]
                elif fault == "payload":
                    response["payload"] = []
                elif fault == "wrong_type":
                    response["type"] = "profile_response"
                elif fault == "wrong_session":
                    response["session_id"] = "owned-other-session"
                elif fault == "missing_session":
                    response.pop("session_id")
                elif fault == "wrong_actor":
                    response["actor_user_id"] = "u_bob"
                elif fault == "missing_actor":
                    response.pop("actor_user_id")
                elif fault == "error":
                    response["type"] = "error"
                    response["payload"] = {"code": "unknown", "message": "Owned reply fixture"}
                else:
                    raise AssertionError("Unknown owned SDK reply fixture")
            return response

        app.dispatch = dispatch
        with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
            if mode == "update-drop":
                original_handler = server.RequestHandlerClass

                class Stream:
                    def __init__(self, stream: Any) -> None:
                        self.stream = stream

                    def write(self, frame: bytes) -> int:
                        response = json.loads(frame)
                        if (not injected.is_set() and response.get("type") == "session_call_settings"
                                and response.get("payload", {}).get("calls_disabled") is True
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
        flags = sorted(session.calls_disabled for session in reloaded.state.sessions.values()
                       if session.user_id == "u_alice" and session.device_id == "call-settings-sdk")
        assert flags == [False, True], "Durable current-authorization isolation lost"
        assert all(record.outcome == "ended" for record in reloaded.state.call_history.values())
        report = {"validation_type": "real-product-path; first-reply fault fixture explicitly named",
                  "storage": storage_kind, "case": mode, "injected": injected.is_set(),
                  "requests": attempts, "result": "PASS",
                  "boundary": "Actual Qt-free SDK and real service/durable reload; corrupted reply is not"
                              " fabricated service success. No desktop UI, independent process restart or live PostgreSQL claim."}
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
            print("[ok] actual call settings SDK", storage, mode, flush=True)
    (args.evidence_dir / "manifest.json").write_text(json.dumps({
        "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(), "cases": rows, "result": "PASS",
    }, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
