"""Exercise the Qt-free keyed text SDK against owned TCP/SQLite service.

ACK mutations are explicit fixtures. No desktop retry/persistence acceptance is
inferred from these portable transport checks. Bearer credentials are never logged.
"""
from __future__ import annotations

import argparse
import hashlib
from contextlib import closing, contextmanager
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_message_send_idempotency import process_service
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer


MUTATIONS = {
    "missing_key": ("request_id", None),
    "foreign_key": ("request_id", "another-operation"),
    "numeric_key": ("request_id", 123),
    "missing_replayed": ("replayed", None),
    "numeric_replayed": ("replayed", 0),
    "string_replayed": ("replayed", "false"),
    "null_replayed": ("replayed", "__null__"),
    "foreign_actor": ("sender_user_id", "u_bob"),
    "missing_actor": ("sender_user_id", None),
    "foreign_peer": ("conversation_id", "conv_unrelated"),
    "missing_peer": ("conversation_id", None),
    "empty_message": ("message_id", ""),
    "numeric_message": ("message_id", 1),
    "wrong_type": ("__type__", "conversation_sync"),
}


@contextmanager
def mutated_service(app: ServerApplication, mutation: str):
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        original = server.RequestHandlerClass
        observed = []
        sends = []

        class RequestStream:
            def __init__(self, stream):
                self.stream = stream

            def readline(self, *args):
                data = self.stream.readline(*args)
                if data:
                    envelope = json.loads(data)
                    if envelope.get("type") in {"message_send", "message_send_formatted"}:
                        sends.append(envelope.get("payload", {}).get("request_id"))
                return data

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class ReplyStream:
            def __init__(self, stream):
                self.stream = stream

            def write(self, data: bytes) -> int:
                envelope = json.loads(data)
                payload = envelope.get("payload", {})
                if (envelope.get("type") == "message_deliver"
                        and not envelope.get("correlation_id", "").startswith("push_")
                        and payload.get("request_id") == "owned-sdk-corrupt-ack"):
                    key, value = MUTATIONS[mutation]
                    if key == "__type__":
                        envelope["type"] = value
                    elif value is None:
                        payload.pop(key, None)
                    else:
                        payload[key] = None if value == "__null__" else value
                    observed.append(mutation)
                    encoded = (json.dumps(envelope) + "\n").encode("utf-8")
                    self.stream.write(encoded)
                    return len(data)
                return self.stream.write(data)

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class Handler(original):
            def setup(self):
                super().setup()
                self.wfile = ReplyStream(self.wfile)
                self.rfile = RequestStream(self.rfile)

        server.RequestHandlerClass = Handler
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield server.server_address, observed, sends
        finally:
            server.shutdown()
            thread.join(5)
            assert not thread.is_alive(), "Owned ACK fixture failed to stop"


@contextmanager
def draft_policy_service(mutation: str):
    app = ServerApplication()
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        original = server.RequestHandlerClass
        observed = []
        requests = []

        class RequestStream:
            def __init__(self, stream):
                self.stream = stream

            def readline(self, *args):
                data = self.stream.readline(*args)
                if data:
                    requests.append(json.loads(data))
                return data

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class ReplyStream:
            def __init__(self, stream):
                self.stream = stream

            def write(self, data: bytes) -> int:
                envelope = json.loads(data)
                if envelope.get("type") == "account_features_response":
                    payload = envelope["payload"]
                    observed.append(mutation)
                    if mutation == "absent" or mutation == "recover" and len(observed) == 1:
                        payload.pop("text_send_clear_draft_supported", None)
                    elif mutation == "foreign":
                        payload["user_id"] = "u_bob"
                    elif mutation in {"false", "numeric", "string", "null"}:
                        payload["text_send_clear_draft_supported"] = {
                            "false": False, "numeric": 1, "string": "true", "null": None,
                        }[mutation]
                    self.stream.write((json.dumps(envelope) + "\n").encode("utf-8"))
                    return len(data)
                return self.stream.write(data)

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class Handler(original):
            def setup(self):
                super().setup()
                self.rfile = RequestStream(self.rfile)
                self.wfile = ReplyStream(self.wfile)

        server.RequestHandlerClass = Handler
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield server.server_address, app, observed, requests
        finally:
            server.shutdown()
            thread.join(5)
            assert not thread.is_alive(), "Owned draft policy fixture failed to stop"


