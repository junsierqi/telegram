"""Exercise canonical poll storage through real service requests and durable reloads.

Storage corruption, legacy migration and shared references are explicit fixtures;
shared-reference fixtures do not accept forwarded polls or cross-copy fanout.
"""
from __future__ import annotations

import json
import sqlite3
import sys
import tempfile
import threading
from contextlib import closing
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_polls import _create, _login, _sync, _vote
from server.server.app import ServerApplication
from server.server.poll_records import read_poll_records


def stored_payload(path: Path, kind: str) -> dict:
    if kind == "json":
        return json.loads(path.read_text(encoding="utf-8"))
    with closing(sqlite3.connect(path)) as connection:
        records = [
            {"poll_id": identifier, "creator_user_id": creator, "data": json.loads(data)}
            for identifier, creator, data in connection.execute(
                "SELECT poll_id, creator_user_id, data_json FROM poll_records")
        ]
        messages = [message for (data,) in connection.execute(
            "SELECT messages_json FROM conversations") for message in json.loads(data)]
    return {"poll_records": records, "conversations": [{"messages": messages}]}


def run_storage(kind: str, directory: Path) -> None:
    path = directory / ("state." + kind)
    storage = {"state_file" if kind == "json" else "db_file": str(path)}
    app = ServerApplication(**storage)
    alice = _login(app, "alice", "alice_pw", "poll-record-alice", 1)
    bob = _login(app, "bob", "bob_pw", "poll-record-bob", 2)
    created = _create(app, alice, "conv_alice_bob", "Canonical?", ["Yes", "No"], 3)
    assert created["type"] == "poll_updated", created
    assert "poll_id" not in created["payload"] and "creator_user_id" not in created["payload"]
    message_id = created["payload"]["message_id"]
    conversation = app.state.conversations["conv_alice_bob"]
    message = next(item for item in conversation.messages if item["message_id"] == message_id)
    identifier = message["poll_id"]
    record = app.state.poll_records[identifier]
    assert record.creator_user_id == alice["user_id"] and message["poll"] is record.data
    assert _vote(app, bob, "conv_alice_bob", message_id, [0], 4)["type"] == "poll_updated"
    baseline = deepcopy(record.data)
    durable = stored_payload(path, kind)
    assert len(durable["poll_records"]) == 1
    stored = next(item for chat in durable["conversations"] for item in chat["messages"]
                  if item["message_id"] == message_id)
    assert stored["poll_id"] == identifier and "poll" not in stored
    assert durable["poll_records"][0]["data"] == baseline
    assert "poll_records" not in _sync(app, bob, 5)["payload"]

    # Failure occurs inside the writer, after canonical bindings are installed.
    with patch.object(app.state, "_write_runtime_state", side_effect=OSError("fixture disk failure")):
        failed = _vote(app, bob, "conv_alice_bob", message_id, [1], 6)
    assert failed["type"] == "error", failed
    assert message["poll"] is record.data and record.data == baseline
    assert stored_payload(path, kind)["poll_records"][0]["data"] == baseline

    with patch.object(app.state, "_write_runtime_state", side_effect=OSError("fixture create failure")):
        failed_create = _create(app, alice, "conv_alice_bob", "Must roll back", ["A", "B"], 8)
    assert failed_create["type"] == "error", failed_create
    assert set(app.state.poll_records) == {identifier}
    assert not any(item["text"] == "Must roll back" for item in conversation.messages)

    staged = threading.Event()
    release = threading.Event()
    snapshot_started = threading.Event()
    snapshot_done = threading.Event()
    errors = []
    original_writer = app.state._write_runtime_state

    def failing_writer() -> None:
        if threading.current_thread().name == "poll-vote":
            staged.set()
            if not release.wait(3):
                raise TimeoutError("fixture did not release vote")
            raise OSError("fixture staged vote write failure")
        original_writer()

    def vote() -> None:
        try:
            response = _vote(app, bob, "conv_alice_bob", message_id, [1], 7)
            assert response["type"] == "error", response
        except BaseException as error:  # noqa: BLE001 -- relay worker failures to the asserting thread
            errors.append(error)

    def snapshot() -> None:
        try:
            snapshot_started.set()
            app.state.save_runtime_state()
            snapshot_done.set()
        except BaseException as error:  # noqa: BLE001 -- relay worker failures to the asserting thread
            errors.append(error)

    with patch.object(app.state, "_write_runtime_state", side_effect=failing_writer):
        voter = threading.Thread(target=vote, name="poll-vote")
        saver = threading.Thread(target=snapshot, name="other-snapshot")
        voter.start()
        try:
            assert staged.wait(3)
            saver.start()
            assert snapshot_started.wait(3)
            assert not snapshot_done.wait(0.1), "Published an uncommitted vote"
        finally:
            release.set()
            voter.join(3)
            if saver.ident is not None:
                saver.join(3)
    assert not errors, errors
    assert not voter.is_alive() and not saver.is_alive() and snapshot_done.is_set()
    assert record.data == baseline
    assert stored_payload(path, kind)["poll_records"][0]["data"] == baseline

    # Fixture-only additional reference verifies identity and durable pruning.
    copied = dict(message, message_id="fixture-poll-reference")
    conversation.messages.append(copied)
    app.state.save_runtime_state()
    restored = ServerApplication(**storage)
    copies = [item for item in restored.state.conversations["conv_alice_bob"].messages
              if item.get("poll_id") == identifier]
    assert len(copies) == 2 and copies[0]["poll"] is copies[1]["poll"]
    assert restored.state.poll_records[identifier].data == baseline
    copies[0]["deleted"] = True
    restored.state.save_runtime_state()
    assert identifier in restored.state.poll_records
    copies[1]["deleted"] = True
    with patch.object(restored.state, "_write_runtime_state", side_effect=OSError("fixture prune failure")):
        try:
            restored.state.save_runtime_state()
        except OSError:
            pass
        else:
            raise AssertionError("Expected failed prune write")
    assert identifier in restored.state.poll_records
    restored.state.save_runtime_state()
    assert not restored.state.poll_records
    assert not ServerApplication(**storage).state.poll_records
    print(f"[ok] {kind}: service votes, wire boundary, rollback, snapshot isolation, reload and pruning")


