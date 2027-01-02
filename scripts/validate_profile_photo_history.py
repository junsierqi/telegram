"""Verify private profile photo history through TCP and durable storage."""

import argparse
import base64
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

from scripts.validate_channel_service import AVATAR_FIXTURE
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_stories import png
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.state import AvatarBlobRecord


def check_profile_photos(**storage: str) -> None:
    app = ServerApplication(**storage)
    get_photos = MessageType.PROFILE_PHOTOS_GET_REQUEST
    delete_photo = MessageType.PROFILE_PHOTO_DELETE_REQUEST

    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob:
        alice.login("alice")
        bob.login("bob")

        def upload() -> str:
            reply = alice.request(MessageType.AVATAR_UPLOAD_REQUEST, {
                "content_b64": base64.b64encode(png()).decode("ascii"),
            })
            assert reply["type"] == "avatar_upload_response", reply
            return reply["payload"]["avatar_attachment_id"]

        first = upload()
        second = upload()
        current = alice.request(get_photos, {})["payload"]
        assert current["photo_ids"] == [second, first]
        assert current["current_photo_id"] == second and current["revision"] == 2
        unchanged = alice.request(MessageType.PROFILE_AVATAR_UPDATE_REQUEST, {"avatar_attachment_id": second})
        assert unchanged["type"] == "profile_avatar_update_response"
        assert alice.request(get_photos, {})["payload"] == current
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture upload failure")):
            failed_upload = alice.request(MessageType.AVATAR_UPLOAD_REQUEST, {
                "content_b64": base64.b64encode(png()).decode("ascii"),
            })
        assert failed_upload["type"] == "error"
        assert alice.request(get_photos, {})["payload"] == current
        assert len(app.state.avatar_blobs) == 2
        malformed = alice.request(delete_photo, {"photo_id": first, "revision": True})
        assert malformed["type"] == "error" and malformed["payload"]["code"] == "invalid_attachment_payload"
        assert bob.request(get_photos, {})["payload"]["photo_ids"] == []
        assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {
            "attachment_id": first,
        })["type"] == "attachment_fetch_response"
        denied = bob.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": first})
        assert denied["type"] == "error"
        denied = bob.request(delete_photo, {"photo_id": first, "revision": 0})
        assert denied["type"] == "error" and denied["payload"]["code"] == "attachment_access_denied"

        selected = alice.request(MessageType.PROFILE_AVATAR_UPDATE_REQUEST, {"avatar_attachment_id": first})
        assert selected["type"] == "profile_avatar_update_response", selected
        restored = alice.request(get_photos, {})["payload"]
        assert restored["photo_ids"] == [first, second] and restored["current_photo_id"] == first
        conflict = alice.request(delete_photo, {"photo_id": first, "revision": current["revision"]})
        assert conflict["type"] == "error" and conflict["payload"]["code"] == "profile_photos_conflict"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture write failure")):
            failed = alice.request(delete_photo, {"photo_id": first, "revision": restored["revision"]})
        assert failed["type"] == "error"
        assert alice.request(get_photos, {})["payload"] == restored
        assert first in app.state.avatar_blobs

        deleted = alice.request(delete_photo, {"photo_id": first, "revision": restored["revision"]})
        assert deleted["type"] == "profile_photos_response", deleted
        expected = deleted["payload"]
        assert expected["photo_ids"] == [second] and expected["current_photo_id"] == second
        assert first not in app.state.avatar_blobs

    restarted = ServerApplication(**storage)
    with local_server(restarted) as address, Peer(address) as alice:
        alice.login("alice")
        assert alice.request(get_photos, {})["payload"] == expected
        cleared = alice.request(MessageType.PROFILE_AVATAR_UPDATE_REQUEST, {"avatar_attachment_id": ""})
        assert cleared["type"] == "profile_avatar_update_response"
        after_clear = alice.request(get_photos, {})["payload"]
        assert not after_clear["photo_ids"] and not after_clear["current_photo_id"]
        assert second not in restarted.state.avatar_blobs


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="profile-photo-history-") as folder:
        root = Path(folder)
        check_profile_photos(db_file=str(root / "photos.sqlite"))
        print("[ok ] SQLite profile photo history, restore, scoped delete, conflict, rollback and restart")
        check_profile_photos(state_file=str(root / "photos.json"))
        print("[ok ] JSON profile photo history, restore, scoped delete, conflict, rollback and restart")
        legacy_db = str(root / "legacy.sqlite")
        legacy = ServerApplication(db_file=legacy_db)
        with local_server(legacy) as address, Peer(address) as alice:
            alice.login("alice")
            old_photo = alice.request(MessageType.AVATAR_UPLOAD_REQUEST, {
                "content_b64": base64.b64encode(png()).decode("ascii"),
            })["payload"]["avatar_attachment_id"]
        with closing(sqlite3.connect(legacy_db)) as connection, connection:
            connection.execute("ALTER TABLE users DROP COLUMN profile_photos")
            connection.execute("ALTER TABLE users DROP COLUMN profile_photo_revision")
        migrated = ServerApplication(db_file=legacy_db)
        with local_server(migrated) as address, Peer(address) as alice:
            alice.login("alice")
            restored = alice.request(MessageType.PROFILE_PHOTOS_GET_REQUEST, {})["payload"]
            assert restored["photo_ids"] == [old_photo] and restored["revision"] == 0
            assert alice.request(MessageType.ATTACHMENT_FETCH_REQUEST, {
                "attachment_id": old_photo,
            })["type"] == "attachment_fetch_response"
        print("[ok ] legacy SQLite single-avatar migration retained the current portrait and bytes")


