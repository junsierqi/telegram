"""Verify Qt-free persisted text intent against real owned service processes.

The raw Core JSON cache and committed ACK drop are explicit fixtures. Production
protected desktop cache/native Retry acceptance belongs to its separate driver.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_message_send_idempotency import PROCESS_TEXT, matching, process_service
from server.server.app import ServerApplication


SOURCES = (
    "client/src/chat/chat_store.h", "client/src/chat/chat_store.cpp",
    "client/src/chat/text_outbox_test.cpp", "client/core/CMakeLists.txt",
    "client/src/backend/text_send_operation.h", "client/src/backend/backend_models.h",
    "client/src/backend/chat_backend.h", "client/src/transport/control_plane_client.cpp",
    "client/src/transport/control_plane_client.h", "scripts/validate_text_outbox.py",
)


def invoke(executable: Path, arguments: list[str]) -> int:
    with subprocess.Popen([str(executable), *arguments], cwd=ROOT,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as process:
        output, error = process.communicate(timeout=40)
        assert process.returncode == 0, f"Core outbox failed: {output} {error}"
        return process.pid


def verify(executable: Path, evidence: Path) -> dict:
    frozen = {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    binary_hash = hashlib.sha256(executable.read_bytes()).hexdigest()
    invoke(executable, [])
    records = []
    for backend in ("json", "sqlite"):
        for scheduled in (False, True):
            with tempfile.TemporaryDirectory(prefix="owned-core-text-outbox-") as temporary:
                directory = Path(temporary)
                storage = ({"state_file": str(directory / "state.json")} if backend == "json"
                           else {"db_file": str(directory / "state.sqlite")})
                cache = directory / "core.json"
                credentials = directory / "owned-credentials"
                with process_service(storage, drop=True) as (address, first_service_pid, await_commit):
                    first_client_pid = invoke(executable, [
                        address[0], str(address[1]), "first-scheduled" if scheduled else "first",
                        str(cache), str(credentials),
                    ])
                    dropped = await_commit()
                before = json.loads(cache.read_text(encoding="utf-8"))
                pending = [message for peer in before["conversations"] for message in peer["messages"]
                           if message.get("send_request_id")]
                assert len(pending) == 1 and pending[0]["delivery_state"] == "failed"
                intent = pending[0]
                key = intent["send_request_id"]
                durable = ServerApplication(**storage)
                assert len(matching(durable, PROCESS_TEXT)) == 1
                receipt = durable.state.message_send_receipts[("u_alice", key)]
                assert dropped == [receipt.message_id] and len(durable.state.message_send_receipts) == 1
                with process_service(storage) as (address, restored_service_pid, _):
                    restored_client_pid = invoke(executable, [
                        address[0], str(address[1]), "recover", str(cache), str(credentials),
                    ])
                assert first_service_pid != restored_service_pid and first_client_pid != restored_client_pid
                final = ServerApplication(**storage)
                messages = matching(final, PROCESS_TEXT)
                assert len(messages) == 1 and messages[0]["message_id"] == receipt.message_id
                assert final.state.message_send_receipts[("u_alice", key)] == receipt
                after = json.loads(cache.read_text(encoding="utf-8"))
                resolved = [message for peer in after["conversations"] for message in peer["messages"]
                            if message["message_id"] == receipt.message_id]
                assert len(resolved) == 1 and resolved[0]["delivery_state"] == "sent"
                assert not any(message.get("send_request_id") for peer in after["conversations"]
                               for message in peer["messages"])
                record = {
                    "backend": backend, "scheduled": scheduled, "passed": True,
                    "service_pids": [first_service_pid, restored_service_pid],
                    "client_pids": [first_client_pid, restored_client_pid],
                    "committed_ack_dropped": True, "original_key_preserved": True,
                    "reply_silent_format_schedule_preserved": True,
                    "one_server_and_local_message": True,
                }
                records.append(record)
                evidence.mkdir(parents=True, exist_ok=True)
                (evidence / "completed-cases.json").write_text(
                    json.dumps(records, indent=2) + "\n", encoding="utf-8")
                print("[ok]", backend, "scheduled" if scheduled else "ordinary", flush=True)
    assert frozen == {name: hashlib.sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES}
    assert binary_hash == hashlib.sha256(executable.read_bytes()).hexdigest()
    return {
        "passed": True, "source_sha256": frozen, "executable_sha256": binary_hash,
        "cases": records, "validation_type": "real-product-path C++/TCP/Python/process/JSON/SQLite",
        "fixture_only": "Raw portable Core JSON cache and explicit committed ACK loss",
        "desktop_retry_accepted": False, "protected_desktop_cache_accepted": False,
    }


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--executable", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    report = verify(args.executable.resolve(), args.evidence_dir)
    (args.evidence_dir / "verification.json").write_text(
        json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print("Persistent Qt-free text intent: four real restart/ACK-loss cases passed")


if __name__ == "__main__":
    main()
