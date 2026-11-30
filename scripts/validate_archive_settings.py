"""Exercise durable archive settings and incoming-message behavior over TCP."""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_channel_service import snapshot
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def check_archive(**storage):
    app = ServerApplication(**storage)
    app.auth_service.register(username="archive_stranger", password="archive_stranger_pw",
                              display_name="Archive Stranger", device_id="archive-fixture")
    get_rules = MessageType.ARCHIVE_SETTINGS_GET_REQUEST
    update_rules = MessageType.ARCHIVE_SETTINGS_UPDATE_REQUEST
    seeded = "conv_alice_bob"

    def set_policy(peer, revision, policy, auto=False):
        return peer.request(update_rules, {
            "expected_revision": revision, "unarchive_policy": policy, "archive_and_mute": auto,
        })

    def archive(peer, conversation_id=seeded):
        reply = peer.request(MessageType.CONVERSATION_ARCHIVE_TOGGLE_REQUEST, {
            "conversation_id": conversation_id, "archived": True,
        })
        assert reply["type"] == "conversation_archive_toggle_response", reply["payload"]

    def send(peer, chat_id, text):
        return peer.request(MessageType.MESSAGE_SEND, {"conversation_id": chat_id, "text": text})

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as stranger:
        alice.login("alice")
        bob.login("bob")
        stranger.login("archive_stranger")
        defaults = {"revision": 0, "unarchive_policy": "any_unmuted", "archive_and_mute": False}
        assert bob.request(get_rules, {})["payload"] == defaults
        archive(bob)
        counts = len(app.state.conversations[seeded].messages)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("failed message transaction")):
            assert send(alice, seeded, "must roll back")["payload"]["code"] == "unknown"
        assert len(app.state.conversations[seeded].messages) == counts and snapshot(bob, seeded)["archived"]
        assert send(alice, seeded, "unmuted message")["type"] == "message_deliver"
        assert not snapshot(bob, seeded)["archived"]
        assert any(frame["type"] == "conversation_preferences_changed"
                   and frame["payload"] == {"conversation_id": seeded, "archived": False, "muted_until_ms": 0}
                   for frame in bob.pending)
        assert set_policy(bob, 0, "invented")["payload"]["code"] == "invalid_archive_settings"
        assert set_policy(bob, 0, "none")["payload"]["revision"] == 1
        assert set_policy(bob, 0, "any_unmuted")["payload"]["code"] == "archive_settings_conflict"
        archive(bob)
        assert send(alice, seeded, "keep despite unread")["type"] == "message_deliver"
        assert snapshot(bob, seeded)["archived"]
        folder = {"folder_id": "keep", "name": "Stay Archive", "included_conversation_ids": [seeded]}
        reply = bob.request(MessageType.CHAT_FOLDERS_UPDATE_REQUEST, {"expected_revision": 0, "folders": [folder]})
        assert reply["type"] == "chat_folders_response", reply["payload"]
        assert set_policy(bob, 1, "not_in_folders_unmuted", True)["payload"]["revision"] == 2
        assert send(alice, seeded, "keep because in a folder")["type"] == "message_deliver"
        assert snapshot(bob, seeded)["archived"]
        bob.request(MessageType.CHAT_FOLDERS_UPDATE_REQUEST, {"expected_revision": 1, "folders": []})
        assert send(alice, seeded, "no longer in a folder")["type"] == "message_deliver"
        assert not snapshot(bob, seeded)["archived"]
        archive(bob)
        reply = bob.request(MessageType.CONVERSATION_MUTE_UPDATE_REQUEST, {"conversation_id": seeded, "muted_until_ms": -1})
        assert reply["type"] == "conversation_mute_update_response", reply["payload"]
        assert send(alice, seeded, "muted stays archived")["type"] == "message_deliver"
        assert snapshot(bob, seeded)["archived"] and not snapshot(alice, seeded)["archived"]

        unknown = open_chat(stranger, bob.actor)["conversation_id"]
        assert send(stranger, unknown, "first message from an unknown account")["type"] == "message_deliver"
        other_view = snapshot(bob, unknown)
        assert other_view["archived"] and other_view["muted_until_ms"] == -1
        stranger_view = snapshot(stranger, unknown)
        assert not stranger_view["archived"] and stranger_view["muted_until_ms"] == 0
        invited_group = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Group from a non-contact", "participant_user_ids": [bob.actor],
        })["payload"]["conversation_id"]
        assert snapshot(bob, invited_group)["archived"] and snapshot(bob, invited_group)["muted_until_ms"] == -1
        assert not snapshot(alice, invited_group)["archived"]
        assert any(frame["type"] == "conversation_updated" and frame["payload"]["conversation_id"] == invited_group
                   and frame["payload"]["archived"] and frame["payload"]["muted_until_ms"] == -1 for frame in bob.pending)
        channel = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Channel from a non-contact", "peer_kind": "channel",
        })["payload"]["conversation_id"]
        added = alice.request(MessageType.CONVERSATION_ADD_PARTICIPANT, {"conversation_id": channel, "user_id": bob.actor})
        assert added["type"] == "conversation_updated"
        assert snapshot(bob, channel)["archived"] and snapshot(bob, channel)["muted_until_ms"] == -1
        assert alice.request(get_rules, {})["payload"] == defaults
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("failed settings transaction")):
            assert set_policy(bob, 2, "none")["payload"]["code"] == "unknown"

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as bob:
        bob.login("bob")
        assert bob.request(get_rules, {})["payload"] == {
            "revision": 2, "unarchive_policy": "not_in_folders_unmuted", "archive_and_mute": True,
        }
        assert snapshot(bob, unknown)["archived"] and snapshot(bob, unknown)["muted_until_ms"] == -1
        assert snapshot(bob, invited_group)["archived"] and snapshot(bob, channel)["archived"]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-archive-settings-") as directory:
        check_archive(db_file=str(Path(directory) / "runtime.sqlite3"))
        print("[ok ] SQLite archive policies, incoming messages, account scope, rollback and restart")
        check_archive(state_file=str(Path(directory) / "runtime.json"))
        print("[ok ] JSON archive policies, incoming messages, account scope, rollback and restart")
