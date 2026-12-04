"""Real contact-selection TCP/persistence checks with declared local fault fixtures."""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from copy import deepcopy
import json
import multiprocessing
import os
from pathlib import Path
import socket
import sys
import tempfile
import threading
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import AVATAR_FIXTURE
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from server.server.app import ServerApplication
from server.server.protocol import MessageType, make_envelope


def seed_users(app: ServerApplication) -> dict[str, str]:
    users = {"alice": "u_alice", "bob": "u_bob"}
    for name in ("carol", "dana"):
        existing = next(
            (user for user in app.state.users.values() if user.login_username == name), None
        )
        if existing:
            users[name] = existing.user_id
        else:
            password = name + ("_pw" if len(name) >= 5 else "_fixture_pw")
            users[name] = app.auth_service.register(
                username=name,
                password=password,
                display_name=name.title(),
                device_id="contact-selection-seed-" + name,
            )["user_id"]
    return users


def state_view(app: ServerApplication) -> tuple[dict, dict, dict]:
    return deepcopy((app.state.contacts, app.state.contact_aliases, app.state.contact_notes))


def durable_state(value: tuple[dict, dict, dict]) -> tuple[dict, dict, dict]:
    contacts, aliases, notes = value
    return (
        {owner: sorted(targets) for owner, targets in contacts.items() if targets},
        {owner: values for owner, values in aliases.items() if values},
        {owner: values for owner, values in notes.items() if values},
    )


def sign_in(peer: Peer, name: str, device: str) -> None:
    response = peer.request(
        MessageType.LOGIN_REQUEST,
        {
            "username": name,
            "password": name + "_pw",
            "device_id": device,
        },
    )
    assert response["type"] == "login_response", "Owned contact fixture could not sign in"
    peer.credential = response["payload"]["session_id"]
    peer.actor = response["payload"]["user_id"]


def add_contact(peer: Peer, target: str, label: str) -> None:
    response = peer.request(
        MessageType.CONTACT_ADD,
        {
            "target_user_id": target,
            "display_name": label,
            "note": {"text": "Private " + label, "spans": [], "blocks": []},
        },
    )
    assert response["type"] == "contact_list_response", "Owned contact seed failed"


def remove_many(peer: Peer, ids: object, **identity) -> dict:
    return peer.request(MessageType.CONTACT_REMOVE_MANY, {"target_user_ids": ids}, **identity)


def listed_ids(response: dict) -> list[str]:
    assert response["type"] == "contact_list_response", response.get("payload", {}).get("code")
    return sorted(row["user_id"] for row in response["payload"]["contacts"])


def check_atomic(storage: dict) -> None:
    app = ServerApplication(**storage)
    ids = seed_users(app)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        for name in ("bob", "carol", "dana"):
            add_contact(alice, ids[name], "Local " + name)
        add_contact(bob, ids["alice"], "Other owner")
        original = state_view(app)
        with patch.object(
            app.state, "save_runtime_state", wraps=app.state.save_runtime_state
        ) as saves:
            response = remove_many(alice, [ids["bob"], ids["carol"], ids["bob"]])
            assert listed_ids(response) == [ids["dana"]]
            assert saves.call_count == 1, "Selection did not use one durable commit"
        forged_owner = alice.request(
            MessageType.CONTACT_REMOVE_MANY,
            {
                "target_user_ids": [ids["alice"]],
                "owner_user_id": ids["bob"],
            },
        )
        assert listed_ids(forged_owner) == [ids["dana"]]
        for index, mapping in enumerate(state_view(app)):
            assert mapping[ids["bob"]] == original[index][ids["bob"]], (
                "Another owner's data changed"
            )
        assert app.state.contact_aliases[ids["alice"]] == {ids["dana"]: "Local dana"}
        assert set(app.state.contact_notes[ids["alice"]]) == {ids["dana"]}
        with patch.object(
            app.state, "save_runtime_state", side_effect=OSError("No-op must not write")
        ) as saves:
            assert listed_ids(remove_many(alice, [ids["bob"], ids["carol"]])) == [ids["dana"]]
            assert listed_ids(remove_many(alice, ["absent-user", ids["alice"]])) == [ids["dana"]]
            assert saves.call_count == 0, "Clean replay wrote owner state again"
        assert (
            alice.request(MessageType.CONTACT_REMOVE, {"target_user_id": ids["bob"]})["payload"][
                "code"
            ]
            == "contact_not_present"
        )
    assert durable_state(state_view(ServerApplication(**storage))) == durable_state(
        state_view(app)
    ), "Atomic selection lost data on reload"


