"""Exercise the actual Qt-free contact SDK against owned TCP and durable services."""

from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import multiprocessing
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_contact_batch import Peer, seed_users
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType


MUTATIONS = (
    "missing-actor",
    "foreign-actor",
    "missing-contacts",
    "null-contacts",
    "object-contacts",
    "nonobject-row",
    "missing-id",
    "typed-id",
    "empty-id",
    "duplicate-id",
    "selected-survivor",
    "typed-name",
    "typed-online",
    "note-string",
    "note-text",
    "note-spans",
    "note-zero-length",
    "note-split-emoji",
    "note-quote-id",
    "note-too-long",
    "unexpected-type",
)


def seed_contacts(app: ServerApplication, endpoint: tuple, ids: dict[str, str]) -> None:
    with Peer(endpoint) as alice:
        alice.login("alice")
        for name in ("bob", "carol", "dana"):
            payload = {
                "target_user_id": ids[name],
                "display_name": "Kept Dana" if name == "dana" else name.title(),
            }
            if name == "dana":
                payload["note"] = {
                    "text": "Keep 中文 🙂",
                    "spans": [{"offset": 8, "length": 2, "tags": "**"}],
                    "blocks": [{"position": 0, "length": 10, "tag": ">", "quote_id": 17}],
                }
            assert (
                alice.request(MessageType.CONTACT_ADD, payload)["type"] == "contact_list_response"
            )


def mutate(envelope: dict, mutation: str, ids: dict[str, str]) -> None:
    payload = envelope["payload"]
    rows = payload["contacts"]
    if mutation == "missing-actor":
        envelope.pop("actor_user_id", None)
    elif mutation == "foreign-actor":
        envelope["actor_user_id"] = ids["bob"]
    elif mutation == "missing-contacts":
        payload.pop("contacts")
    elif mutation == "null-contacts":
        payload["contacts"] = None
    elif mutation == "object-contacts":
        payload["contacts"] = {}
    elif mutation == "nonobject-row":
        rows.append("not-a-contact")
    elif mutation == "missing-id":
        rows[0].pop("user_id")
    elif mutation == "typed-id":
        rows[0]["user_id"] = True
    elif mutation == "empty-id":
        rows[0]["user_id"] = ""
    elif mutation == "duplicate-id":
        rows.append(dict(rows[0]))
    elif mutation == "selected-survivor":
        rows[0]["user_id"] = ids["bob"]
    elif mutation == "typed-name":
        rows[0]["display_name"] = 17
    elif mutation == "typed-online":
        rows[0]["online"] = "false"
    elif mutation == "note-string":
        rows[0]["note"] = "not-a-note"
    elif mutation == "note-text":
        rows[0]["note"]["text"] = 17
    elif mutation == "note-spans":
        rows[0]["note"]["spans"] = {}
    elif mutation == "note-zero-length":
        rows[0]["note"]["spans"][0]["length"] = 0
    elif mutation == "note-split-emoji":
        rows[0]["note"]["spans"][0]["offset"] = 9
        rows[0]["note"]["spans"][0]["length"] = 1
    elif mutation == "note-quote-id":
        rows[0]["note"]["blocks"][0]["quote_id"] = 1.5
    elif mutation == "note-too-long":
        rows[0]["note"]["text"] = "x" * 129
    elif mutation == "unexpected-type":
        envelope["type"] = "unexpected_contact_result"
    else:
        raise AssertionError("Unknown owned contact response fixture")


@contextmanager
def service(app: ServerApplication, ids: dict[str, str], mutation: str = "", *, seed: bool = True):
    with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
        original = server.RequestHandlerClass
        calls: list[list[str]] = []
        correlations: set[str] = set()
        observed: list[str] = []
        writes = [0]
        save = app.contacts_service._save_owner

        def observe_save(*args, **kwargs):
            result = save(*args, **kwargs)
            writes[0] += 1
            return result

        class RequestStream:
            def __init__(self, stream):
                self.stream = stream

            def readline(self, *args):
                data = self.stream.readline(*args)
                if data:
                    envelope = json.loads(data)
                    if envelope.get("type") == "contact_remove_many":
                        calls.append(envelope["payload"]["target_user_ids"])
                        correlations.add(envelope["correlation_id"])
                return data

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class ReplyStream:
            def __init__(self, stream):
                self.stream = stream

            def write(self, data: bytes) -> int:
                envelope = json.loads(data)
                if envelope.get("correlation_id") in correlations and mutation and not observed:
                    observed.append(mutation)
                    if mutation == "drop":
                        return len(
                            data
                        )  # Explicit committed-reply drop on the owned test transport.
                    mutate(envelope, mutation, ids)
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
            if seed:
                seed_contacts(app, server.server_address, ids)
            with patch.object(app.contacts_service, "_save_owner", side_effect=observe_save):
                yield server.server_address, calls, observed, writes
        finally:
            server.shutdown()
            thread.join(5)
            assert not thread.is_alive(), "Owned contact SDK service did not stop"


