"""Exercise group exception membership and direct exception precedence over TCP."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_channel_service import error
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    app = ServerApplication(**storage)
    app.auth_service.register(username="group_peer", password="group_peer_pw",
                              display_name="Group Peer", device_id="group-exceptions-fixture")
    get = MessageType.PROFILE_BIO_PRIVACY_GET_REQUEST
    update = MessageType.PROFILE_BIO_PRIVACY_UPDATE_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    chat = {"conversation_id": "conv_alice_bob"}
    bio = "Available to a group"

    def create_group(owner, member, title):
        result = owner.request(MessageType.CONVERSATION_CREATE, {
            "title": title, "peer_kind": "group", "participant_user_ids": [member.actor],
        })
        assert result["type"] != "error", result
        return result["payload"]["conversation_id"]

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as another:
        alice.login("alice")
        bob.login("bob")
        another.login("group_peer")
        team = create_group(alice, bob, "Shared audience")
        second = create_group(alice, bob, "A second shared audience")
        outside = create_group(bob, another, "Outside Alice's account")
        alice.request(MessageType.PROFILE_BIO_UPDATE_REQUEST, {"bio": bio})
        assert not bob.request(details, chat)["payload"]["bio"]
        draft = {"revision": 0, "audience": "nobody"}
        error(alice, update, {**draft, "always_group_ids": [outside]}, "invalid_input_payload")
        error(alice, update, {**draft, "always_group_ids": [chat["conversation_id"]]}, "invalid_input_payload")
        error(alice, update, {**draft, "always_group_ids": [team], "never_group_ids": [team]}, "invalid_input_payload")
        assert alice.request(update, {**draft, "always_group_ids": [team]})["payload"]["always_group_ids"] == [team]
        assert bob.request(details, chat)["payload"]["bio"] == bio
        blocked = {"revision": 1, "audience": "contacts", "never_group_ids": [second]}
        assert alice.request(update, blocked)["payload"]["always_group_ids"] == [team]
        assert not bob.request(details, chat)["payload"]["bio"]
        alice.request(update, {"revision": 2, "audience": "nobody", "always": [bob.actor]})
        assert bob.request(details, chat)["payload"]["bio"] == bio
        alice.request(update, {"revision": 3, "audience": "nobody", "never": [bob.actor], "never_group_ids": []})
        assert not bob.request(details, chat)["payload"]["bio"]
        saved = alice.request(update, {"revision": 4, "audience": "nobody", "never": []})["payload"]
        assert bob.request(details, chat)["payload"]["bio"] == bio

        call = alice.request(MessageType.CALL_PRIVACY_UPDATE_REQUEST, {
            "revision": 0, "audience": "nobody", "always_group_ids": [team],
        })["payload"]
        assert call["always_group_ids"] == [team]
        invite = bob.request(MessageType.CALL_INVITE_REQUEST, {"callee_user_id": alice.actor, "kind": "audio"})
        assert invite["payload"]["state"] == "ringing"
        bob.request(MessageType.CALL_END_REQUEST, {"call_id": invite["payload"]["call_id"]})

        leave = bob.request(MessageType.CONVERSATION_LEAVE_REQUEST, {"conversation_id": team, "confirmed": True})
        assert leave["type"] == "conversation_updated"
        assert not bob.request(details, chat)["payload"]["bio"]
        error(bob, MessageType.CALL_INVITE_REQUEST, {"callee_user_id": alice.actor, "kind": "video"}, "calls_restricted")

    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"] == saved
        assert not bob.request(details, chat)["payload"]["bio"]


if __name__ == "__main__":
    with TemporaryDirectory(prefix="group-privacy-exceptions-") as tmp:
        verify(db_file=str(Path(tmp) / "groups.sqlite"))
        verify(state_file=str(Path(tmp) / "groups.json"))
    print("[ok] per-account and group precedence, live membership and restart")