def raw_selection(peer: Peer, payload: dict) -> dict:
    peer.sequence += 1
    correlation = "contact-encoded-fixture-" + str(peer.sequence)
    envelope = make_envelope(
        MessageType.CONTACT_REMOVE_MANY,
        correlation_id=correlation,
        sequence=peer.sequence,
        session_id=peer.credential,
        actor_user_id=peer.actor,
    )
    envelope["payload"] = payload
    peer.stream.write((json.dumps(envelope, ensure_ascii=True) + "\n").encode("utf-8"))
    peer.stream.flush()
    while True:
        response = peer.read()
        if response.get("correlation_id") == correlation:
            return response
        peer.pending.append(response)


def check_invalid(storage: dict) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        add_contact(alice, "u_bob", "Kept Bob")
        original = state_view(app)
        invalid = [
            None,
            "u_bob",
            {},
            1,
            True,
            [],
            ["u_bob", None],
            ["u_bob", {}],
            ["u_bob", []],
            ["u_bob", 1],
            ["u_bob", True],
            ["u_bob", ""],
            ["u_bob", " padded"],
            ["u_bob", "padded "],
            ["u_bob", "bad\nID"],
            ["u_bob", "bad\x00ID"],
            ["u_bob", "bad\x7fID"],
            ["u_bob", "bad\x85ID"],
            ["u_bob", "\ud800"],
            ["u_bob", "x" * 129],
            ["absent"] * 10001,
        ]
        with patch.object(
            app.state, "save_runtime_state", wraps=app.state.save_runtime_state
        ) as saves:
            for value in invalid:
                response = raw_selection(alice, {"target_user_ids": value})
                assert (
                    response["type"] == "error"
                    and response["payload"]["code"] == "invalid_contact_selection"
                )
                assert state_view(app) == original, (
                    "Malformed mixed selection partially removed a contact"
                )
            response = raw_selection(alice, {})
            assert response["payload"]["code"] == "invalid_contact_selection"
            assert saves.call_count == 0
            assert listed_ids(remove_many(alice, ["absent"] * 10000)) == ["u_bob"]
            assert listed_ids(remove_many(alice, ["x" * 128])) == ["u_bob"]
            assert saves.call_count == 0
        for identity, expected in [
            ({"credential": "", "actor": ""}, "invalid_session"),
            ({"actor": "u_bob"}, "session_actor_mismatch"),
        ]:
            response = remove_many(alice, ["u_bob"], **identity)
            assert response["type"] == "error" and response["payload"]["code"] == expected
            assert state_view(app) == original, "Unauthenticated or spoofed actor changed contacts"
        with patch.object(
            app.state, "save_runtime_state", wraps=app.state.save_runtime_state
        ) as saves:
            app.state.contact_aliases["u_alice"]["orphan"] = "Old orphan"
            app.state.contact_notes["u_alice"]["orphan"] = {"text": "Old private orphan"}
            assert listed_ids(remove_many(alice, ["orphan"])) == ["u_bob"]
            assert "orphan" not in app.state.contact_aliases["u_alice"]
            assert "orphan" not in app.state.contact_notes["u_alice"]
            assert saves.call_count == 1, "Orphan metadata was not durably removed"


def check_failure(storage: dict) -> None:
    app = ServerApplication(**storage)
    ids = seed_users(app)
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        for name in ("bob", "carol", "dana"):
            add_contact(alice, ids[name], "Before " + name)
        original = state_view(app)
        filename = Path(next(iter(storage.values())))
        original_bytes = filename.read_bytes()
        with (
            patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned disk fault")),
            patch.object(
                app, "_refresh_presence_visibility", wraps=app._refresh_presence_visibility
            ) as presence,
            patch.object(
                app, "_refresh_profile_visibility", wraps=app._refresh_profile_visibility
            ) as profiles,
        ):
            response = remove_many(alice, [ids["bob"], ids["carol"]])
            assert response["type"] == "error" and response["payload"]["code"] == "unknown"
            assert state_view(app) == original, (
                "Save failure did not roll back all three owner maps"
            )
            assert presence.call_count == profiles.call_count == 0, (
                "Failed removal refreshed privacy"
            )
        assert filename.read_bytes() == original_bytes, (
            "Declared pre-write fault changed durable bytes"
        )
        assert durable_state(state_view(ServerApplication(**storage))) == durable_state(original)


