"""Verify public conversation names through production service and portable SDK."""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import threading
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))

from scripts.validate_connection_resume import Peer, local_server, process_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType, make_envelope
from server.server.state import (
    ConversationHistoryView,
    ConversationRecord,
    InMemoryState,
    UserRecord,
)


def seed_user_names_fixture(state: InMemoryState) -> None:
    users = {
        "u_former": ("former", "Former café 中文"),
        "u_hidden_name": ("hiddenname", "Hidden Former Member"),
        "u_deleted_name": ("deletedname", "Deleted Message Author"),
        "u_scheduled_name": ("scheduledname", "Scheduled Author"),
        "opaque_phone": ("phone:+15550001111", "+15550001111"),
        "opaque_email": ("email:hidden@example.test", "Email Member"),
        "u_private_name": ("privatename", "Private Name"),
    }
    for identifier, (username, name) in users.items():
        state.users[identifier] = UserRecord(identifier, username, state.users["u_bob"].password_hash, name)
    state.users["opaque_email"].email = "hidden@example.test"

    def message(identifier: str, sender: str, **extra: object) -> dict:
        return {"message_id": identifier, "sender_user_id": sender,
                "text": "Names fixture " + identifier, "created_at_ms": 1700000000000, **extra}

    state.conversations["names_room"] = ConversationRecord(
        conversation_id="names_room", participant_user_ids=["u_alice", "u_bob", "opaque_phone", "opaque_email"],
        title="Public names", peer_kind="group", roles={"u_alice": "owner", "u_bob": "member"},
        messages=[message("names_bob", "u_bob"), message("names_former", "u_former"),
                  message("names_hidden", "u_hidden_name"),
                  message("names_deleted", "u_deleted_name", deleted=True),
                  message("names_scheduled", "u_scheduled_name", scheduled=True, scheduled_at_ms=4102444800000)],
    )
    state.history_views[("u_alice", "names_room")] = ConversationHistoryView(
        "u_alice", "names_room", 1, False, {"names_hidden"},
    )
    state.conversations["names_private"] = ConversationRecord(
        conversation_id="names_private", participant_user_ids=["u_bob", "u_private_name"],
        messages=[message("names_secret", "u_private_name")],
    )


def request(app: ServerApplication, kind: MessageType, payload: dict, session: str = "", actor: str = "") -> dict:
    envelope = make_envelope(kind, correlation_id="names-direct", sequence=1, session_id=session, actor_user_id=actor)
    envelope["payload"] = payload
    return app.dispatch(envelope)


def login(app: ServerApplication, name: str) -> tuple[str, str]:
    response = request(app, MessageType.LOGIN_REQUEST,
                       {"username": name, "password": name + "_pw", "device_id": "names-direct-" + name})
    assert response["type"] == "login_response"
    return response["payload"]["session_id"], response["payload"]["user_id"]


def direct_checks() -> int:
    app = ServerApplication()
    seed_user_names_fixture(app.state)
    alice, actor = login(app, "alice")
    bob, bob_actor = login(app, "bob")

    def sync(session: str, owner: str) -> dict:
        response = request(app, MessageType.CONVERSATION_SYNC, {}, session, owner)
        assert response["type"] == "conversation_sync"
        return {row["conversation_id"]: row for row in response["payload"]["conversations"]}

    peers = sync(alice, actor)
    names = peers["names_room"]["user_display_names"]
    assert names["u_bob"] == "Bob" and names["u_former"] == "Former café 中文"
    assert names["opaque_phone"] == "New user" and names["opaque_email"] == "Email Member"
    assert not {"u_hidden_name", "u_deleted_name", "u_scheduled_name", "u_private_name"} & names.keys()
    assert "hidden@example.test" not in json.dumps(names) and "+15550001111" not in json.dumps(names)
    assert "names_private" not in peers
    assert app.chat_service.conversation_user_display_names("names_private", actor) == {}
    assert "u_hidden_name" in sync(bob, bob_actor)["names_room"]["user_display_names"]

    def versions() -> dict:
        return {key: (row.change_seq, deepcopy(row.changes)) for key, row in app.state.conversations.items()}

    def rename(value: object) -> dict:
        return request(app, MessageType.PROFILE_UPDATE_REQUEST, {"display_name": value}, bob, bob_actor)

    before = versions()
    with patch.object(app, "_fanout_to_conversation", wraps=app._fanout_to_conversation) as fanout:
        response = rename("Renamed Bob")
        assert response["type"] == "profile_response" and fanout.call_count > 0
        for call in fanout.call_args_list:
            descriptor = call.kwargs["payload"]
            assert not descriptor.full_snapshot and not descriptor.messages
            projected = deepcopy(descriptor)
            app._apply_conversation_preferences(actor, projected)
            if projected.conversation_id == "names_room":
                assert "u_hidden_name" not in projected.user_display_names
    assert versions() != before and sync(alice, actor)["names_room"]["user_display_names"]["u_bob"] == "Renamed Bob"
    before = versions()
    assert rename("Renamed Bob")["type"] == "profile_response" and versions() == before
    for value in ("", " ", "a" * 65, 17):
        assert rename(value)["type"] == "error" and versions() == before
    assert app.auth_service.update_display_name("u_bob", "Renamed Bob").display_name == "Renamed Bob"
    with (
        patch.object(app.state, "save_runtime_state", side_effect=RuntimeError("owned persistence failure")),
        patch.object(app, "_fanout_to_conversation", wraps=app._fanout_to_conversation) as fanout,
    ):
        assert rename("Must roll back")["type"] == "error" and not fanout.called
    assert app.state.users["u_bob"].display_name == "Renamed Bob" and versions() == before

    entered, release, read_done = threading.Event(), threading.Event(), threading.Event()
    failures: list[Exception] = []
    snapshots = []

    def fail_save() -> None:
        entered.set()
        if not release.wait(5):
            raise TimeoutError("Snapshot isolation fixture did not release the real mutation")
        raise RuntimeError("owned concurrent persistence failure")

    def mutate() -> None:
        try:
            assert rename("Uncommitted Bob")["type"] == "error"
        except Exception as error:  # noqa: BLE001 - return worker failures to the owning test
            failures.append(error)

    def read() -> None:
        try:
            snapshots.append(app.chat_service._descriptor(
                app.state.conversations["names_room"], viewer_user_id=actor,
            ))
        except Exception as error:  # noqa: BLE001 - return worker failures to the owning test
            failures.append(error)
        finally:
            read_done.set()

    with patch.object(app.state, "save_runtime_state", fail_save):
        writer = threading.Thread(target=mutate)
        reader = threading.Thread(target=read)
        writer.start()
        try:
            assert entered.wait(5), "The real rename did not reach its persistence boundary"
            reader.start()
            assert not read_done.wait(0.1), "Descriptor exposed an uncommitted name/version"
        finally:
            release.set()
            writer.join(5)
            if reader.ident is not None:
                reader.join(5)
        assert not writer.is_alive() and not reader.is_alive() and not failures, failures
    assert snapshots and all(row.user_display_names.get("u_bob", "Renamed Bob") == "Renamed Bob" for row in snapshots)
    assert versions() == before
    print("[ok] public names: visibility/history, sanitation, live metadata, no-op/invalid, rollback and snapshot isolation")
    return 9