def legacy_migration(directory: Path) -> None:
    path = directory / "legacy.json"
    app = ServerApplication(state_file=str(path))
    alice = _login(app, "alice", "alice_pw", "legacy-alice", 1)
    result = _create(app, alice, "conv_alice_bob", "Legacy?", ["A", "B"], 2)
    message_id = result["payload"]["message_id"]
    payload = json.loads(path.read_text(encoding="utf-8"))
    records = {entry["poll_id"]: entry for entry in payload.pop("poll_records")}
    for conversation in payload["conversations"]:
        for message in conversation["messages"]:
            if "poll_id" in message:
                message["poll"] = records[message.pop("poll_id")]["data"]
    path.write_text(json.dumps(payload), encoding="utf-8")
    migrated = ServerApplication(state_file=str(path))
    message = next(item for item in migrated.state.conversations["conv_alice_bob"].messages
                   if item["message_id"] == message_id)
    identifier = message["poll_id"]
    assert message["poll"] == next(iter(records.values()))["data"]
    assert stored_payload(path, "json")["poll_records"][0]["poll_id"] == identifier
    assert identifier in ServerApplication(state_file=str(path)).state.poll_records
    corrupted = stored_payload(path, "json")
    corrupted["poll_records"] = []
    path.write_text(json.dumps(corrupted), encoding="utf-8")
    try:
        ServerApplication(state_file=str(path))
    except ValueError:
        pass
    else:
        raise AssertionError("Missing canonical data was silently accepted")
    entry = {"poll_id": "p", "creator_user_id": "alice", "data": {}}
    try:
        read_poll_records([entry, entry])
    except ValueError:
        pass
    else:
        raise AssertionError("Duplicate canonical record was accepted")
    print("[ok] fixture legacy migration is durable; missing and duplicate data rejected")


def sqlite_legacy_migration(directory: Path) -> None:
    path = directory / "legacy.sqlite"
    app = ServerApplication(db_file=str(path))
    alice = _login(app, "alice", "alice_pw", "sqlite-legacy-alice", 1)
    _create(app, alice, "conv_alice_bob", "SQLite legacy?", ["A", "B"], 2)
    baseline = deepcopy(next(iter(app.state.poll_records.values())).data)
    with closing(sqlite3.connect(path)) as connection:
        conversations = connection.execute("SELECT conversation_id, messages_json FROM conversations").fetchall()
        for identifier, body in conversations:
            messages = json.loads(body)
            for message in messages:
                if message.pop("poll_id", None):
                    message["poll"] = baseline
            connection.execute("UPDATE conversations SET messages_json = ? WHERE conversation_id = ?",
                               (json.dumps(messages), identifier))
        connection.execute("DROP TABLE poll_records")
        connection.commit()
    migrated = ServerApplication(db_file=str(path))
    record = next(iter(migrated.state.poll_records.values()))
    assert record.data == baseline and record.creator_user_id == alice["user_id"]
    assert stored_payload(path, "sqlite")["poll_records"][0]["poll_id"] == record.poll_id
    assert record.poll_id in ServerApplication(db_file=str(path)).state.poll_records
    print("[ok] fixture pre-table SQLite embedded polls migrate durably")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="poll-records-") as directory:
        root = Path(directory)
        for kind in ("json", "sqlite"):
            run_storage(kind, root)
        legacy_migration(root)
        sqlite_legacy_migration(root)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
