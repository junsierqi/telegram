"""Verify contact rollback, independent snapshots and privacy over actual TCP."""
from __future__ import annotations

import base64
import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_contact_batch import (
    durable_state,
    seed_users,
    sign_in,
    state_view,
)
from scripts.validate_contact_updates import barrier
from scripts.validate_stories import png
from server.server.app import ServerApplication
from server.server.protocol import MessageType

CASES = ("add", "edit", "remove", "remove-many")
MEMBERSHIP_CHANGES = {"add", "remove", "remove-many"}
BIO = "Owned contacts-only transaction bio"


def directory(peer: Peer) -> list[dict]:
    response = peer.request(MessageType.CONTACT_LIST_REQUEST, {})
    assert response["type"] == "contact_list_response"
    return sorted(({key: row.get(key) for key in ("user_id", "display_name", "note")}
                   for row in response["payload"]["contacts"]), key=lambda row: row["user_id"])


def private_bio(peer: Peer) -> str:
    result = peer.request(MessageType.PEER_PROFILE_DETAILS_REQUEST, {"conversation_id": "conv_alice_bob"})
    assert result["type"] == "peer_profile_details_response"
    return result["payload"]["bio"]


def assert_story_access(answers: tuple[dict, dict], story_id: str, photo: str, allowed: bool) -> None:
    listing, media = answers
    assert listing["type"] == "story_list_response"
    assert [story["story_id"] for story in listing["payload"]["stories"]] == ([story_id] if allowed else [])
    if allowed:
        assert media["type"] == "story_photo_response" and media["payload"]["content_b64"] == photo
    else:
        assert media["type"] == "error" and media["payload"]["code"] == "unknown_message"


