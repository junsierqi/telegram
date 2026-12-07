"""Validate durable categories and conversation exceptions through TCP."""
from __future__ import annotations

import argparse
import os
import subprocess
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
                           "exceptions": [], "category_mutes": {}, "account_enabled": True, "account_previews": True,
                           "category_sounds": {"private": True, "groups": True, "channels": True}}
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
        assert saved["revision"] == 2 and saved["exceptions"] == [{**exception, "category": "private", "inherit_sound": False}]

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
        assert removed["revision"] == 7 and removed["exceptions"] == [{**group_exception, "category": "groups", "inherit_sound": False}]
        assert bob.request(change, clear)["payload"]["code"] == "notification_rules_conflict"
        assert not restored.notification_rules.effective("u_bob", conversation, now + 31_000)[0]
        assert restored.notification_rules.effective("u_bob", conversation, now + 60_000)[0]

    latest = ServerApplication(**storage)
    assert latest.notification_rules.get("u_bob") == removed
    cancelled = latest.notification_rules.update("u_bob", 7, "private", True, [], now)
    assert not cancelled["category_mutes"] and cancelled["exceptions"] == removed["exceptions"]


def verify_account_versions(**storage) -> None:
    app = ServerApplication(**storage)
    get = MessageType.NOTIFICATION_RULES_GET_REQUEST
    change = MessageType.NOTIFICATION_RULES_UPDATE_REQUEST
    with local_server(app) as address, Peer(address) as owner, Peer(address) as observer:
        owner.login("alice")
        login = observer.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "notification-version-observer",
        })["payload"]
        observer.credential, observer.actor = login["session_id"], login["user_id"]
        initial = owner.request(get, {})["payload"]
        assert initial["revision"] == 0
        assert owner.request(change, {"revision": 0, "category": "private", "enabled": False})["type"] == "notification_rules_response"
        exception = {"conversation_id": "conv_alice_bob", "muted_until_ms": -1,
                     "sound_enabled": False, "preview_enabled": False}
        assert owner.request(change, {"revision": 1, "exceptions": [exception]})["type"] == "notification_rules_response"
        until = int(time.time() * 1000) + 60_000
        before = owner.request(change, {"revision": 2, "category": "groups", "category_muted_until_ms": until})["payload"]
        assert before["revision"] == 3
        flags = {"notifications_enabled": False, "message_preview_enabled": False}
        assert owner.request(MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST, flags)["type"] == "account_settings_response"
        saved = owner.request(get, {})["payload"]
        assert saved["revision"] == 4 and not saved["account_enabled"] and not saved["account_previews"]
        for key in ("categories", "exceptions", "category_mutes", "category_sounds"):
            assert saved[key] == before[key]
        assert observer.request(get, {})["payload"] == saved
        assert any(frame["type"] == "notification_rules_changed" and frame["payload"] == saved
                   and frame["actor_user_id"] == owner.actor and frame["session_id"] == observer.credential
                   for frame in observer.pending)
        observer.pending.clear()
        assert owner.request(MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST, {**flags, "proxy_mode": "none"})["type"] == "account_settings_response"
        assert owner.request(get, {})["payload"] == saved
        assert observer.request(get, {})["payload"] == saved
        assert not any(frame["type"] == "notification_rules_changed" for frame in observer.pending)
        failed = False
        original_save = app.state.save_runtime_state

        def fail_changed_revision():
            nonlocal failed
            candidate = app.state.account_settings.get("u_alice", {})
            if candidate.get("notification_rules", {}).get("revision") == 5 and candidate.get("notifications_enabled"):
                failed = True
                raise OSError("Owned account notification save failure")
            return original_save()

        with patch.object(app.state, "save_runtime_state", side_effect=fail_changed_revision):
            assert owner.request(MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST, {
                "notifications_enabled": True, "message_preview_enabled": True,
            })["type"] == "error"
        assert failed, "Failure did not reach changed account data/revision"
        assert owner.request(get, {})["payload"] == saved
        assert observer.request(get, {})["payload"] == saved
        assert not any(frame["type"] == "notification_rules_changed" for frame in observer.pending)
        stale = owner.request(change, {"revision": 3, "category": "private", "enabled": True})
        assert stale["type"] == "error" and stale["payload"]["code"] == "notification_rules_conflict"
        assert observer.request(get, {}, actor="u_bob")["type"] == "error"
        assert owner.request(get, {})["payload"] == saved
    restored = ServerApplication(**storage)
    assert restored.notification_rules.get("u_alice") == saved
    assert restored.state.account_settings["u_alice"]["proxy_mode"] == "none"
    with local_server(restored) as address, Peer(address) as owner:
        owner.login("alice")
        assert owner.request(MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST, {
            "notifications_enabled": True, "message_preview_enabled": True,
        })["type"] == "account_settings_response"
        enabled = owner.request(get, {})["payload"]
        assert enabled["revision"] == 5 and enabled["account_enabled"] and enabled["account_previews"]
        assert owner.request(change, {"revision": 4, "category": "private", "enabled": True})["payload"]["code"] == "notification_rules_conflict"
        assert owner.request(change, {"revision": 5, "category": "private", "enabled": True})["payload"]["revision"] == 6
    assert ServerApplication(**storage).notification_rules.get("u_alice")["revision"] == 6


