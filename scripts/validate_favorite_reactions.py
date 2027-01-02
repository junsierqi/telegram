"""Exercise owner-private Quick Reaction preferences against an owned TCP service."""
from __future__ import annotations

import argparse
import copy
import json
import subprocess
import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType

GET = MessageType.FAVORITE_REACTION_SETTINGS_GET_REQUEST
UPDATE = MessageType.FAVORITE_REACTION_SETTINGS_UPDATE_REQUEST
CHANGED = MessageType.FAVORITE_REACTION_SETTINGS_CHANGED


def login(peer: Peer, user: str, device: str) -> None:
    response = peer.request(MessageType.LOGIN_REQUEST, {
        "username": user, "password": user + "_pw", "device_id": device,
    })
    assert response["type"] == "login_response", "Owned login failed"
    peer.credential = response["payload"]["session_id"]
    peer.actor = response["payload"]["user_id"]


def read(peer: Peer) -> dict:
    response = peer.request(GET, {})
    assert response["type"] == "favorite_reaction_settings_response"
    assert response["session_id"] == peer.credential
    assert response["actor_user_id"] == peer.actor
    return response["payload"]


def expect_error(response: dict, code: str) -> None:
    assert response["type"] == "error", "Invalid request unexpectedly succeeded"
    assert response["payload"]["code"] == code


