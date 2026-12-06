"""Verify atomic pin/archive preferences over TCP and durable local storage."""

from __future__ import annotations

import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Any, Self
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_channel_service import snapshot
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType, ServiceError

CONVERSATION_ID = "conv_alice_bob"
FLAGS = {
    "pinned": MessageType.CONVERSATION_PIN_TOGGLE_REQUEST,
    "archived": MessageType.CONVERSATION_ARCHIVE_TOGGLE_REQUEST,
}


def toggle(peer: Peer, flag: str, value: bool) -> dict:
    return peer.request(FLAGS[flag], {"conversation_id": CONVERSATION_ID, flag: value})


def stored_flags(app: ServerApplication, user_id: str = "u_alice") -> dict[str, bool]:
    service = app.conversation_flags_service
    return {
        "pinned": service.is_pinned(user_id, CONVERSATION_ID),
        "archived": service.is_archived(user_id, CONVERSATION_ID),
    }


def check_storage(storage: dict[str, str]) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        for flag, message_type in FLAGS.items():
            for desired in (True, False):
                assert toggle(alice, flag, not desired)["payload"][flag] is not desired
                before = stored_flags(app)
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned write failure")):
                    response = toggle(alice, flag, desired)
                assert response["type"] == "error" and response["payload"]["code"] == "unknown", response
                assert stored_flags(app) == before, "Failed write changed live preferences"
                assert stored_flags(ServerApplication(**storage)) == before, "Failed write changed durable preferences"
                assert {key: snapshot(alice, CONVERSATION_ID)[key] for key in FLAGS} == before
                assert not any(stored_flags(app, bob.actor).values()), "Owner preference leaked to another account"

                response = toggle(alice, flag, desired)
                assert response["type"] == message_type.value.replace("_request", "_response"), response
                assert response["payload"][flag] is desired
                expected = {**before, flag: desired}
                assert stored_flags(ServerApplication(**storage)) == expected, "Healthy retry was not durable"
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("no-op must not write")) as save:
                    assert toggle(alice, flag, desired)["payload"][flag] is desired
                    save.assert_not_called()
                assert stored_flags(app) == expected

        for flag, message_type in FLAGS.items():
            response = alice.request(message_type, {"conversation_id": "missing-conversation", flag: True})
            assert response["type"] == "error" and response["payload"]["code"] == "unknown_conversation"


class ObservedLock:
    """Report a real failed nonblocking acquisition before waiting for the lock."""

    def __init__(self, lock: Any, watched_thread: str) -> None:
        self.lock = lock
        self.watched_thread = watched_thread
        self.attempted = threading.Event()
        self.blocked = threading.Event()

    def __enter__(self) -> Self:
        if threading.current_thread().name == self.watched_thread:
            if self.lock.acquire(blocking=False):
                self.attempted.set()
                return self
            self.blocked.set()
            self.attempted.set()
        self.lock.acquire()
        return self

    def __exit__(self, *unused: object) -> None:
        self.lock.release()


def check_publication(storage: dict[str, str], flag: str, desired: bool) -> None:
    app = ServerApplication(**storage)
    service = app.conversation_flags_service
    setter = service.set_pinned if flag == "pinned" else service.set_archived
    setter("u_alice", CONVERSATION_ID, not desired)
    before = stored_flags(app)
    domain = ObservedLock(service._lock, "flag-reader")
    persistence = ObservedLock(app.state._persistence_lock, "flag-snapshot")
    staged = threading.Event()
    release = threading.Event()
    original_save = app.state.save_runtime_state
    values: dict[str, object] = {}

    def fail_owned_save() -> None:
        if threading.current_thread().name == "flag-writer":
            staged.set()
            assert release.wait(5), "Fixture did not release owned save"
            raise OSError("held owned write failure")
        original_save()

    def write() -> None:
        threading.current_thread().name = "flag-writer"
        try:
            setter("u_alice", CONVERSATION_ID, desired)
        except ServiceError as error:
            assert error.code == ErrorCode.UNKNOWN
            values["write_error"] = True

    def read() -> None:
        threading.current_thread().name = "flag-reader"
        values["read"] = stored_flags(app)

    def save_snapshot() -> None:
        threading.current_thread().name = "flag-snapshot"
        original_save()

    with (
        patch.object(service, "_lock", domain),
        patch.object(app.state, "_persistence_lock", persistence),
        patch.object(app.state, "save_runtime_state", side_effect=fail_owned_save),
        ThreadPoolExecutor(max_workers=3) as workers,
    ):
        writer = workers.submit(write)
        try:
            assert staged.wait(5), "Mutation did not reach persistence"
            reader = workers.submit(read)
            saver = workers.submit(save_snapshot)
            assert domain.attempted.wait(5) and domain.blocked.is_set(), "Reader entered staged flag state"
            assert persistence.attempted.wait(5) and persistence.blocked.is_set(), "Competing snapshot entered staged flag state"
        finally:
            release.set()
        writer.result(timeout=5)
        reader.result(timeout=5)
        saver.result(timeout=5)
    assert values == {"write_error": True, "read": before}, values
    assert stored_flags(app) == before
    assert stored_flags(ServerApplication(**storage)) == before, "Competing snapshot persisted failed flag"


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="conversation-flag-transactions-") as directory:
        for name, storage in (
            ("JSON", {"state_file": str(Path(directory) / "state.json")}),
            ("SQLite", {"db_file": str(Path(directory) / "state.sqlite")}),
        ):
            check_storage(storage)
            print(f"[ok] {name} real TCP pin/archive rollback, retry, no-op, isolation and reload", flush=True)
            for flag in FLAGS:
                for desired in (True, False):
                    check_publication(storage, flag, desired)
            print(f"[ok] {name} failed staged flags exclude concurrent reader and durable snapshot", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