def verify_sound_policy(**storage) -> None:
    app = ServerApplication(**storage)
    get = MessageType.NOTIFICATION_RULES_GET_REQUEST
    change = MessageType.NOTIFICATION_RULES_UPDATE_REQUEST
    chat = "conv_alice_bob"
    with local_server(app) as address, Peer(address) as owner, Peer(address) as observer, Peer(address) as bob:
        owner.login("alice")
        bob.login("bob")
        login = observer.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "tone-policy-observer",
        })["payload"]
        observer.credential, observer.actor = login["session_id"], login["user_id"]
        initial = owner.request(get, {})["payload"]
        assert initial["category_sounds"] == {"private": True, "groups": True, "channels": True}
        assert owner.request(change, {"revision": 0, "category": "private", "category_sound_enabled": True})["payload"] == initial
        for revision, category in enumerate(("private", "groups", "channels")):
            saved = owner.request(change, {"revision": revision, "category": category, "category_sound_enabled": False})["payload"]
            assert saved["revision"] == revision + 1 and not saved["category_sounds"][category]
        assert observer.request(get, {})["payload"] == saved
        assert bob.request(get, {})["payload"] == initial
        now = int(time.time() * 1000)
        assert app.notification_rules.effective("u_alice", app.state.conversations[chat], now) == (True, False, True)
        for kind in ("group", "channel"):
            created = owner.request(MessageType.CONVERSATION_CREATE, {
                "title": "Owned sound " + kind, "participant_user_ids": ["u_bob"], "peer_kind": kind,
            })["payload"]["conversation_id"]
            assert app.notification_rules.effective("u_alice", app.state.conversations[created], now) == (True, False, True)
        entry = {"conversation_id": chat, "muted_until_ms": None, "sound_enabled": True, "preview_enabled": None}
        explicit = owner.request(change, {"revision": 3, "exceptions": [entry]})["payload"]
        assert explicit["revision"] == 4 and not explicit["exceptions"][0]["inherit_sound"]
        assert app.notification_rules.effective("u_alice", app.state.conversations[chat], now)[1]
        inherited = owner.request(change, {"revision": 4, "exceptions": [{**entry, "inherit_sound": True}]})["payload"]
        assert inherited["revision"] == 5 and inherited["exceptions"][0]["inherit_sound"]
        assert not inherited["exceptions"][0]["sound_enabled"]
        assert not app.notification_rules.effective("u_alice", app.state.conversations[chat], now)[1]
        assert owner.request(change, {"revision": 5, "category": "private", "category_sound_enabled": True})["payload"]["revision"] == 6
        preview = owner.request(change, {"revision": 6, "exceptions": [{**entry, "inherit_sound": True, "preview_enabled": False}]})["payload"]
        assert preview["revision"] == 7 and preview["exceptions"][0]["inherit_sound"]
        assert app.notification_rules.effective("u_alice", app.state.conversations[chat], now) == (True, True, False)
        saved = owner.request(change, {"revision": 7, "category": "private", "category_sound_enabled": False})["payload"]
        assert saved["revision"] == 8
        assert observer.request(get, {})["payload"] == saved
        observer.pending.clear()
        failed = False
        original_save = app.state.save_runtime_state

        def fail_new_sound():
            nonlocal failed
            candidate = app.state.account_settings.get("u_alice", {}).get("notification_rules", {})
            if candidate.get("revision") == 9 and candidate.get("category_sounds", {}).get("private"):
                failed = True
                raise OSError("Owned category sound save failure")
            return original_save()

        with patch.object(app.state, "save_runtime_state", side_effect=fail_new_sound):
            assert owner.request(change, {"revision": 8, "category": "private", "category_sound_enabled": True})["type"] == "error"
        assert failed and owner.request(get, {})["payload"] == saved
        assert observer.request(get, {})["payload"] == saved
        assert not any(frame["type"] == "notification_rules_changed" for frame in observer.pending)
        for invalid in (0, "false", [], {}):
            assert owner.request(change, {"revision": 8, "category": "private", "category_sound_enabled": invalid})["type"] == "error"
        assert owner.request(change, {"revision": 8, "category": "unknown", "category_sound_enabled": False})["type"] == "error"
        assert owner.request(change, {"revision": 8, "exceptions": [{**entry, "inherit_sound": "true"}]})["type"] == "error"
        assert owner.request(change, {"revision": 7, "category": "private", "category_sound_enabled": True})["payload"]["code"] == "notification_rules_conflict"
        assert observer.request(change, {"revision": 8, "category": "private", "category_sound_enabled": True}, actor="u_bob")["type"] == "error"
        assert owner.request(get, {})["payload"] == saved
        app.push_token_service.register(user_id="u_alice", device_id="tone-queue", platform="fcm", token="fixture-tone-policy")
        with patch.object(app.presence_service, "is_user_online", return_value=False):
            app._enqueue_mock_pushes_for_offline_recipients(conversation_id=chat, sender_user_id="u_bob", body_summary="Owned sound policy")
        delivery, = app.push_token_service.drain_pending()
        assert not delivery.sound_enabled
    restored = ServerApplication(**storage)
    assert restored.notification_rules.get("u_alice") == saved
    assert restored.notification_rules.effective("u_alice", restored.state.conversations[chat], now) == (True, False, False)
    # Old stored rows have no inheritance marker and retain their explicit meaning.
    legacy = restored.state.account_settings["u_alice"]["notification_rules"]["exceptions"][chat]
    legacy.pop("inherit_sound")
    legacy["sound_enabled"] = True
    restored.state.save_runtime_state()
    legacy_reload = ServerApplication(**storage)
    entry = legacy_reload.notification_rules.get("u_alice")["exceptions"][0]
    assert not entry["inherit_sound"] and entry["sound_enabled"]
    assert legacy_reload.notification_rules.effective("u_alice", legacy_reload.state.conversations[chat], now) == (True, True, False)