def exercise(options: dict, label: str, binary: Path | None = None) -> None:
    app = ServerApplication(**options)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as second, \
            Peer(address) as bob, Peer(address) as guest:
        login(alice, "alice", "favorite-validation-first")
        login(second, "alice", "favorite-validation-second")
        login(bob, "bob", "favorite-validation-other")
        assert alice.credential != second.credential
        original_save = app.state.save_runtime_state
        initial = copy.deepcopy(app.state.account_settings)
        with patch.object(app.state, "save_runtime_state", wraps=original_save) as saves:
            assert read(alice) == read(second) == {"revision": 0, "emoji": None}
            assert saves.call_count == 0 and app.state.account_settings == initial
        expect_error(guest.request(GET, {}), "invalid_session")
        expect_error(alice.request(GET, {}, actor=bob.actor), "session_actor_mismatch")
        expect_error(alice.request(GET, {}, credential="owned-invalid-session"), "invalid_session")
        expect_error(alice.request(GET, {"user_id": bob.actor}), "invalid_input_payload")
        original_fanout = app._fanout_to_users

        def observed_fanout(**kwargs) -> None:
            def independent_snapshot() -> dict:
                with app.state.account_settings_lock, app.state.persistence_guard():
                    return copy.deepcopy(app.state._runtime_payload()["account_settings"])

            with ThreadPoolExecutor(max_workers=1) as observer:
                snapshot = observer.submit(independent_snapshot).result(timeout=3)
            assert snapshot[alice.actor]["favorite_reaction_settings"]["revision"] == kwargs["payload"]["revision"]
            original_fanout(**kwargs)

        revision = 0
        for emoji in ("heart", "fire", "laugh", "sad", "+1"):
            with patch.object(app, "_fanout_to_users", side_effect=observed_fanout):
                response = alice.request(UPDATE, {"revision": revision, "emoji": emoji})
            revision += 1
            expected = {"revision": revision, "emoji": emoji}
            assert response["type"] == "favorite_reaction_settings_response"
            assert response["payload"] == read(second) == expected
            events = [event for event in second.pending if event["type"] == CHANGED]
            assert events and events[-1]["payload"] == expected
            assert events[-1]["session_id"] == second.credential
            assert events[-1]["actor_user_id"] == second.actor
        assert read(bob) == {"revision": 0, "emoji": None}
        assert not any(event["type"] == CHANGED for event in bob.pending)
        with patch.object(app.state, "save_runtime_state", wraps=original_save) as saves:
            assert alice.request(UPDATE, {"revision": revision, "emoji": "+1"})["payload"] == {
                "revision": revision, "emoji": "+1",
            }
            assert saves.call_count == 0
        for bad in ({"revision": True, "emoji": "heart"},
                    {"revision": -1, "emoji": "heart"},
                    {"revision": 2_147_483_648, "emoji": "heart"},
                    {"revision": 1.5, "emoji": "heart"},
                    {"revision": revision, "emoji": "unknown"},
                    {"revision": revision, "emoji": None},
                    {"revision": revision, "emoji": "heart", "user_id": bob.actor}):
            expect_error(alice.request(UPDATE, bad), "invalid_input_payload")
        expect_error(alice.request(UPDATE, {"revision": 0, "emoji": "heart"}),
                     "favorite_reaction_settings_conflict")

        # Deliberately seeded metadata verifies compatibility with other settings.
        with app.state.account_settings_lock, app.state.persistence_guard():
            app.state.account_settings[alice.actor]["favorite_fixture_metadata"] = {"keep": [1, 2]}
            app.state.account_settings[alice.actor]["favorite_reaction_settings"]["future"] = "keep"
            original_save()
        before = copy.deepcopy(app.state.account_settings)

        snapshot_started = threading.Event()
        snapshots = []

        def independent_save() -> dict:
            snapshot_started.set()
            with app.state.persistence_guard():
                snapshot = copy.deepcopy(app.state._runtime_payload()["account_settings"])
                original_save()
                return snapshot

        with ThreadPoolExecutor(max_workers=1) as observer:
            def fail_save() -> None:
                assert app.state.account_settings[alice.actor]["favorite_reaction_settings"]["emoji"] == "heart"
                future = observer.submit(independent_save)
                snapshots.append(future)
                assert snapshot_started.wait(3), "Independent snapshot did not start"
                assert not future.done(), "Independent snapshot published an uncommitted preference"
                raise OSError("Owned pre-write failure")

            with patch.object(app.state, "save_runtime_state", side_effect=fail_save):
                expect_error(alice.request(UPDATE, {"revision": revision, "emoji": "heart"}), "unknown")
            assert snapshots[0].result(timeout=3) == before
        assert app.state.account_settings == before
        assert read(second) == {"revision": revision, "emoji": "+1"}
        reopened = ServerApplication(**options)
        assert reopened.state.account_settings == before

        # Two independent sockets compete for the same revision, through real dispatch.
        with ThreadPoolExecutor(max_workers=2) as workers:
            first = workers.submit(alice.request, UPDATE, {"revision": revision, "emoji": "heart"})
            other = workers.submit(second.request, UPDATE, {"revision": revision, "emoji": "fire"})
            results = [first.result(timeout=10), other.result(timeout=10)]
        assert sum(result["type"] == "favorite_reaction_settings_response" for result in results) == 1
        failed = next(result for result in results if result["type"] == "error")
        expect_error(failed, "favorite_reaction_settings_conflict")
        expected = read(alice)
        assert expected == read(second) and expected["revision"] == revision + 1
        persisted = app.state.account_settings[alice.actor]
        assert persisted["favorite_fixture_metadata"] == {"keep": [1, 2]}
        assert persisted["favorite_reaction_settings"]["future"] == "keep"
        if binary is not None:
            subprocess.run([str(binary), str(address[1])], check=True, timeout=45)
            expected = read(alice)
    reopened = ServerApplication(**options)
    assert reopened.favorite_reactions.get("u_alice") == expected
    assert reopened.favorite_reactions.get("u_bob") == {"revision": 0, "emoji": None}
    # Explicit stored-record fixtures exercise unavailable/capacity boundaries.
    with local_server(reopened) as address, Peer(address) as owner:
        login(owner, "alice", "favorite-validation-capacity")
        original_record = copy.deepcopy(reopened.state.account_settings[owner.actor])
        try:
            for malformed in (None, [], {"revision": True, "emoji": "heart"},
                              {"revision": 0, "emoji": "heart"},
                              {"revision": 1, "emoji": None}):
                with reopened.state.account_settings_lock, reopened.state.persistence_guard():
                    reopened.state.account_settings[owner.actor]["favorite_reaction_settings"] = malformed
                expect_error(owner.request(GET, {}), "unknown")
                expect_error(owner.request(UPDATE, {"revision": 0, "emoji": "heart"}), "unknown")
            with reopened.state.account_settings_lock, reopened.state.persistence_guard():
                reopened.state.account_settings[owner.actor]["favorite_reaction_settings"] = {
                    "revision": 2_147_483_647, "emoji": "heart",
                }
            with patch.object(reopened.state, "save_runtime_state") as saves:
                assert owner.request(UPDATE, {"revision": 2_147_483_647, "emoji": "heart"})["payload"] == {
                    "revision": 2_147_483_647, "emoji": "heart",
                }
                expect_error(owner.request(UPDATE, {"revision": 2_147_483_647, "emoji": "fire"}),
                             "favorite_reaction_settings_conflict")
                assert saves.call_count == 0
        finally:
            with reopened.state.account_settings_lock, reopened.state.persistence_guard():
                reopened.state.account_settings[owner.actor] = original_record
    print(f"[ok] {label}: real TCP ownership, five choices, CAS, guarded rollback/snapshot, post-commit fanout and reopen")