def check_concurrency(storage: dict) -> None:
    app = ServerApplication(**storage)
    ids = seed_users(app)
    with local_server(app) as endpoint, Peer(endpoint) as first, Peer(endpoint) as second:
        sign_in(first, "alice", "contact-batch-concurrent-first")
        sign_in(second, "alice", "contact-batch-concurrent-second")
        for name in ("bob", "carol", "dana"):
            add_contact(first, ids[name], "Concurrent " + name)
        barrier = threading.Barrier(3)

        def remove(peer: Peer, targets: list[str]) -> list[str]:
            barrier.wait(timeout=5)
            return listed_ids(remove_many(peer, targets))

        with patch.object(
            app.state, "save_runtime_state", wraps=app.state.save_runtime_state
        ) as saves:
            with ThreadPoolExecutor(max_workers=2) as pool:
                a = pool.submit(remove, first, [ids["bob"], ids["carol"]])
                b = pool.submit(remove, second, [ids["carol"], ids["dana"]])
                barrier.wait(timeout=5)
                results = (a.result(timeout=8), b.result(timeout=8))
            assert results in (([ids["dana"]], []), ([], [ids["bob"]])), results
            assert saves.call_count == 2
        assert not app.state.contacts["u_alice"]
        assert not app.state.contact_aliases["u_alice"] and not app.state.contact_notes["u_alice"]
    assert durable_state(state_view(ServerApplication(**storage))) == durable_state(state_view(app))


def check_privacy(storage: dict) -> None:
    app = ServerApplication(**storage)
    ids = seed_users(app)
    app.rate_limiter.configure("presence_query_request", rate=5.0, burst=30)
    with (
        local_server(app) as endpoint,
        Peer(endpoint) as alice,
        Peer(endpoint) as bob,
        Peer(endpoint) as carol,
    ):
        alice.login("alice")
        bob.login("bob")
        carol.login("carol")
        chats = {
            bob.actor: "conv_alice_bob",
            carol.actor: open_chat(carol, alice.actor)["conversation_id"],
        }
        photo = alice.request(MessageType.AVATAR_UPLOAD_REQUEST, {"content_b64": AVATAR_FIXTURE})
        assert photo["type"] == "avatar_upload_response"
        assert (
            alice.request(MessageType.PROFILE_BIO_UPDATE_REQUEST, {"bio": "Owner private bio"})[
                "type"
            ]
            == "profile_response"
        )
        for kind in (
            MessageType.PRESENCE_PRIVACY_UPDATE_REQUEST,
            MessageType.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST,
            MessageType.PROFILE_BIO_PRIVACY_UPDATE_REQUEST,
        ):
            assert alice.request(kind, {"revision": 0, "audience": "contacts"})["type"] != "error"
        for peer in (bob, carol):
            add_contact(alice, peer.actor, "Privacy " + peer.actor)
            peer.request(MessageType.PRESENCE_QUERY_REQUEST, {"user_ids": [alice.actor]})
            details = peer.request(
                MessageType.PEER_PROFILE_DETAILS_REQUEST, {"conversation_id": chats[peer.actor]}
            )
            assert (
                details["payload"]["bio"] == "Owner private bio"
                and details["payload"]["avatar_attachment_id"]
            )
            peer.pending.clear()
        assert listed_ids(remove_many(alice, [bob.actor, carol.actor])) == []
        for peer in (bob, carol):
            status = peer.request(MessageType.PRESENCE_QUERY_REQUEST, {"user_ids": [alice.actor]})[
                "payload"
            ]["users"][0]
            assert not status["online"] and status["last_seen_at_ms"] == 0
            details = peer.request(
                MessageType.PEER_PROFILE_DETAILS_REQUEST, {"conversation_id": chats[peer.actor]}
            )["payload"]
            assert not details["bio"] and not details["avatar_attachment_id"]
            events = [frame["type"] for frame in peer.pending]
            assert events.count("presence_update") == 1
            assert (
                events.count("peer_profile_photo_changed")
                == events.count("peer_profile_bio_changed")
                == 1
            )
            peer.pending.clear()
        assert listed_ids(remove_many(alice, [bob.actor, carol.actor])) == []
        for peer in (bob, carol):
            peer.request(MessageType.PROFILE_GET_REQUEST, {})
            assert not any(
                frame["type"]
                in {"presence_update", "peer_profile_photo_changed", "peer_profile_bio_changed"}
                for frame in peer.pending
            ), "Clean replay repeated privacy notifications"