def portable_checks(binary: Path, evidence: Path) -> dict:
    owned = evidence / "sdk"
    owned.mkdir()
    database = owned / "fixture.sqlite"
    app = ServerApplication(db_file=str(database))
    seed_user_names_fixture(app.state)
    app.state.save_runtime_state()
    del app
    cache = owned / "alice.cache"
    process_ids = []
    checks = []
    for mode in ("prepare", "resume"):
        with process_server(owned) as (address, process_id):
            process_ids.append(process_id)
            result = subprocess.run(
                [str(binary.resolve()), address[0], str(address[1]), str(cache), mode],
                cwd=REPO, capture_output=True, text=True, timeout=30, check=False,
            )
            (evidence / (mode + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
            assert result.returncode == 0, result.stdout + result.stderr
            checks.append({"mode": mode, "return_code": result.returncode})
            if mode == "prepare":
                with Peer(address) as bob:
                    bob.login("bob")
                    response = bob.request(MessageType.PROFILE_UPDATE_REQUEST, {"display_name": "Offline Bob"})
                    assert response["type"] == "profile_response"
    assert len(set(process_ids)) == 2, "The service process was not replaced"
    restored = InMemoryState(db_file=str(database), seed_defaults=False)
    assert restored.users["u_bob"].display_name == "Offline Bob"
    assert restored.conversations["names_room"].change_seq >= 2
    app = ServerApplication()
    seed_user_names_fixture(app.state)
    dispatch = app.dispatch

    def legacy(message, *, business_replies=None):
        response = dispatch(message, business_replies=business_replies)
        if response["type"] == "conversation_sync":
            for peer in response["payload"]["conversations"]:
                peer.pop("user_display_names", None)
        return response

    with patch.object(app, "dispatch", legacy), local_server(app) as address:
        result = subprocess.run(
            [str(binary.resolve()), address[0], str(address[1]), str(cache), "legacy"],
            cwd=REPO, capture_output=True, text=True, timeout=20, check=False,
        )
    (evidence / "legacy.log").write_text(result.stdout + result.stderr, encoding="utf-8")
    assert result.returncode == 0, result.stdout + result.stderr
    checks.append({"mode": "legacy", "return_code": result.returncode})
    print("[ok] real portable names: SDK/store/cache/forks, offline rename recovery and two service processes")
    return {"checks": checks, "service_processes": process_ids, "sqlite_reload": True,
            "boundary": "Shared public names and legacy absence; native UI verified separately"}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--binary", type=Path)
    args = parser.parse_args()
    if args.binary and (not args.binary.is_file() or not args.evidence_dir):
        parser.error("A built user_names_test and new evidence directory are required")
    count = direct_checks()
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=False)
        (args.evidence_dir / "direct-result.json").write_text(json.dumps({"cases": count, "return_code": 0}) + "\n")
        if args.binary:
            result = portable_checks(args.binary, args.evidence_dir)
            (args.evidence_dir / "result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