AVATAR_ROUTES = (
    "profile-select", "profile-clear", "profile-delete-current", "profile-delete-history",
    "profile-upload", "profile-upload-clear", "conversation-clear",
    "conversation-upload", "conversation-upload-clear",
)


def _avatar_application(storage: dict[str, str]) -> ServerApplication:
    app = ServerApplication(clock=lambda: 1768435200.0, **storage)
    app.chat_service._now_ms = lambda: 1768435200000
    return app


def _avatar_state(app: ServerApplication) -> dict:
    return {name: deepcopy(getattr(app.state, name)) for name in (
        "users", "account_settings", "conversations", "account_features", "avatar_blobs", "attachments",
    )}


def verify_avatar_transaction(
    storage: dict[str, str], route: str, concurrent: bool, storage_name: str
) -> dict:
    assert route in AVATAR_ROUTES
    app = _avatar_application(storage)
    with (
        local_server(app) as address,
        Peer(address) as owner,
        Peer(address) as companion,
        Peer(address) as other,
    ):
        owner.login("alice")
        companion.login("alice")
        other.login("bob")
        photos = []
        for _ in range(2):
            reply = owner.request(MessageType.AVATAR_UPLOAD_REQUEST, {"content_b64": AVATAR_FIXTURE})
            assert reply["type"] == "avatar_upload_response", reply
            photos.append(reply["payload"]["avatar_attachment_id"])
        assert photos[0] != photos[1]
        created = owner.request(MessageType.CONVERSATION_CREATE, {
            "title": "Owned avatar transaction", "participant_user_ids": [other.actor], "peer_kind": "group",
        })
        assert created["type"] == "conversation_updated", created
        cid = created["payload"]["conversation_id"]
        uploaded = owner.request(MessageType.AVATAR_UPLOAD_REQUEST, {
            "conversation_id": cid, "content_b64": AVATAR_FIXTURE,
        })
        assert uploaded["type"] == "avatar_upload_response", uploaded
        group_photo = uploaded["payload"]["avatar_attachment_id"]
        uploaded = other.request(MessageType.AVATAR_UPLOAD_REQUEST, {"content_b64": AVATAR_FIXTURE})
        assert uploaded["type"] == "avatar_upload_response", uploaded
        other_photo = uploaded["payload"]["avatar_attachment_id"]
        bio = owner.request(MessageType.PROFILE_BIO_PRIVACY_UPDATE_REQUEST, {
            "revision": 0, "audience": "everybody", "always": [], "never": [],
        })
        assert bio["type"] == "profile_bio_privacy_response", bio
        visible = owner.request(MessageType.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST, {
            "revision": 0, "audience": "everybody", "always": [], "never": [],
        })
        assert visible["type"] == "profile_photo_privacy_response", visible
        if route in ("profile-select", "profile-clear"):
            operation = MessageType.PROFILE_AVATAR_UPDATE_REQUEST
            request = {"avatar_attachment_id": photos[0] if route == "profile-select" else ""}
        elif route.startswith("profile-delete"):
            operation = MessageType.PROFILE_PHOTO_DELETE_REQUEST
            request = {
                "photo_id": photos[1] if route.endswith("current") else photos[0],
                "revision": app.state.users[owner.actor].profile_photo_revision,
            }
        elif route.startswith("profile-upload"):
            operation = MessageType.AVATAR_UPLOAD_REQUEST
            request = {"content_b64": "" if route.endswith("clear") else AVATAR_FIXTURE}
        elif route == "conversation-clear":
            operation = MessageType.CONVERSATION_AVATAR_UPDATE_REQUEST
            request = {"conversation_id": cid, "avatar_attachment_id": ""}
        else:
            operation = MessageType.AVATAR_UPLOAD_REQUEST
            request = {"conversation_id": cid, "content_b64": "" if route.endswith("clear") else AVATAR_FIXTURE}
        get = MessageType.PROFILE_PHOTOS_GET_REQUEST
        initial = owner.request(get, {})["payload"]
        assert initial["photo_ids"] == list(reversed(photos)) and initial["revision"] == 2
        companion.request(get, {})
        companion.pending.clear()
        other.request(get, {})
        other.pending.clear()
        before = _avatar_state(app)
        original_save = app.state.save_runtime_state
        original_change = app.chat_service._save_conversation_change
        entered, release, started, done = (threading.Event() for _ in range(4))
        results, errors, server_threads = [], [], []
        conversation_route = route.startswith("conversation")

        def pause():
            assert _avatar_state(app) != before, "Fixture must reach staged avatar state"
            server_threads.append(threading.get_ident())
            entered.set()
            assert release.wait(10), "Owned avatar pre-write barrier expired"

        def fail_save():
            if conversation_route:
                assert server_threads == [threading.get_ident()]
            else:
                pause()
            raise OSError("Owned avatar pre-write fault")

        def paused_change(*args, **kwargs):
            # The existing helper stages a change log, then calls the state's guarded save.
            pause()
            return original_change(*args, **kwargs)

        def mutate():
            try:
                results.append(owner.request(operation, request))
            except (AssertionError, OSError, RuntimeError, ValueError) as exc:
                errors.append(exc)

        def snapshot():
            started.set()
            try:
                original_save()
            except (AssertionError, OSError, RuntimeError, ValueError) as exc:
                errors.append(exc)
            finally:
                done.set()

        worker = threading.Thread(target=mutate, name="owned-avatar-update")
        writer = threading.Thread(target=snapshot, name="owned-avatar-snapshot")
        with (
            patch.object(app.state, "save_runtime_state", side_effect=fail_save),
            patch.object(
                app.chat_service, "_save_conversation_change",
                side_effect=paused_change if conversation_route else original_change,
            ),
        ):
            worker.start()
            try:
                assert entered.wait(10)
                if concurrent:
                    writer.start()
                    assert started.wait(10)
                    assert not done.wait(0.2), "Independent snapshot crossed staged avatar state"
            finally:
                release.set()
                worker.join(10)
                if writer.ident is not None:
                    writer.join(10)
        assert not worker.is_alive() and not writer.is_alive() and not errors, errors
        assert len(server_threads) == 1 and len(results) == 1
        assert results[0]["type"] == "error" and results[0]["payload"]["code"] == "unknown", results
        assert _avatar_state(app) == before
        assert owner.request(get, {})["payload"] == initial
        companion.request(get, {})
        assert not any(frame["type"] in ("peer_profile_photo_changed", "conversation_updated") for frame in companion.pending)
        other.request(get, {})
        assert not any(frame["type"] in ("peer_profile_photo_changed", "conversation_updated") for frame in other.pending)
        assert _avatar_state(_avatar_application(storage)) == before
        accepted = owner.request(operation, request)
        assert accepted["type"] in (
            "avatar_upload_response", "profile_avatar_update_response", "profile_photos_response",
            "conversation_avatar_update_response",
        ), accepted
        expected = deepcopy(before)
        user = expected["users"][owner.actor]
        blobs = expected["avatar_blobs"]
        replacement = accepted["payload"].get("avatar_attachment_id", "")
        if route.endswith("upload"):
            assert replacement.startswith("photo_") and replacement not in before["avatar_blobs"]
            blobs[replacement] = AvatarBlobRecord(
                replacement, None if conversation_route else owner.actor,
                cid if conversation_route else None, AVATAR_FIXTURE,
            )
        if conversation_route:
            group = expected["conversations"][cid]
            group.avatar_attachment_id = replacement
            blobs.pop(group_photo)
            change = deepcopy(group.changes[-1])
            assert change["kind"] == "conversation_updated" and change["version"] == group.change_seq
            group.change_seq += 1
            change["version"] = group.change_seq
            group.changes.append(change)
        else:
            user.profile_photo_revision += 1
            if route == "profile-select":
                user.avatar_attachment_id = photos[0]
                user.profile_photos = photos
                assert replacement == photos[0]
            elif route.startswith("profile-delete"):
                removed = request["photo_id"]
                user.profile_photos = [photo for photo in user.profile_photos if photo != removed]
                if user.avatar_attachment_id == removed:
                    user.avatar_attachment_id = user.profile_photos[0]
                blobs.pop(removed)
                assert accepted["payload"]["current_photo_id"] == user.avatar_attachment_id
                assert accepted["payload"]["revision"] == user.profile_photo_revision
            elif route == "profile-upload":
                user.avatar_attachment_id = replacement
                user.profile_photos = [replacement] + user.profile_photos
            else:
                assert replacement == ""
                user.avatar_attachment_id = ""
                user.profile_photos = []
                for photo in photos:
                    blobs.pop(photo)
        assert _avatar_state(app) == expected
        companion.request(get, {})
        event = "conversation_updated" if conversation_route else "peer_profile_photo_changed"
        other.request(get, {})
        assert sum(frame["type"] == event for frame in other.pending) == 1
        checked_photos = list(dict.fromkeys([*photos, replacement])) if replacement and not conversation_route else photos
        for photo in checked_photos:
            fetched = owner.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": photo})
            if photo in blobs:
                assert fetched["payload"]["content_b64"] == AVATAR_FIXTURE
            else:
                assert fetched["type"] == "error"
            viewed = other.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": photo})
            if photo == expected["users"][owner.actor].avatar_attachment_id and photo in blobs:
                assert viewed["payload"]["content_b64"] == AVATAR_FIXTURE
            else:
                assert viewed["type"] == "error"
        assert other.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": other_photo})["payload"]["content_b64"] == AVATAR_FIXTURE
        current_group_photo = expected["conversations"][cid].avatar_attachment_id
        if current_group_photo:
            assert other.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": current_group_photo})["payload"]["content_b64"] == AVATAR_FIXTURE
        else:
            assert other.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": group_photo})["type"] == "error"
        if group_photo not in blobs:
            assert owner.request(MessageType.ATTACHMENT_FETCH_REQUEST, {"attachment_id": group_photo})["type"] == "error"
        if route.startswith("profile-delete"):
            conflict = owner.request(operation, request)
            assert conflict["type"] == "error" and conflict["payload"]["code"] == "profile_photos_conflict"
        elif route not in ("profile-upload", "conversation-upload"):
            with patch.object(app.state, "save_runtime_state", side_effect=AssertionError("Unchanged avatar must not save")):
                assert owner.request(operation, request)["payload"] == accepted["payload"]
        assert _avatar_state(app) == expected
        assert _avatar_state(_avatar_application(storage)) == expected
    return {
        "passed": True, "route": route, "storage": storage_name, "concurrent": concurrent,
        "snapshot_blocked_through_outer_rollback": concurrent,
        "whole_users_conversations_blobs_and_dependencies_restored": True,
        "failed_change_not_durable": True, "exact_retry_durable": True,
        "history_revision_change_log_permissions_and_other_account_retained": True,
        "success_only_event_and_original_conflict_noop_upload_policy_retained": True,
    }


def verify_avatar_transactions_main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    rows = []
    with tempfile.TemporaryDirectory(prefix="avatar-transactions-") as directory:
        for route in AVATAR_ROUTES:
            for storage_name, key in (("json", "state_file"), ("sqlite", "db_file")):
                for concurrent in (False, True):
                    label = f"{route}-{storage_name}-{int(concurrent)}"
                    rows.append(verify_avatar_transaction(
                        {key: str(Path(directory) / label)}, route, concurrent, storage_name,
                    ))
                    print("[ok] avatar transaction", label, flush=True)
    assert len(rows) == 36
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        (args.evidence_dir / "verification.json").write_text(json.dumps({
            "passed": True, "cases": rows, "original_store_scenarios": 2,
            "legacy_avatar_history_migration": True,
        }, indent=2))


if __name__ == "__main__":
    main()
    verify_avatar_transactions_main()
