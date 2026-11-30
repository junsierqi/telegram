"""Verify account chat folders over a real control-plane connection and storage."""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def check_chat_folders(**storage):
    app = ServerApplication(**storage)
    read = MessageType.CHAT_FOLDERS_GET_REQUEST
    edit = MessageType.CHAT_FOLDERS_UPDATE_REQUEST

    def update(peer, revision, *folders):
        return peer.request(edit, {"expected_revision": revision, "folders": list(folders)})

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as alice_mobile, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        login = alice_mobile.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "folder-mobile-fixture",
        })["payload"]
        alice_mobile.credential, alice_mobile.actor = login["session_id"], login["user_id"]
        private_id = bob.request(MessageType.CONVERSATION_OPEN_DIRECT_REQUEST, {"target_user_id": bob.actor})["payload"]["conversation_id"]
        mine = {"folder_id": "friends-1", "name": " Friends ", "categories": ["contacts"],
                "included_conversation_ids": ["conv_alice_bob"], "exclude_muted": True}
        groups = {"folder_id": "groups-2", "name": "Groups", "categories": ["groups"], "exclude_read": True}
        assert alice.request(read, {})["payload"] == {"revision": 0, "folders": []}
        foreign = {**mine, "included_conversation_ids": [private_id]}
        assert update(alice, 0, foreign)["payload"]["code"] == "invalid_chat_folder"
        assert update(alice, 0, mine, mine)["payload"]["code"] == "invalid_chat_folder"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("fixture storage failure")):
            assert update(alice, 0, mine)["payload"]["code"] == "unknown"
        assert alice.request(read, {})["payload"] == {"revision": 0, "folders": []}
        saved = update(alice, 0, mine, groups)
        assert saved["type"] == "chat_folders_response", saved
        rows = saved["payload"]["folders"]
        assert saved["payload"]["revision"] == 1 and [row["name"] for row in rows] == ["Friends", "Groups"]
        assert rows[0]["included_conversation_ids"] == ["conv_alice_bob"] and rows[0]["exclude_muted"]
        assert rows[1]["exclude_read"]
        assert alice_mobile.request(read, {})["payload"] == saved["payload"]
        assert any(frame["type"] == "chat_folders_response" and frame["payload"] == saved["payload"]
                   for frame in alice_mobile.pending)
        assert bob.request(read, {})["payload"] == {"revision": 0, "folders": []}
        assert not any(frame["type"] == "chat_folders_response" for frame in bob.pending)
        assert update(alice_mobile, 0, groups)["payload"]["code"] == "chat_folders_conflict"
        assert update(alice, 1, mine, groups)["payload"]["revision"] == 1, "unchanged retry advanced revision"
        reordered = update(alice_mobile, 1, groups, mine)["payload"]
        assert [row["name"] for row in reordered["folders"]] == ["Groups", "Friends"]
        assert reordered["revision"] == 2
        assert alice.request(MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST, {"notifications_enabled": False})["type"] == "account_settings_response"
        assert alice.request(MessageType.GROUP_INVITE_PRIVACY_UPDATE_REQUEST, {"audience": "nobody"})["type"] == "account_settings_response"
        assert alice.request(read, {})["payload"] == reordered

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(read, {})["payload"] == reordered
        preferences = alice.request(MessageType.ACCOUNT_SETTINGS_GET_REQUEST, {})["payload"]
        assert not preferences["notifications_enabled"] and preferences["who_can_add_to_groups"] == "nobody"
        cleared = update(alice, 2)["payload"]
        assert cleared == {"revision": 3, "folders": []}
        synced = alice.request(MessageType.CONVERSATION_SYNC, {})["payload"]["conversations"]
        assert any(row["conversation_id"] == "conv_alice_bob" for row in synced), "deleting a folder removed a chat"


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-chat-folders-") as directory:
        check_chat_folders(db_file=str(Path(directory) / "runtime.sqlite3"))
        print("[ok ] SQLite chat folder scope, persistence, conflict, other preferences and restart")
        check_chat_folders(state_file=str(Path(directory) / "runtime.json"))
        print("[ok ] JSON chat folder scope, persistence, conflict, other preferences and restart")
