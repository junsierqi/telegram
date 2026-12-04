"""Real local owner contact invalidation; injected save failures are fixture-only."""

from __future__ import annotations

import argparse
from contextlib import ExitStack
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_contact_batch import durable_state, sign_in, state_view
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def barrier(peer: Peer) -> list[dict]:
    # Directory reads do not persist heartbeat state during save-failure injection.
    assert peer.request(MessageType.CONTACT_LIST_REQUEST, {})["type"] == "contact_list_response"
    events = [event for event in peer.pending if event["type"] == "contacts_changed"]
    peer.pending.clear()
    return events


def wire_case(db_file: str | None) -> None:
    app = ServerApplication(db_file=db_file)
    with local_server(app) as address, ExitStack() as stack:
        writer, observer, foreign = [stack.enter_context(Peer(address)) for _ in range(3)]
        for peer, user, device in (
            (writer, "alice", "contact-event-writer"),
            (observer, "alice", "contact-event-observer"),
            (foreign, "bob", "contact-event-foreign"),
        ):
            sign_in(peer, user, device)
        assert writer.credential != observer.credential
        for peer in (writer, observer, foreign):
            barrier(peer)

        def mutate(kind: str, payload: dict, changed: bool, success: bool = True) -> None:
            response = writer.request(kind, payload)
            assert response["type"] == ("contact_list_response" if success else "error")
            received = barrier(observer)
            assert len(received) == int(changed), (kind, received)
            for event in received:
                assert event["session_id"] == observer.credential
                assert event["actor_user_id"] == observer.actor
                assert event["payload"] == {"user_id": observer.actor}
            assert not barrier(writer), "Origin received redundant owner invalidation"
            assert not barrier(foreign), "Unrelated account received private directory invalidation"

        mutate(MessageType.CONTACT_ADD, {"target_user_id": "u_bob", "display_name": "Before"}, True)
        mutate(MessageType.CONTACT_ADD, {"target_user_id": "u_bob"}, False, False)
        mutate(
            MessageType.CONTACT_EDIT,
            {
                "target_user_id": "u_bob",
                "display_name": "After",
                "note": {"text": "Private 中文 🙂"},
            },
            True,
        )
        mutate(
            MessageType.CONTACT_EDIT,
            {
                "target_user_id": "u_bob",
                "display_name": "After",
                "note": {"text": "Private 中文 🙂"},
            },
            False,
        )
        mutate(MessageType.CONTACT_REMOVE_MANY, {"target_user_ids": ["absent"]}, False)
        mutate(MessageType.CONTACT_REMOVE_MANY, {"target_user_ids": []}, False, False)
        mutate(MessageType.CONTACT_REMOVE, {"target_user_id": "absent"}, False, False)
        before = state_view(app)
        save = app.state.save_runtime_state

        def fail_save() -> None:
            raise OSError("Owned contact event rollback injection")

        app.state.save_runtime_state = fail_save
        try:
            mutate(
                MessageType.CONTACT_EDIT,
                {"target_user_id": "u_bob", "display_name": "Failed"},
                False,
                False,
            )
            mutate(MessageType.CONTACT_REMOVE_MANY, {"target_user_ids": ["u_bob"]}, False, False)
            assert state_view(app) == before, "Save failure changed in-memory owner data"
        finally:
            app.state.save_runtime_state = save
        observed = observer.request(MessageType.CONTACT_LIST_REQUEST, {})["payload"]["contacts"]
        assert (
            observed[0]["display_name"] == "After"
            and observed[0]["note"]["text"] == "Private 中文 🙂"
        )
        mutate(MessageType.CONTACT_REMOVE_MANY, {"target_user_ids": ["u_bob", "u_bob"]}, True)
        mutate(MessageType.CONTACT_REMOVE_MANY, {"target_user_ids": ["u_bob"]}, False)
        mutate(MessageType.CONTACT_ADD, {"target_user_id": "u_bob"}, True)
        mutate(MessageType.CONTACT_REMOVE, {"target_user_id": "u_bob"}, True)
        mutate(
            MessageType.CONTACT_ADD, {"target_user_id": "u_bob", "display_name": "Persisted"}, True
        )
        persisted = durable_state(state_view(app))
    if db_file:
        restarted = ServerApplication(db_file=db_file)
        assert durable_state(state_view(restarted)) == persisted, (
            "Restart lost committed contact directory"
        )


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk-exe", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="contact-updates-owned-") as directory:
        wire_case(None)
        wire_case(str(Path(directory) / "contacts.sqlite3"))
        if args.sdk_exe:
            app = ServerApplication(db_file=str(Path(directory) / "sdk.sqlite3"))
            with local_server(app) as address:
                subprocess.run(
                    [str(args.sdk_exe.resolve()), str(address[0]), str(address[1])],
                    check=True,
                    timeout=45,
                )
            restarted = ServerApplication(db_file=str(Path(directory) / "sdk.sqlite3"))
            assert not restarted.contacts_service.list("u_alice")
    print(
        "Contact owner update wire/rollback/no-op/privacy/reload checks passed"
        + (" with actual Qt-free SDK" if args.sdk_exe else "")
    )


if __name__ == "__main__":
    main()