def verify_sdk(binary: Path, **storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address:
        child = subprocess.run([str(binary.resolve()), address[0], str(address[1])],
                               capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30, check=False)
        if child.returncode:
            print(child.stdout, child.stderr)
        assert child.returncode == 0, "Actual Qt-free notification SDK/parser failed"
        assert "actual Qt-free SDK notification push/version/conflict ok" in child.stdout
    rules = ServerApplication(**storage).notification_rules.get("u_alice")
    assert rules["revision"] == 13 and not rules["account_enabled"] and not rules["account_previews"]
    assert rules["exceptions"][0]["muted_until_ms"] == 0
    restored = ServerApplication(**storage)
    assert restored.block_mute_service.get_mute("u_alice", "conv_alice_bob") == 0
    assert restored.state.conversation_preference_versions[("u_alice", "conv_alice_bob")] == 2
    assert restored.notification_rules.get("u_bob")["revision"] == 6
    assert restored.block_mute_service.get_mute("u_bob", "conv_alice_bob") == 0
    assert restored.state.conversation_preference_versions[("u_bob", "conv_alice_bob")] == 3
    assert not rules["category_sounds"]["private"]
    assert len(rules["exceptions"]) == 1 and rules["exceptions"][0]["inherit_sound"]
    print("[ok] actual Qt-free SDK typed push, account revision, conflict and reload")
    print("[ok] actual Qt-free SDK category sound and inherited/explicit peer overrides")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_NOTIFICATION_RULES_TEST_BINARY"))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="telegram-notifications-") as directory:
        folder = Path(directory)
        for label, key, suffix in (("SQLite", "db_file", ".sqlite"), ("JSON", "state_file", ".json")):
            verify(**{key: str(folder / ("notifications" + suffix))})
            verify_account_versions(**{key: str(folder / ("notification-versions" + suffix))})
            verify_sound_policy(**{key: str(folder / ("notification-tones" + suffix))})
            print("[ok]", label, "rules/version, device sync, scope, failed-save rollback and reload")
            if args.binary:
                verify_sdk(args.binary, **{key: str(folder / ("notification-sdk" + suffix))})
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
