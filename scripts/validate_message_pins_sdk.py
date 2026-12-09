"""Verify the compiled Qt-free pin query/clear client against an owned TCP service."""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import threading
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer
from scripts.validate_group_pin_notifications import send
from scripts.validate_message_pins import set_pin
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer

CASES = ("normal", "actor", "session", "query", "count", "index", "token", "boolean", "pin",
         "duplicate", "selected", "drop", "clear-count", "clear-token", "clear-drop")


def verify(binary: Path, mode: str, kind: str, directory: Path) -> None:
    directory.mkdir(parents=True, exist_ok=False)
    with TemporaryDirectory(prefix="pinned-sdk-") as temporary:
        storage = {"state_file" if kind == "json" else "db_file": str(Path(temporary) / "state")}
        app = ServerApplication(**storage)
        original = app.dispatch
        injected = threading.Event()

        def dispatch(request: dict[str, Any], **options: Any) -> dict[str, Any]:
            response = original(request, **options)
            expected = "message_pins_clear_response" if mode.startswith("clear-") else "message_pins_response"
            if mode == "normal" or mode.endswith("drop") or injected.is_set() or response.get("type") != expected:
                return response
            injected.set()
            response = deepcopy(response)
            body = response["payload"]
            if mode == "actor":
                response["actor_user_id"] = "other-actor"
            elif mode == "session":
                response["session_id"] = "other-session"
            elif mode == "query":
                body["query"]["include_anchor"] = False
            elif mode == "count":
                body["count"] = 0.5
            elif mode == "index":
                body["selected_index"] = body["count"]
            elif mode == "token":
                body["state_token"] = "bad"
            elif mode == "boolean":
                body["can_manage"] = 1
            elif mode == "pin":
                body["conversation"]["messages"][0]["pinned"] = 1
            elif mode == "duplicate":
                body["conversation"]["messages"][1] = deepcopy(body["conversation"]["messages"][0])
            elif mode == "selected":
                body["selected_message"]["message_id"] = "other-target"
            elif mode == "clear-count":
                body["affected_count"] = 1
            elif mode == "clear-token":
                body["expected_token"] = "f" * 64
            else:
                raise AssertionError(mode)
            return response

        app.dispatch = dispatch
        with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
            original_handler = server.RequestHandlerClass
            if mode.endswith("drop"):
                class Stream:
                    def __init__(self, stream: Any) -> None:
                        self.stream = stream

                    def write(self, frame: bytes) -> int:
                        response = json.loads(frame)
                        expected = "message_pins_clear_response" if mode == "clear-drop" else "message_pins_response"
                        if (not injected.is_set() and response.get("type") == expected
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
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            try:
                endpoint = server.server_address
                with Peer(endpoint) as alice:
                    alice.login("alice")
                    for index in range(5):
                        identifier = send(alice, "conv_alice_bob", f"SDK pinned {index}")
                        set_pin(alice, "conv_alice_bob", identifier)
                result = subprocess.run([str(binary), str(endpoint[1]), mode], capture_output=True,
                                        text=True, encoding="utf-8", errors="replace", timeout=120, check=False)
                (directory / "run.log").write_text(result.stdout + result.stderr, encoding="utf-8")
                assert result.returncode == 0, (kind, mode, result.stdout, result.stderr)
                assert mode == "normal" or injected.is_set()
                (directory / "result.json").write_text(json.dumps({
                    "returncode": result.returncode, "case": mode, "store": kind,
                    "rpc_timeout_seconds": 3, "process_timeout_seconds": 120,
                    "boundary": "real-product-path SDK/service; malformed and dropped acknowledgments are controlled fixtures",
                }, indent=2), encoding="utf-8")
            finally:
                server.shutdown()
                worker.join(timeout=5)
        restored = ServerApplication(**storage)
        assert not any(row.get("pinned") for row in restored.state.conversations["conv_alice_bob"].messages)
    print("[ok]", kind, mode, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", required=True, type=Path)
    parser.add_argument("--evidence", required=True, type=Path)
    parser.add_argument("--cases", nargs="+", choices=CASES, default=CASES)
    arguments = parser.parse_args()
    for store in ("json", "sqlite"):
        for case in arguments.cases:
            verify(arguments.binary.resolve(), case, store, arguments.evidence / store / case)
