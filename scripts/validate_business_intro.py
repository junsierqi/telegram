"""Check the saved start page and private-chat publication over TCP."""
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
    app.state.account_features["u_alice"] = {"premium": True}
    get = MessageType.BUSINESS_INTRO_GET_REQUEST
    update = MessageType.BUSINESS_INTRO_UPDATE_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    target = {"conversation_id": "conv_alice_bob"}
    intro = {"title": "Welcome", "description": "Please include a reference number.", "greeting_icon": "👋"}
    patch_payload = {**intro, "revision": 0}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as second, Peer(endpoint) as bob:
        alice.login("alice")
        second.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"]["greeting_icons"]
        error(bob, update, patch_payload, "conversation_permission_denied")
        error(alice, update, {**patch_payload, "title": "🎉" * 17}, "invalid_input_payload")
        error(alice, update, {**patch_payload, "greeting_icon": "unknown"}, "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failure")):
            error(alice, update, patch_payload, "unknown")
        assert not bob.request(details, target)["payload"]["business_intro"]
        saved = alice.request(update, patch_payload)["payload"]
        assert saved["revision"] == 1 and saved["title"] == intro["title"]
        assert second.request(get, {})["payload"] == saved
        assert any(event["type"] == "business_intro_changed" and event["payload"] == saved for event in second.pending)
        error(second, update, patch_payload, "business_intro_conflict")
        assert bob.request(details, target)["payload"]["business_intro"] == intro
        assert alice.request(details, target)["payload"]["business_intro"] == {}
        assert not bob.request(get, {})["payload"]["title"]
        app.block_mute_service.block("u_alice", "u_bob")
        error(bob, details, target, "blocked_by_recipient")
        app.block_mute_service.unblock("u_alice", "u_bob")

    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert bob.request(details, target)["payload"]["business_intro"] == intro
        assert alice.request(update, {"revision": 1})["payload"]["revision"] == 2
        assert bob.request(details, target)["payload"]["business_intro"] == {}


if __name__ == "__main__":
    with TemporaryDirectory(prefix="business-intro-") as tmp:
        verify(db_file=str(Path(tmp) / "intro.sqlite"))
        verify(state_file=str(Path(tmp) / "intro.json"))
    print("[ok] Business start page ownership, Unicode, privacy, rollback, reset and restart")
