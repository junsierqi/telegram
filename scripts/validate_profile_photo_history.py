"""Verify private profile photo history through TCP and durable storage."""

import base64
from contextlib import closing
from pathlib import Path
import sys
import sqlite3
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_stories import png
from server.server.app import ServerApplication
from server.server.protocol import MessageType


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


if __name__ == "__main__":
    main()
