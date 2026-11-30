"""Check that presence privacy applies to every wire projection and push."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import time
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def status(peer, target):
    response = peer.request(MessageType.PRESENCE_QUERY_REQUEST, {"user_ids": [target]})
    assert response["type"] == "presence_query_response", response
    return response["payload"]["users"][0]


def pulses(peer, target):
    return [event["payload"] for event in peer.pending
            if event["type"] == "presence_update" and event["payload"]["user_id"] == target]


def verify(**storage):
    app = ServerApplication(**storage)
    app.rate_limiter.configure("presence_query_request", rate=5.0, burst=30)
    get = MessageType.PRESENCE_PRIVACY_GET_REQUEST
    update = MessageType.PRESENCE_PRIVACY_UPDATE_REQUEST
    alice_id, bob_id = "u_alice", "u_bob"
    hidden = {"user_id": alice_id, "online": False, "last_seen_at_ms": 0, "approximate": "recently"}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as companion:
        alice.login("alice")
        bob.login("bob")
        companion.login("alice")
        assert alice.request(get, {})["payload"] == {
            "audience": "everybody", "always": [], "never": [], "revision": 0, "hide_read_time": False,
            "always_group_ids": [], "never_group_ids": [],
        }
        bob.request(MessageType.CONTACT_ADD, {"target_user_id": alice_id})
        assert status(bob, alice_id)["online"]
        bob.pending.clear()

        draft = {"revision": 0, "audience": "contacts"}
        error(alice, update, {**draft, "always": [bob_id], "never": [bob_id]}, "invalid_input_payload")
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            error(alice, update, draft, "unknown")
        assert status(bob, alice_id)["online"]

        saved = alice.request(update, draft)["payload"]
        assert saved == {**draft, "revision": 1, "always": [], "never": [], "hide_read_time": False,
                         "always_group_ids": [], "never_group_ids": []}
        assert companion.request(get, {})["payload"] == saved
        assert any(event["type"] == "presence_privacy_changed" and event["payload"] == saved for event in companion.pending)
        assert status(bob, alice_id) == hidden
        assert pulses(bob, alice_id) == [hidden]
        assert status(alice, alice_id)["online"]
        assert not status(alice, bob_id)["online"]
        assert app.presence_service.is_user_online(alice_id)
        error(companion, update, draft, "presence_privacy_conflict")

        contacts = bob.request(MessageType.CONTACT_LIST_REQUEST, {})["payload"]["contacts"]
        assert [entry["online"] for entry in contacts if entry["user_id"] == alice_id] == [False]
        results = bob.request(MessageType.USER_SEARCH_REQUEST, {"query": "@alice"})["payload"]["results"]
        assert [entry["online"] for entry in results if entry["user_id"] == alice_id] == [False]
        bob.pending.clear()
        app._fanout_presence_transition(alice_id, False)
        app._fanout_presence_transition(alice_id, True)
        assert status(bob, alice_id) == hidden
        assert not pulses(bob, alice_id)

        app.state.account_features[bob_id] = {"premium": True}
        assert status(bob, alice_id) == hidden
        app.state.account_features[bob_id] = {}
        alice.request(MessageType.CONTACT_ADD, {"target_user_id": bob_id})
        assert status(bob, alice_id)["online"] and pulses(bob, alice_id)[-1]["online"]
        assert status(alice, bob_id)["online"]
        bob.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": alice_id})
        blocked = {**hidden, "approximate": "long_ago"}
        assert status(bob, alice_id) == blocked and pulses(bob, alice_id)[-1] == blocked
        bob.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": alice_id})
        assert status(bob, alice_id)["online"]
        selected = alice.request(update, {"revision": 1, "audience": "nobody", "always": [bob_id]})["payload"]
        assert selected["revision"] == 2 and status(bob, alice_id)["online"]

        bob.request(update, {"revision": 0, "audience": "nobody"})
        assert status(bob, alice_id) == hidden
        app.state.account_features[bob_id] = {"premium": True}
        assert status(bob, alice_id)["online"]
        bob.request(update, {"revision": 1, "audience": "everybody"})

    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"] == selected
        assert status(bob, alice_id)["online"]
        app.account_lifecycle_service.delete(bob_id, password="bob_pw")
        assert alice.request(get, {})["payload"] == {**selected, "always": [], "revision": 3}


def verify_approximate_status():
    now = [float(int(time.time()))]
    started = now[0]
    app = ServerApplication(clock=lambda: now[0])
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert status(bob, alice.actor)["online"]
        bob.pending.clear()
        alice.request(MessageType.HEARTBEAT_PING, {"client_timestamp_ms": 0})
        status(bob, alice.actor)
        assert not pulses(bob, alice.actor), "A regular heartbeat was rebroadcast as a transition."
        alice.request(MessageType.PRESENCE_PRIVACY_UPDATE_REQUEST, {"audience": "nobody", "revision": 0})
        for days, expected in ((0, "recently"), (3, "week"), (7, "month"), (30, "long_ago")):
            now[0] = started + days * 24 * 60 * 60
            result = status(bob, alice.actor)
            assert result == {"user_id": alice.actor, "online": False, "last_seen_at_ms": 0, "approximate": expected}


if __name__ == "__main__":
    with TemporaryDirectory(prefix="presence-privacy-") as tmp:
        verify(db_file=str(Path(tmp) / "presence.sqlite"))
        verify(state_file=str(Path(tmp) / "presence.json"))
    verify_approximate_status()
    print("[ok] presence audience, coarse time, reciprocity, masked pushes and restart")
