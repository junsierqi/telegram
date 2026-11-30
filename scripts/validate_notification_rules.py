"""Validate durable categories and conversation exceptions through TCP."""
from __future__ import annotations

import sys
import tempfile
import time
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    app = ServerApplication(**storage)
    chat = "conv_alice_bob"
    get = MessageType.NOTIFICATION_RULES_GET_REQUEST
    change = MessageType.NOTIFICATION_RULES_UPDATE_REQUEST
    exception = {"conversation_id": chat, "muted_until_ms": 0, "sound_enabled": False, "preview_enabled": False}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as second_device:
        alice.login("alice")
        bob.login("bob")
        second = second_device.request(MessageType.LOGIN_REQUEST, {
            "username": "bob", "password": "bob_pw", "device_id": "another-bob-device",
        })["payload"]
        second_device.credential, second_device.actor = second["session_id"], second["user_id"]
        initial = bob.request(get, {})["payload"]
        assert initial == {"revision": 0, "categories": {"private": True, "groups": True, "channels": True},
                           "exceptions": [], "category_mutes": {}, "account_enabled": True, "account_previews": True}
        changed = bob.request(change, {"revision": 0, "category": "private", "enabled": False})["payload"]
        assert changed["revision"] == 1 and not changed["categories"]["private"]
        assert second_device.request(get, {})["payload"] == changed
        assert any(frame["type"] == "notification_rules_changed" and frame["payload"] == changed for frame in second_device.pending)
        assert alice.request(get, {})["payload"] == initial
        assert second_device.request(change, {"revision": 0, "exceptions": [exception]})["payload"]["code"] == "notification_rules_conflict"
        invalid_peer = {**exception, "conversation_id": "not-bobs-chat"}
        assert bob.request(change, {"revision": 1, "exceptions": [exception, invalid_peer]})["payload"]["code"] == "conversation_access_denied"
        assert bob.request(get, {})["payload"] == changed
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("write failed")):
            assert bob.request(change, {"revision": 1, "exceptions": [exception]})["type"] == "error"
        assert bob.request(get, {})["payload"] == changed
        saved = bob.request(change, {"revision": 1, "exceptions": [exception]})["payload"]
        assert saved["revision"] == 2 and saved["exceptions"] == [{**exception, "category": "private"}]

    restored = ServerApplication(**storage)
    conversation = restored.state.conversations[chat]
    now = int(time.time() * 1000)
    assert restored.notification_rules.get("u_bob") == saved
    assert restored.notification_rules.effective("u_bob", conversation, now) == (True, False, False)
    restored.push_token_service.register(user_id="u_bob", device_id="recipient", platform="fcm", token="fixture-token")
    with patch.object(restored.presence_service, "is_user_online", return_value=False):
        restored._enqueue_mock_pushes_for_offline_recipients(conversation_id=chat, sender_user_id="u_alice", body_summary="Private text")
    delivery, = restored.push_token_service.drain_pending()
    assert delivery.body_summary == "New message" and not delivery.sound_enabled
    restored.state.account_settings["u_bob"]["notifications_enabled"] = False
    assert not restored.notification_rules.effective("u_bob", conversation, now)[0]
    restored.state.account_settings["u_bob"]["notifications_enabled"] = True
    original = restored.notification_rules.update("u_bob", 2, "", None,
        [{"conversation_id": chat, "remove": True}], now)
    assert original["revision"] == 3 and original["exceptions"] == []
    assert not restored.notification_rules.effective("u_bob", conversation, now)[0]
    timed = {**exception, "muted_until_ms": now + 30_000}
    restored.notification_rules.update("u_bob", 3, "private", True, [timed], now)
    assert not restored.notification_rules.effective("u_bob", conversation, now)[0]
    assert restored.notification_rules.effective("u_bob", conversation, now + 31_000)[0]

    restored.clock = lambda: now / 1000
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        group = alice.request(MessageType.CONVERSATION_CREATE, {
            "title": "Independent group notifications", "participant_user_ids": ["u_bob"],
        })["payload"]["conversation_id"]
        group_exception = {**exception, "conversation_id": group}
        assert bob.request(change, {"revision": 4, "exceptions": [group_exception]})["payload"]["revision"] == 5
        mute_category = {"revision": 5, "category": "private", "category_muted_until_ms": now + 60_000}
        assert bob.request(change, {**mute_category, "category_muted_until_ms": -1})["payload"]["code"] == "invalid_input_payload"
        muted = bob.request(change, mute_category)["payload"]
        assert muted["revision"] == 6 and muted["category_mutes"] == {"private": now + 60_000}
        clear = {"revision": 6, "category": "private", "clear_exceptions": True}
        with patch.object(restored.state, "save_runtime_state", side_effect=OSError("write failed")):
            assert bob.request(change, clear)["type"] == "error"
        assert bob.request(get, {})["payload"] == muted
        removed = bob.request(change, clear)["payload"]
        assert removed["revision"] == 7 and removed["exceptions"] == [{**group_exception, "category": "groups"}]
        assert bob.request(change, clear)["payload"]["code"] == "notification_rules_conflict"
        assert not restored.notification_rules.effective("u_bob", conversation, now + 31_000)[0]
        assert restored.notification_rules.effective("u_bob", conversation, now + 60_000)[0]

    latest = ServerApplication(**storage)
    assert latest.notification_rules.get("u_bob") == removed
    cancelled = latest.notification_rules.update("u_bob", 7, "private", True, [], now)
    assert not cancelled["category_mutes"] and cancelled["exceptions"] == removed["exceptions"]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-notifications-") as directory:
        verify(db_file=str(Path(directory) / "notifications.sqlite"))
        print("[ok ] SQLite rules, live device sync, private scope, rollback, preview and sound delivery")
        verify(state_file=str(Path(directory) / "notifications.json"))
        print("[ok ] JSON rules, live device sync, private scope, rollback, preview and sound delivery")
