"""Check that saved call rules gate real audio and video invitations."""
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
    get, update = MessageType.CALL_PRIVACY_GET_REQUEST, MessageType.CALL_PRIVACY_UPDATE_REQUEST
    invite = MessageType.CALL_INVITE_REQUEST

    def allowed(caller, recipient, kind):
        result = caller.request(invite, {"callee_user_id": recipient.actor, "kind": kind})
        assert result["type"] == "call_state" and result["payload"]["state"] == "ringing", result
        recipient.request(get, {})
        assert any(event["type"] == "call_state" and event["payload"]["call_id"] == result["payload"]["call_id"]
                   for event in recipient.pending)
        caller.request(MessageType.CALL_END_REQUEST, {"call_id": result["payload"]["call_id"]})

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as companion:
        alice.login("alice")
        bob.login("bob")
        companion.login("alice")
        assert alice.request(get, {})["payload"] == {
            "audience": "everybody", "always": [], "never": [], "revision": 0,
            "always_group_ids": [], "never_group_ids": [],
        }
        allowed(bob, alice, "audio")
        draft = {"audience": "contacts", "revision": 0}
        error(alice, update, {**draft, "always": [bob.actor, bob.actor]}, "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            error(alice, update, draft, "unknown")
        assert alice.request(get, {})["payload"]["revision"] == 0
        contents = alice.request(update, draft)["payload"]
        assert contents["revision"] == 1 and companion.request(get, {})["payload"] == contents
        assert any(event["type"] == "call_privacy_changed" and event["payload"] == contents for event in companion.pending)
        error(companion, update, draft, "call_privacy_conflict")
        alice.request(get, {})
        alice.pending.clear()
        calls_before = set(app.state.calls)
        for kind in ("audio", "video"):
            error(bob, invite, {"callee_user_id": alice.actor, "kind": kind}, "calls_restricted")
        alice.request(get, {})
        assert set(app.state.calls) == calls_before
        assert all(event["type"] != "call_state" for event in alice.pending)
        alice.request(MessageType.CONTACT_ADD, {"target_user_id": bob.actor})
        allowed(bob, alice, "video")
        alice.request(update, {"revision": 1, "audience": "everybody", "never": [bob.actor]})
        error(bob, invite, {"callee_user_id": alice.actor, "kind": "audio"}, "calls_restricted")
        persisted = alice.request(update, {"revision": 2, "audience": "nobody", "always": [bob.actor]})["payload"]
        allowed(bob, alice, "audio")
        alice.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": bob.actor})
        error(bob, invite, {"callee_user_id": alice.actor, "kind": "audio"}, "blocked_by_recipient")
        alice.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": bob.actor})
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"] == persisted
        allowed(bob, alice, "video")
        app.account_lifecycle_service.delete(bob.actor, password="bob_pw")
        assert alice.request(get, {})["payload"] == {**persisted, "always": [], "revision": 4}


if __name__ == "__main__":
    with TemporaryDirectory(prefix="call-privacy-") as tmp:
        verify(db_file=str(Path(tmp) / "calls.sqlite"))
        verify(state_file=str(Path(tmp) / "calls.json"))
    print("[ok] call visibility, invitation enforcement, account exceptions, pushes and restart")