def _malformed_sdk_case(binary: Path, folder: Path, fault: str) -> None:
    mode = "update" if fault in ("null-choice", "ack-ahead", "ack-choice") else "read"
    app = ServerApplication(state_file=str(folder / ("malformed-" + fault + ".json")))
    changed = []

    def configure(server) -> None:
        original = server.RequestHandlerClass

        class ResponseStream:
            def __init__(self, stream):
                self.stream = stream

            def write(self, data: bytes) -> int:
                response = json.loads(data)
                fields = response.get("payload", {})
                selected = response.get("type") == "favorite_reaction_settings_response"
                selected = selected and (mode == "read" or fields.get("revision", 0) > 0)
                if selected and not changed:
                    changed.append(fault)
                    if fault == "actor":
                        response["actor_user_id"] = "u_bob"
                    elif fault == "session":
                        response["session_id"] = "owned-other-session"
                    elif fault == "type":
                        response["type"] = "favorite_reaction_settings_changed"
                    elif fault == "payload":
                        response["payload"] = []
                    elif fault == "revision-bool":
                        fields["revision"] = True
                    elif fault == "revision-fraction":
                        fields["revision"] = .5
                    elif fault == "revision-large":
                        fields["revision"] = 2_147_483_648
                    elif fault == "missing-emoji":
                        fields.pop("emoji")
                    elif fault == "emoji-type":
                        fields["emoji"] = False
                    elif fault == "null-choice":
                        fields["emoji"] = None
                    elif fault == "ack-ahead":
                        fields["revision"] = 2
                    elif fault == "ack-choice":
                        fields["emoji"] = "heart"
                    encoded = (json.dumps(response) + "\n").encode("utf-8")
                    self.stream.write(encoded)
                    return len(data)
                return self.stream.write(data)

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class Handler(original):
            def setup(self) -> None:
                super().setup()
                self.wfile = ResponseStream(self.wfile)

        server.RequestHandlerClass = Handler

    with local_server(app, configure) as address:
        subprocess.run([str(binary), str(address[1]), mode], check=True, timeout=45)
    assert changed == [fault], "Owned malformed response adapter did not execute"


def malformed_sdk(binary: Path, folder: Path) -> None:
    # Owned response adapters exercise the SDK's error result, not just test assertions.
    faults = ("actor", "session", "type", "payload", "revision-bool", "revision-fraction",
              "revision-large", "missing-emoji", "emoji-type", "null-choice", "ack-ahead", "ack-choice")
    for fault in faults:
        _malformed_sdk_case(binary, folder, fault)
    print("[ok] fixture-only malformed owned responses: typed SDK rejects identity, shape and ACK mismatch")


def process_restart(folder: Path, evidence: Path, storage: str) -> None:
    from scripts.validate_server_entrypoint import cli_server

    folder.mkdir()
    evidence.mkdir(parents=True)
    credentials = []
    with cli_server(folder, evidence, "before-restart", storage, None) as (first, address):
        first_pid = first.pid
        with Peer(address) as owner, Peer(address) as second, Peer(address) as other:
            login(owner, "alice", "favorite-process-first")
            login(second, "alice", "favorite-process-second")
            login(other, "bob", "favorite-process-other")
            assert read(owner) == {"revision": 0, "emoji": None}
            for revision, emoji in ((0, "heart"), (1, "fire")):
                result = owner.request(UPDATE, {"revision": revision, "emoji": emoji})
                assert result["type"] == "favorite_reaction_settings_response"
            assert read(second) == {"revision": 2, "emoji": "fire"}
            credentials = [(peer.credential, peer.actor) for peer in (owner, second, other)]
    assert first.poll() is not None
    with cli_server(folder, evidence, "after-restart", storage, None) as (restarted, address):
        assert restarted.pid != first_pid
        with Peer(address) as owner, Peer(address) as second, Peer(address) as other:
            for peer, identity in zip((owner, second, other), credentials, strict=True):
                peer.credential, peer.actor = identity
            assert read(owner) == read(second) == {"revision": 2, "emoji": "fire"}
            assert read(other) == {"revision": 0, "emoji": None}
            result = owner.request(UPDATE, {"revision": 2, "emoji": "sad"})
            assert result["type"] == "favorite_reaction_settings_response"
            assert read(second) == {"revision": 3, "emoji": "sad"}
            assert read(other) == {"revision": 0, "emoji": None}
            assert any(event["type"] == CHANGED and event["payload"]["emoji"] == "sad"
                       for event in second.pending)
    assert restarted.poll() is not None
    print(f"[ok] {storage}: distinct actual CLI processes, durable preference and existing credentials")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--pg-dsn", help="Explicit owned test PostgreSQL instance with fresh favorite data")
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    binary = args.binary.resolve(strict=True) if args.binary else None
    with tempfile.TemporaryDirectory(prefix="telegram-favorite-reactions-") as temporary:
        folder = Path(temporary)
        exercise({"state_file": str(folder / "state.json")}, "JSON", binary)
        exercise({"db_file": str(folder / "state.sqlite")}, "SQLite", binary)
        if args.pg_dsn:
            exercise({"pg_dsn": args.pg_dsn}, "owned PostgreSQL", binary)
        if binary is not None:
            malformed_sdk(binary, folder)
        evidence = args.evidence_dir or folder / "process-evidence"
        for storage in ("json", "sqlite"):
            process_restart(folder / ("process-" + storage), evidence / storage, storage)


if __name__ == "__main__":
    main()