def service_worker(pipe, storage: dict) -> None:
    try:
        app = ServerApplication(**storage)
        ids = seed_users(app)
        committed = threading.Event()
        contact_writes = 0
        save = app.contacts_service._save_owner
        remove = app.contacts_service.remove_many

        def observe_save(*args, **kwargs):
            nonlocal contact_writes
            result = save(*args, **kwargs)
            contact_writes += 1
            return result

        def observe_remove(*args, **kwargs):
            result = remove(*args, **kwargs)
            committed.set()
            return result

        app.contacts_service._save_owner = observe_save
        app.contacts_service.remove_many = observe_remove
        with local_server(app) as address:
            pipe.send(("ready", address, os.getpid(), ids))
            while True:
                assert pipe.poll(40), "Parent did not stop owned contact service"
                command = pipe.recv()
                if command == "stop":
                    break
                if command == "wait-remove":
                    assert committed.wait(8), "Actual contact removal did not commit"
                    pipe.send(("committed", contact_writes))
                elif command == "stats":
                    pipe.send(("stats", contact_writes))
                else:
                    raise AssertionError("Unknown owned contact fixture command")
    finally:
        pipe.close()


@contextmanager
def process_service(storage: dict):
    context = multiprocessing.get_context("spawn")
    parent, child = context.Pipe()
    process = context.Process(target=service_worker, args=(child, storage))
    process.start()
    child.close()
    try:
        assert parent.poll(15), "Owned contact service failed to start"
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
            raise AssertionError("Owned contact service failed to stop")
        parent.close()
        assert process.exitcode == 0


def check_restart(storage: dict) -> None:
    with process_service(storage) as (endpoint, first_pid, ids, control):
        with Peer(endpoint) as alice:
            alice.login("alice")
            for name in ("bob", "carol", "dana"):
                add_contact(alice, ids[name], "Restart " + name)
            credential, actor = alice.credential, alice.actor
        control.send("stats")
        _, before = control.recv()
        envelope = make_envelope(
            MessageType.CONTACT_REMOVE_MANY,
            correlation_id="discard-contact-ack",
            session_id=credential,
            actor_user_id=actor,
            sequence=1,
        )
        envelope["payload"] = {"target_user_ids": [ids["bob"], ids["carol"]]}
        with socket.create_connection(endpoint, timeout=5) as connection:
            connection.sendall((json.dumps(envelope) + "\n").encode("utf-8"))
            connection.shutdown(socket.SHUT_RD)  # Explicit client-side discarded response fixture.
            control.send("wait-remove")
            assert control.poll(10)
            kind, writes = control.recv()
            assert kind == "committed" and writes == before + 1
    with process_service(storage) as (endpoint, second_pid, restored_ids, control):
        assert first_pid != second_pid and ids == restored_ids
        with Peer(endpoint) as alice:
            alice.credential, alice.actor = credential, actor
            response = remove_many(alice, [ids["bob"], ids["carol"]])
            assert listed_ids(response) == [ids["dana"]]
            assert response["payload"]["contacts"][0]["display_name"] == "Restart dana"
            assert response["payload"]["contacts"][0]["note"]["text"] == "Private Restart dana"
        control.send("stats")
        assert control.recv() == ("stats", 0), "Restart replay wrote contacts again"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    results = []
    with tempfile.TemporaryDirectory(prefix="owned-contact-batch-") as temporary:
        for mode, field, suffix in (
            ("json", "state_file", ".json"),
            ("sqlite", "db_file", ".sqlite"),
        ):
            for case, run in (
                ("atomic", check_atomic),
                ("invalid", check_invalid),
                ("failure", check_failure),
                ("concurrency", check_concurrency),
                ("privacy", check_privacy),
                ("restart", check_restart),
            ):
                storage = {field: str(Path(temporary) / (mode + "-" + case + suffix))}
                run(storage)
                results.append({"storage": mode, "case": case, "passed": True})
                print("[ok]", mode, case, "real contact selection TCP/durable boundary", flush=True)
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(
            json.dumps({"cases": results}, indent=2) + "\n", encoding="utf-8"
        )
    print(
        "passed",
        len(results),
        "contact selection service cases; SDK/native UI acceptance remains next",
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