def invoke(executable: Path, address: tuple, mode: str, recovery: Path | None = None):
    command = [str(executable), address[0], str(address[1]), mode]
    if recovery is not None:
        command.append(str(recovery))
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=90)
    assert result.returncode == 0, f"Owned SDK {mode} failed: {result.stdout} {result.stderr}"
    return {"mode": mode, "passed": True}


def verify(executable: Path) -> dict:
    sources = (
        "client/src/backend/chat_backend.h", "client/src/backend/backend_models.h",
        "client/src/backend/text_send_operation.h", "client/src/transport/control_plane_client.h",
        "client/src/transport/control_plane_client.cpp", "client/src/transport/text_send_operation_test.cpp",
        "client/core/CMakeLists.txt", "scripts/validate_text_send_sdk.py",
    )
    frozen = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in sources}
    executable_hash = hashlib.sha256(executable.read_bytes()).hexdigest()
    results = []
    with tempfile.TemporaryDirectory(prefix="owned-text-sdk-") as directory:
        root = Path(directory)
        database = root / "state.sqlite"
        storage = {"db_file": str(database)}
        with process_service(storage) as (address, first_pid, _):
            results.append(invoke(executable, address, "normal"))
            results.append(invoke(executable, address, "first", root / "credential"))
        with process_service(storage) as (address, resumed_pid, _):
            assert first_pid != resumed_pid, "Service process was not replaced"
            results.append(invoke(executable, address, "resume", root / "credential"))
        with closing(sqlite3.connect(database)) as connection:
            rows = connection.execute(
                "SELECT request_id, message_id FROM message_send_receipts WHERE user_id = ?",
                ("u_alice",),
            ).fetchall()
        assert len(rows) == 4 and len({message for _, message in rows}) == 4
        assert len([key for key, _ in rows if key == "owned-sdk-restart-1"]) == 1
        # Invalid local calls and the default provider must not reach the server.
        assert not any(key in {"local-invalid-options", "default-provider", "unauthenticated"}
                       for key, _ in rows)
        for mutation in MUTATIONS:
            app = ServerApplication()
            with mutated_service(app, mutation) as (address, observed, sends):
                invoke(executable, address, "bad-ack")
                assert observed == [mutation], "Corrupted ACK fixture was not exercised"
                assert sends == ["owned-sdk-corrupt-ack"], "Invalid local/default-provider send reached wire"
            assert len(app.state.message_send_receipts) == 1
            results.append({"fixture": mutation, "passed": True})
        for mutation in ("supported", "absent", "false", "numeric", "string", "null", "foreign", "recover",
                         "change-user", "change-session"):
            with draft_policy_service(mutation) as (address, app, observed, requests):
                mode = ("policy-" + mutation if mutation in {
                    "supported", "foreign", "recover", "change-user", "change-session",
                } else "policy-unsupported")
                invoke(executable, address, mode)
                expected_queries = 2 if mutation in {"supported", "recover"} else 1
                assert len(observed) == expected_queries, (mutation, observed)
                sends = [item for item in requests if item["type"] in {"message_send", "message_send_formatted"}]
                uploads = [item for item in requests if item["type"].startswith("attachment_upload")]
                assert not uploads, "Text policy refusal started a media upload"
                if mutation == "supported":
                    assert len(sends) == 3 and all(item["payload"].get("clear_draft") is False for item in sends[:2])
                    assert "clear_draft" not in sends[2]["payload"], "Default true changed legacy wire bytes"
                elif mutation == "recover":
                    assert len(sends) == 1 and sends[0]["payload"].get("clear_draft") is False
                else:
                    assert not sends, (mutation, "Refused original false reached wire")
                assert len(app.state.message_send_receipts) == (1 if mutation in {"supported", "recover"} else 0)
                results.append({"draft_policy_fixture": mutation, "passed": True})
    assert frozen == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in sources}
    assert executable_hash == hashlib.sha256(executable.read_bytes()).hexdigest()
    return {
        "passed": True, "cases": results, "source_sha256": frozen,
        "executable_sha256": executable_hash,
        "real_product_path": "Qt-free C++ SDK -> TCP -> Python -> SQLite and actual service PID restart",
        "fixture_only": "Deliberately corrupted committed ACKs and owned test credentials",
        "desktop_retry_accepted": False, "persistent_core_intent_accepted": False,
    }


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--executable", type=Path, required=True)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    report = verify(args.executable.resolve())
    encoded = json.dumps(report, indent=2) + "\n"
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(encoded, encoding="utf-8")
    print(f"Qt-free keyed text SDK: {len(report['cases'])} checks passed")


if __name__ == "__main__":
    main()
