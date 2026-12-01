"""Exercise published profile photos without sharing private upload identifiers."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import AVATAR_FIXTURE, error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    app = ServerApplication(**storage)
    get = MessageType.PROFILE_PHOTO_PRIVACY_GET_REQUEST
    update = MessageType.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST
    upload = MessageType.AVATAR_UPLOAD_REQUEST
    fetch = MessageType.ATTACHMENT_FETCH_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    address = {"conversation_id": "conv_alice_bob"}

    def peer_events(peer):
        return [event["payload"] for event in peer.pending if event["type"] == "peer_profile_photo_changed"]

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as companion:
        alice.login("alice")
        bob.login("bob")
        companion.login("alice")
        assert alice.request(get, {})["payload"] == {
            "audience": "nobody", "always": [], "never": [], "revision": 0, "public_avatar_attachment_id": "",
            "always_group_ids": [], "never_group_ids": [],
        }
        photo = alice.request(upload, {"content_b64": AVATAR_FIXTURE})["payload"]["avatar_attachment_id"]
        assert alice.request(fetch, {"attachment_id": photo})["payload"]["content_b64"] == AVATAR_FIXTURE
        error(bob, fetch, {"attachment_id": photo}, "attachment_access_denied")
        assert not bob.request(details, address)["payload"]["avatar_attachment_id"]
        assert not peer_events(bob)

        draft = {"revision": 0, "audience": "contacts"}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            error(alice, update, draft, "unknown")
        assert alice.request(get, {})["payload"]["revision"] == 0
        saved = alice.request(update, draft)["payload"]
        assert companion.request(get, {})["payload"] == saved
        assert any(event["type"] == "profile_photo_privacy_changed" and event["payload"] == saved for event in companion.pending)
        assert not bob.request(details, address)["payload"]["avatar_attachment_id"]
        assert not peer_events(bob)
        error(companion, update, draft, "profile_photo_privacy_conflict")
        alice.request(MessageType.CONTACT_ADD, {"target_user_id": bob.actor})
        assert bob.request(details, address)["payload"]["avatar_attachment_id"] == photo
        assert peer_events(bob) == [{"user_id": alice.actor}]
        assert bob.request(fetch, {"attachment_id": photo})["payload"]["content_b64"] == AVATAR_FIXTURE
        alice.request(MessageType.CONTACT_REMOVE, {"target_user_id": bob.actor})
        error(bob, fetch, {"attachment_id": photo}, "attachment_access_denied")

        selected = alice.request(update, {"revision": 1, "audience": "nobody", "always": [bob.actor]})["payload"]
        assert bob.request(details, address)["payload"]["avatar_attachment_id"] == photo
        bob.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": alice.actor})
        error(bob, fetch, {"attachment_id": photo}, "attachment_access_denied")
        bob.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": alice.actor})
        replacement = alice.request(upload, {"content_b64": AVATAR_FIXTURE})["payload"]["avatar_attachment_id"]
        assert replacement != photo
        error(bob, fetch, {"attachment_id": photo}, "attachment_access_denied")
        assert alice.request(fetch, {"attachment_id": photo})["payload"]["content_b64"] == AVATAR_FIXTURE
        assert bob.request(fetch, {"attachment_id": replacement})["payload"]["content_b64"] == AVATAR_FIXTURE

    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"] == selected
        assert bob.request(details, address)["payload"]["avatar_attachment_id"] == replacement
        alice.request(update, {"revision": 2, "audience": "nobody"})
        error(bob, fetch, {"attachment_id": replacement}, "attachment_access_denied")
        assert not bob.request(details, address)["payload"]["avatar_attachment_id"]
        alice.request(upload, {"content_b64": ""})
        error(alice, fetch, {"attachment_id": replacement}, "unknown_attachment")

        primary = alice.request(upload, {"content_b64": AVATAR_FIXTURE})["payload"]["avatar_attachment_id"]
        add_public = {"revision": 3, "audience": "nobody", "public_photo_content_b64": AVATAR_FIXTURE}
        initial_blobs = set(app.state.avatar_blobs)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            error(alice, update, add_public, "unknown")
        assert set(app.state.avatar_blobs) == initial_blobs
        assert not alice.request(get, {})["payload"]["public_avatar_attachment_id"]
        public = alice.request(update, add_public)["payload"]["public_avatar_attachment_id"]
        assert public and public != primary
        assert alice.request(fetch, {"attachment_id": public})["payload"]["content_b64"] == AVATAR_FIXTURE
        assert bob.request(details, address)["payload"]["avatar_attachment_id"] == public
        assert bob.request(fetch, {"attachment_id": public})["payload"]["content_b64"] == AVATAR_FIXTURE
        error(bob, fetch, {"attachment_id": primary}, "attachment_access_denied")
        alice.request(update, {"revision": 4, "audience": "everybody"})
        assert bob.request(details, address)["payload"]["avatar_attachment_id"] == primary
        error(bob, fetch, {"attachment_id": public}, "attachment_access_denied")
        alice.request(update, {"revision": 5, "audience": "nobody"})
        assert bob.request(details, address)["payload"]["avatar_attachment_id"] == public
        bob.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": alice.actor})
        error(bob, fetch, {"attachment_id": public}, "attachment_access_denied")
        bob.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": alice.actor})

    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert bob.request(details, address)["payload"]["avatar_attachment_id"] == public
        assert alice.request(update, {"revision": 6, "audience": "nobody",
                                     "public_photo_content_b64": ""})["payload"]["public_avatar_attachment_id"] == ""
        error(bob, fetch, {"attachment_id": public}, "unknown_attachment")
        new_public = alice.request(update, {**add_public, "revision": 7})["payload"]["public_avatar_attachment_id"]
        assert new_public and new_public != public
        app.account_lifecycle_service.delete(alice.actor, password="alice_pw")
        assert primary not in app.state.avatar_blobs and new_public not in app.state.avatar_blobs


if __name__ == "__main__":
    with TemporaryDirectory(prefix="profile-photo-privacy-") as tmp:
        verify(db_file=str(Path(tmp) / "photo.sqlite"))
        verify(state_file=str(Path(tmp) / "photo.json"))
    print("[ok] private and public photos, atomic edits, access, deletion and restart")
