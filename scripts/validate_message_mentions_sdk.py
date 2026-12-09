"""Exercise real typed mention SDK receipts, including declared post-commit reply faults."""
from __future__ import annotations

import argparse
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import threading

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType

FAULTS = ("basic", "owner", "row-owner", "session", "actor", "conversation", "message",
          "boolean", "count", "version", "duplicate", "missing", "empty", "drop")


def verify(binary: Path, storage: dict[str, str], fault: str) -> None:
    app = ServerApplication(**storage)
    charlie = app.auth_service.register(
        username="charlie", password="charlie_pw", display_name="Charlie",
        device_id="mentions-sdk-registration",
    )
    original = app.dispatch
    versions: list[int] = []
    requests: list[dict] = []
    dropped = threading.Event()

    def dispatch(request: dict, **options) -> dict:
        response = original(request, **options)
        if request.get("type") != "message_mentions_read_request":
            return response
        assert response["type"] == "message_mentions_read_response", response
        requests.append(deepcopy(request["payload"]))
        versions.append(app.state.conversations[request["payload"]["conversation_id"]].change_seq)
        if len(requests) != 1:
            return response
        payload = response["payload"]
        if fault == "owner":
            payload["mention_state"]["user_id"] = "foreign-owner"
        elif fault == "row-owner":
            payload["messages"][0]["mention_status"]["user_id"] = "foreign-owner"
        elif fault in ("session", "actor"):
            response["session_id" if fault == "session" else "actor_user_id"] = "foreign-owner"
        elif fault == "conversation":
            payload["conversation_id"] = payload["mention_state"]["conversation_id"] = "other-cid"
        elif fault == "message":
            payload["messages"][0]["message_id"] = "other-mid"
        elif fault == "boolean":
            payload["messages"][0]["mention_status"]["unread"] = "false"
        elif fault == "count":
            payload["mention_state"]["unread_count"] = -1
        elif fault == "version":
            payload["messages"][0]["mention_status"]["version"] += 1
        elif fault == "duplicate":
            payload["messages"].append(deepcopy(payload["messages"][0]))
        elif fault == "missing":
            payload.pop("messages")
        elif fault == "empty":
            payload["messages"] = []
        return response

    app.dispatch = dispatch
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        if fault == "drop":
            original_handler = server.RequestHandlerClass

            class Stream:
                def __init__(self, stream) -> None:
                    self.stream = stream

                def write(self, frame: bytes) -> int:
                    response = json.loads(frame)
                    if (not dropped.is_set() and response.get("type") == "message_mentions_read_response"
                            and response.get("correlation_id", "").startswith("rpc_")):
                        dropped.set()
                        return len(frame)
                    return self.stream.write(frame)

                def __getattr__(self, name):
                    return getattr(self.stream, name)

            class Handler(original_handler):
                def setup(self) -> None:
                    super().setup()
                    self.wfile = Stream(self.wfile)

            server.RequestHandlerClass = Handler
        serving = threading.Thread(target=server.serve_forever, daemon=True)
        serving.start()
        try:
            with Peer(server.server_address) as alice:
                alice.login("alice")
                result = alice.request(MessageType.CONVERSATION_CREATE, {
                    "title": "Owned SDK group", "participant_user_ids": ["u_bob", charlie["user_id"]],
                })
                assert result["type"] == "conversation_updated", result
                cid = result["payload"]["conversation_id"]
            completed = subprocess.run(
                [str(binary), server.server_address[0], str(server.server_address[1]), cid, fault],
                cwd=ROOT, timeout=90, check=False,
            )
            assert completed.returncode == 0, (fault, completed.returncode)
            assert len(requests) == 2 and requests[0] == requests[1]
            assert versions[0] == versions[1], "No-op retry advanced the durable version"
            if fault == "drop":
                assert dropped.is_set(), "No committed reply was dropped"
            durable = ServerApplication(**storage)
            row = durable.state.conversations[cid].messages[-1]
            assert row["mention_read_user_ids"] == ["u_bob"]
            assert durable.state.conversations[cid].change_seq == versions[-1]
        finally:
            server.shutdown()
            serving.join(timeout=5)
    print("typed mention SDK/retry/durable state ok", next(iter(storage)), fault, flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--fault", choices=FAULTS, action="append")
    args = parser.parse_args()
    binary = args.binary.resolve()
    if not binary.is_file():
        parser.error("--binary must name the built mention transport test")
    with TemporaryDirectory(prefix="mention-sdk-") as directory:
        for key, extension in (("state_file", "json"), ("db_file", "sqlite")):
            for fault in args.fault or FAULTS:
                verify(binary, {key: str(Path(directory) / (fault + "." + extension))}, fault)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
