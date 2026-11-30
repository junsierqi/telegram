"""Verify profile bio publication and invalidation over authenticated TCP."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    app = ServerApplication(**storage)
    get = MessageType.PROFILE_BIO_PRIVACY_GET_REQUEST
    update = MessageType.PROFILE_BIO_PRIVACY_UPDATE_REQUEST
    edit = MessageType.PROFILE_BIO_UPDATE_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    chat = {"conversation_id": "conv_alice_bob"}

    def changes(peer):
        return [frame["payload"] for frame in peer.pending if frame["type"] == "peer_profile_bio_changed"]

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as companion:
        alice.login("alice")
        bob.login("bob")
        companion.login("alice")
        bio = "Alice’s first public line"
        assert alice.request(edit, {"bio": bio})["payload"]["bio"] == bio
        assert not bob.request(details, chat)["payload"]["bio"]
        assert not changes(bob)
        assert alice.request(get, {})["payload"] == {
            "audience": "nobody", "always": [], "never": [], "revision": 0,
            "always_group_ids": [], "never_group_ids": [],
        }
        draft = {"revision": 0, "audience": "contacts"}
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            error(alice, update, draft, "unknown")
        saved = alice.request(update, draft)["payload"]
        assert saved["revision"] == 1 and companion.request(get, {})["payload"] == saved
        assert any(frame["type"] == "profile_bio_privacy_changed" and frame["payload"] == saved for frame in companion.pending)
        error(companion, update, draft, "profile_bio_privacy_conflict")
        assert not bob.request(details, chat)["payload"]["bio"]
        alice.request(MessageType.CONTACT_ADD, {"target_user_id": bob.actor})
        assert bob.request(details, chat)["payload"]["bio"] == bio
        assert changes(bob) == [{"user_id": alice.actor}]

        alice.request(update, {"revision": 1, "audience": "everybody", "never": [bob.actor]})
        assert not bob.request(details, chat)["payload"]["bio"]
        selected = alice.request(update, {"revision": 2, "audience": "nobody", "always": [bob.actor]})["payload"]
        assert bob.request(details, chat)["payload"]["bio"] == bio
        new_bio = "Edited bio Second line"
        bob.pending.clear()
        assert alice.request(edit, {"bio": "Edited bio\nSecond line"})["payload"]["bio"] == new_bio
        details_payload = bob.request(details, chat)["payload"]
        assert details_payload["bio"] == new_bio
        assert "email" not in details_payload and changes(bob) == [{"user_id": alice.actor}]
        bob.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": alice.actor})
        assert not bob.request(details, chat)["payload"]["bio"]
        bob.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": alice.actor})

    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"] == selected
        assert bob.request(details, chat)["payload"]["bio"] == new_bio
        alice.request(edit, {"bio": ""})
        assert not bob.request(details, chat)["payload"]["bio"]


if __name__ == "__main__":
    with TemporaryDirectory(prefix="profile-bio-privacy-") as tmp:
        verify(db_file=str(Path(tmp) / "bio.sqlite"))
        verify(state_file=str(Path(tmp) / "bio.json"))
    print("[ok] bio privacy, scoped edit notifications, rollback and restart")