def check_transaction(storage: dict[str, str], operation: str) -> None:
    app = ServerApplication(**storage)
    users = seed_users(app)
    staged = threading.Event()
    release = threading.Event()
    snapshot_started = threading.Event()
    snapshot_finished = threading.Event()
    read_entered = threading.Event()
    read_finished = threading.Event()
    media_entered = threading.Event()
    media_finished = threading.Event()
    original_save = app.state.save_runtime_state
    original_dispatch = app.dispatch

    def failed_save() -> None:
        if threading.current_thread().name.startswith("contact-snapshot"):
            original_save()
            return
        staged.set()
        assert release.wait(5), "Owned failed contact transaction was not released"
        raise OSError("Owned contact persistence failure")

    def observed_dispatch(message: dict, **keywords) -> dict:
        if message.get("type") == MessageType.CONTACT_LIST_REQUEST.value:
            read_entered.set()
        if message.get("type") == MessageType.STORY_LIST_REQUEST.value:
            media_entered.set()
        return original_dispatch(message, **keywords)

    def snapshot() -> None:
        snapshot_started.set()
        try:
            with app.state.persistence_guard():
                app.state.users[users["bob"]].bio = "Independent committed contact snapshot"
                app.state.save_runtime_state()
        finally:
            snapshot_finished.set()

    with local_server(app) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as reader, Peer(endpoint) as foreign:
        for peer, user, device in ((owner, "alice", "contact-transaction-writer"),
                                   (reader, "alice", "contact-transaction-reader"),
                                   (foreign, "bob", "contact-transaction-foreign")):
            sign_in(peer, user, device)
        assert owner.credential != reader.credential
        assert foreign.request(MessageType.CONTACT_ADD, {"target_user_id": users["alice"],
            "display_name": "Foreign private alias", "note": {"text": "Foreign private note"}})["type"] == "contact_list_response"
        assert owner.request(MessageType.PROFILE_BIO_UPDATE_REQUEST, {"bio": BIO})["type"] == "profile_response"
        assert owner.request(MessageType.PROFILE_BIO_PRIVACY_UPDATE_REQUEST,
            {"revision": 0, "audience": "contacts"})["type"] == "profile_bio_privacy_response"
        if operation != "add":
            for user in ("bob", "carol"):
                assert owner.request(MessageType.CONTACT_ADD, {"target_user_id": users[user],
                    "display_name": "Original " + user, "note": {"text": "Original private " + user}})["type"] == "contact_list_response"
        photo = base64.b64encode(png()).decode("ascii")
        published = owner.request(MessageType.STORY_PUBLISH_REQUEST, {"content_b64": photo,
            "caption": "Owned private contact permission snapshot", "audience": "contacts",
            "duration_hours": 24, "on_profile": True})
        assert published["type"] == "story_updated"
        story_id = published["payload"]["story_id"]

        def read_story(peer: Peer) -> tuple[dict, dict]:
            listing = peer.request(MessageType.STORY_LIST_REQUEST,
                {"owner_user_id": users["alice"], "section": "active"})
            media = peer.request(MessageType.STORY_PHOTO_REQUEST,
                {"story_id": story_id, "mark_viewed": False})
            return listing, media

        assert_story_access(read_story(foreign), story_id, photo, operation != "add")
        before = state_view(app)
        expected_directory = directory(reader)
        expected_bio = BIO if operation != "add" else ""
        assert private_bio(foreign) == expected_bio
        assert_story_access(read_story(foreign), story_id, photo, bool(expected_bio))
        barrier(reader)
        barrier(foreign)
        request = {"target_user_id": users["bob"], "display_name": "Owned pending alias",
                   "note": {"text": "Owned pending private note"}}
        kind, payload = {
            "add": (MessageType.CONTACT_ADD, request),
            "edit": (MessageType.CONTACT_EDIT, request),
            "remove": (MessageType.CONTACT_REMOVE, {"target_user_id": users["bob"]}),
            "remove-many": (MessageType.CONTACT_REMOVE_MANY,
                            {"target_user_ids": [users["bob"], users["carol"]]}),
        }[operation]

        def read() -> list[dict]:
            try:
                return directory(reader)
            finally:
                read_finished.set()

        def read_media() -> tuple[dict, dict]:
            try:
                return read_story(foreign)
            finally:
                media_finished.set()

        with (
            ThreadPoolExecutor(1, thread_name_prefix="contact-request") as requests,
            ThreadPoolExecutor(1, thread_name_prefix="contact-snapshot") as snapshots,
            ThreadPoolExecutor(1, thread_name_prefix="contact-reader") as readers,
            ThreadPoolExecutor(1, thread_name_prefix="contact-media-reader") as media_readers,
            patch.object(app.state, "save_runtime_state", side_effect=failed_save),
            patch.object(app, "dispatch", side_effect=observed_dispatch),
        ):
            failing = requests.submit(owner.request, kind, payload)
            saved = queried = media_query = None
            try:
                assert staged.wait(5), "Actual contact change did not reach save"
                saved = snapshots.submit(snapshot)
                queried = readers.submit(read)
                media_query = media_readers.submit(read_media)
                assert snapshot_started.wait(5) and read_entered.wait(5) and media_entered.wait(5)
                snapshot_early = snapshot_finished.wait(.15)
                reader_early = read_finished.wait(.15)
                media_early = media_finished.wait(.15)
            finally:
                release.set()
                failed = failing.result(timeout=8)
                if saved is not None:
                    saved.result(timeout=8)
                if queried is not None:
                    actual_directory = queried.result(timeout=8)
                if media_query is not None:
                    actual_media = media_query.result(timeout=8)
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
            assert not snapshot_early, "Concurrent snapshot persisted an uncommitted contact"
            assert not reader_early, "Contact directory bypassed the pending owner transaction"
            assert actual_directory == expected_directory
            if operation in MEMBERSHIP_CHANGES:
                assert not media_early, "Private Story reader bypassed pending contact membership"
            assert_story_access(actual_media, story_id, photo, operation != "add")
        assert state_view(app) == before
        assert not barrier(reader) and not barrier(foreign), "Failed contact write published a success event"
        assert private_bio(foreign) == expected_bio
        assert_story_access(read_story(foreign), story_id, photo, bool(expected_bio))
    restored = ServerApplication(**storage)
    assert durable_state(state_view(restored)) == durable_state(before), "Failed contact change survived reload"
    assert restored.state.users[users["bob"]].bio == "Independent committed contact snapshot"
    with local_server(restored) as endpoint, Peer(endpoint) as owner, Peer(endpoint) as reader, Peer(endpoint) as foreign:
        for peer, user, device in ((owner, "alice", "contact-retry-writer"),
                                   (reader, "alice", "contact-retry-reader"),
                                   (foreign, "bob", "contact-retry-foreign")):
            sign_in(peer, user, device)
        assert directory(reader) == expected_directory
        assert private_bio(foreign) == expected_bio, "Failed relationship changed contacts-only access after restart"
        assert_story_access(read_story(foreign), story_id, photo, bool(expected_bio))
        barrier(reader)
        barrier(foreign)
        retried = owner.request(kind, payload)
        assert retried["type"] == "contact_list_response", "Actual contact retry failed"
        assert len(barrier(reader)) == 1, "Actual successful retry did not publish exactly one owner event"
        assert not barrier(foreign), "Private contact change reached a different owner"
        expected_ids = ({users["bob"]} if operation == "add" else {users["bob"], users["carol"]}
                        if operation == "edit" else {users["carol"]} if operation == "remove" else set())
        assert set(restored.state.contacts.get(users["alice"], ())) == expected_ids
        if operation in {"add", "edit"}:
            assert restored.state.contact_aliases[users["alice"]][users["bob"]] == request["display_name"]
            assert restored.state.contact_notes[users["alice"]][users["bob"]]["text"] == request["note"]["text"]
        else:
            assert users["bob"] not in restored.state.contact_aliases.get(users["alice"], {})
            assert users["bob"] not in restored.state.contact_notes.get(users["alice"], {})
        expected_bio = BIO if operation in {"add", "edit"} else ""
        assert private_bio(foreign) == expected_bio
        assert_story_access(read_story(foreign), story_id, photo, bool(expected_bio))
        current = state_view(restored)
        for index in range(3):
            assert current[index].get(users["bob"]) == before[index].get(users["bob"])
        expected = durable_state(current)
    restarted = ServerApplication(**storage)
    assert durable_state(state_view(restarted)) == expected
    with local_server(restarted) as endpoint, Peer(endpoint) as foreign:
        sign_in(foreign, "bob", "contact-final-foreign")
        assert private_bio(foreign) == expected_bio
        assert_story_access(read_story(foreign), story_id, photo, bool(expected_bio))


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="contact-transactions-") as directory:
        for name, field, extension in (("JSON", "state_file", "json"), ("SQLite", "db_file", "sqlite")):
            for operation in CASES:
                check_transaction({field: str(Path(directory) / (operation + "." + extension))}, operation)
                print(f"[ok] {name} {operation}: snapshot/directory/private media isolation, owner events, privacy and retry/reload", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