def invoke(
    binary: Path, endpoint: tuple, mode: str, ids: dict[str, str], recovery: Path | None = None
) -> None:
    command = [
        str(binary),
        endpoint[0],
        str(endpoint[1]),
        mode,
        ids["bob"],
        ids["carol"],
        ids["dana"],
    ]
    if recovery:
        command.append(str(recovery))
    result = subprocess.run(command, capture_output=True, text=True, timeout=25)
    assert result.returncode == 0, (
        f"Actual contact SDK {mode} failed: {result.stdout} {result.stderr}"
    )


def process_worker(pipe, storage: dict, first: bool) -> None:
    try:
        app = ServerApplication(**storage)
        ids = seed_users(app)
        with service(app, ids, "drop" if first else "", seed=first) as (
            endpoint,
            calls,
            observed,
            writes,
        ):
            pipe.send(("ready", endpoint, os.getpid(), ids))
            while True:
                assert pipe.poll(40), "Parent did not stop owned SDK service"
                command = pipe.recv()
                if command == "stop":
                    break
                assert command == "stats"
                pipe.send((calls, observed, writes[0]))
    finally:
        pipe.close()


@contextmanager
def process_service(storage: dict, first: bool):
    context = multiprocessing.get_context("spawn")
    parent, child = context.Pipe()
    process = context.Process(target=process_worker, args=(child, storage, first))
    process.start()
    child.close()
    try:
        assert parent.poll(15), "Owned contact SDK service did not start"
        kind, endpoint, pid, ids = parent.recv()
        assert kind == "ready" and pid == process.pid
        yield endpoint, pid, ids, parent
    finally:
        if process.is_alive():
            parent.send("stop")
        process.join(8)
        if process.is_alive():
            process.terminate()  # Only this fixture's own child.
            process.join(5)
            raise AssertionError("Owned contact SDK service did not stop")
        parent.close()
        assert process.exitcode == 0


def verify(binary: Path, evidence: Path) -> None:
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    results = []
    with tempfile.TemporaryDirectory(prefix="owned-contact-sdk-") as temporary:
        directory = Path(temporary)
        for mode, key, suffix in (
            ("json", "state_file", ".json"),
            ("sqlite", "db_file", ".sqlite"),
        ):
            storage = {key: str(directory / (mode + "-normal" + suffix))}
            app = ServerApplication(**storage)
            ids = seed_users(app)
            with service(app, ids) as (endpoint, calls, observed, writes):
                invoke(binary, endpoint, "normal", ids)
                assert calls == [[ids["bob"], ids["carol"]]] * 2, (
                    "Local invalid/default operation reached wire"
                )
                assert writes[0] == 1 and not observed
            restored = ServerApplication(**storage)
            assert restored.state.contacts["u_alice"] == [ids["dana"]]
            results.append({"case": mode + "-normal", "passed": True})
            storage = {key: str(directory / (mode + "-restart" + suffix))}
            recovery = directory / (mode + "-private-recovery.txt")
            with process_service(storage, True) as (endpoint, first_pid, ids, pipe):
                invoke(binary, endpoint, "first", ids, recovery)
                pipe.send("stats")
                calls, observed, writes = pipe.recv()
                assert (
                    calls == [[ids["bob"], ids["carol"]]] and observed == ["drop"] and writes == 1
                )
            with process_service(storage, False) as (endpoint, second_pid, restored_ids, pipe):
                assert first_pid != second_pid and ids == restored_ids
                invoke(binary, endpoint, "replay", ids, recovery)
                pipe.send("stats")
                calls, observed, writes = pipe.recv()
                assert calls == [[ids["bob"], ids["carol"]]] * 2 and not observed and writes == 0
            results.append(
                {"case": mode + "-restart", "passed": True, "service_pids": [first_pid, second_pid]}
            )
            print(
                "[ok]",
                mode,
                "actual Qt-free SDK/atomic replay/metadata/service restart",
                flush=True,
            )
        for mutation in MUTATIONS:
            storage = {"db_file": str(directory / (mutation + ".sqlite"))}
            app = ServerApplication(**storage)
            ids = seed_users(app)
            with service(app, ids, mutation) as (endpoint, calls, observed, writes):
                invoke(binary, endpoint, "bad-ack", ids)
                assert (
                    calls == [[ids["bob"], ids["carol"]]]
                    and observed == [mutation]
                    and writes[0] == 1
                )
            assert app.state.contacts["u_alice"] == [ids["dana"]]
            results.append({"case": mutation, "passed": True})
            print("[ok]", mutation, "strict real SDK result boundary", flush=True)
    assert hashlib.sha256(binary.read_bytes()).hexdigest() == binary_hash
    evidence.mkdir(parents=True, exist_ok=True)
    (evidence / "verification.json").write_text(
        json.dumps({"binary_sha256": binary_hash, "cases": results}, indent=2) + "\n",
        encoding="utf-8",
    )
    print("passed", len(results), "actual contact SDK cases; native UI remains separate")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    verify(args.binary.resolve(), args.evidence_dir.resolve())
