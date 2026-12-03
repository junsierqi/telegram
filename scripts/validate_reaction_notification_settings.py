"""Exercise owned reaction/poll notification preferences through real service paths."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import ErrorCode, MessageType as T, ServiceError

GET = T.REACTION_NOTIFICATION_SETTINGS_GET_REQUEST
UPDATE = T.REACTION_NOTIFICATION_SETTINGS_UPDATE_REQUEST
RESPONSE = "reaction_notification_settings_response"
CHANGED = "reaction_notification_settings_changed"
DEFAULTS = {"revision": 0, "messages_from": 2, "poll_votes_from": 2, "show_previews": True}


def read(peer: Peer) -> dict:
    response = peer.request(GET, {})
    assert response["type"] == RESPONSE, response["type"]
    return response["payload"]


def changed_events(peer: Peer) -> list[dict]:
    read(peer)
    events = [item for item in peer.pending if item["type"] == CHANGED]
    peer.pending.clear()
    return events


def update(peer: Peer, payload: dict) -> dict:
    response = peer.request(UPDATE, payload)
    assert response["type"] == RESPONSE, response.get("payload", {}).get("code")
    return response["payload"]


def reject(peer: Peer, kind: T, payload: dict, code: str) -> None:
    response = peer.request(kind, payload)
    assert response["type"] == "error" and response["payload"]["code"] == code, response["type"]


def verify(**storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address, Peer(address) as alice, Peer(address) as bob, Peer(address) as companion:
        alice.login("alice")
        bob.login("bob")
        signed = companion.request(T.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "owned-reaction-settings-companion",
        })["payload"]
        companion.credential, companion.actor = signed["session_id"], signed["user_id"]
        assert read(alice) == DEFAULTS and read(companion) == DEFAULTS and read(bob) == DEFAULTS
        assert "reaction_notification_settings" not in app.state.account_settings.get("u_alice", {})
        exported = alice.request(T.ACCOUNT_EXPORT_REQUEST, {})
        assert "reaction_notification_settings" not in exported["payload"], "Default metadata changed the legacy export"
        spoofed = companion.request(GET, {}, actor="u_bob")
        assert spoofed["type"] == "error"
        original_rules = app.notification_rules.get("u_alice")
        saved = update(alice, {"revision": 0, "messages_from": 1})
        assert saved == {**DEFAULTS, "revision": 1, "messages_from": 1}
        events = changed_events(companion)
        assert len(events) == 1 and events[0]["payload"] == saved
        assert events[0]["actor_user_id"] == "u_alice" and events[0]["session_id"] == companion.credential
        assert not changed_events(bob)
        changed_events(alice)
        assert update(alice, {"revision": 1, "messages_from": 1}) == saved
        assert not changed_events(companion)
        with patch.object(app.state, "save_runtime_state") as save:
            assert app.reaction_notification_settings.update("u_alice", 1, messages_from=1) == (saved, False)
            save.assert_not_called()
        reject(alice, UPDATE, {"revision": 0, "messages_from": 0}, "reaction_notification_settings_conflict")
        for payload in (
            {"revision": 1}, {"revision": True, "messages_from": 0},
            {"revision": -1, "messages_from": 0}, {"revision": 1, "messages_from": True},
            {"revision": 1, "messages_from": 2.0}, {"revision": 1, "messages_from": 3},
            {"revision": 1, "poll_votes_from": -1}, {"revision": 1, "poll_votes_from": "1"},
            {"revision": 1, "show_previews": 0}, {"revision": 1, "show_previews": "false"},
        ):
            reject(alice, UPDATE, payload, "invalid_input_payload")
        assert read(alice) == saved and not changed_events(companion)
        previous = deepcopy(app.state.account_settings)

        def fail_changed_preferences():
            assert app.state.account_settings["u_alice"]["reaction_notification_settings"]["revision"] == 2
            raise OSError("Owned changed-state reaction preference write failure")

        with patch.object(app.state, "save_runtime_state", side_effect=fail_changed_preferences):
            reject(alice, UPDATE, {"revision": 1, "poll_votes_from": 0, "show_previews": False}, "unknown")
        assert app.state.account_settings == previous and not changed_events(companion)
        assert ServerApplication(**storage).reaction_notification_settings.get("u_alice") == saved
        saved = update(alice, {"revision": 1, "poll_votes_from": 0, "show_previews": False})
        assert saved == {"revision": 2, "messages_from": 1, "poll_votes_from": 0, "show_previews": False}
        assert changed_events(companion)[0]["payload"] == saved
        changed_events(alice)
        with ThreadPoolExecutor(max_workers=2) as pool:
            attempts = list(pool.map(lambda item: item[0].request(UPDATE, {
                "revision": 2, "messages_from": item[1],
            }), ((alice, 0), (companion, 2))))
        assert sum(item["type"] == RESPONSE for item in attempts) == 1
        assert sum(item["type"] == "error" and item["payload"]["code"] == "reaction_notification_settings_conflict"
                   for item in attempts) == 1
        saved = read(alice)
        assert saved["revision"] == 3 and read(companion) == saved
        assert saved["poll_votes_from"] == 0 and not saved["show_previews"]
        assert read(bob) == DEFAULTS and not changed_events(bob)
        assert app.notification_rules.get("u_alice") == original_rules
        exported = alice.request(T.ACCOUNT_EXPORT_REQUEST, {})
        assert exported["payload"]["reaction_notification_settings"] == saved
        archived = alice.request(T.ACCOUNT_ARCHIVE_INDEX_REQUEST, {
            "include_chats": False, "sections": ["other"], "after_chat_id": "",
        })
        assert archived["type"] == "account_archive_index_response"
        assert json.loads(archived["payload"]["metadata_json"])["reaction_notification_settings"] == saved
        assert "reaction_notification_settings" not in bob.request(T.ACCOUNT_EXPORT_REQUEST, {})["payload"]
    restored = ServerApplication(**storage)
    assert restored.reaction_notification_settings.get("u_alice") == saved
    with local_server(restored) as address, Peer(address) as alice:
        alice.login("alice")
        with patch.object(restored.state, "save_runtime_state", side_effect=OSError("Owned deletion write failure")):
            reject(alice, T.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"}, "unknown")
        assert restored.reaction_notification_settings.get("u_alice") == saved
        assert alice.request(T.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})["type"] == "account_delete_response"
    reloaded = ServerApplication(**storage)
    assert "u_alice" not in reloaded.state.account_settings
    try:
        reloaded.reaction_notification_settings.get("u_alice")
        raise AssertionError("Deleted account preferences remained accessible")
    except ServiceError as error:
        assert error.code == ErrorCode.UNKNOWN_USER
    assert reloaded.reaction_notification_settings.get("u_bob") == DEFAULTS
    print("[ok] actual reaction preference TCP/defaults/partial/no-op/conflict/owner/sync/rollback/concurrency/export/delete/reload")


def verify_sdk(binary: Path, **storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as address:
        result = subprocess.run([str(binary.resolve()), address[0], str(address[1])],
                                capture_output=True, text=True, timeout=60)
        assert result.returncode == 0, result.stdout + result.stderr
        assert "actual Qt-free reaction preference RPC/push/defaults/partial/no-op/conflict/owner/master ok" in result.stdout
    restored = ServerApplication(**storage)
    assert restored.reaction_notification_settings.get("u_alice") == {
        "revision": 4, "messages_from": 2, "poll_votes_from": 2, "show_previews": False,
    }
    assert restored.reaction_notification_settings.get("u_bob") == DEFAULTS
    print("[ok] actual Qt-free reaction preference RPC/push/defaults/partial/no-op/conflict/owner/master and reload")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_REACTION_SETTINGS_TEST_BINARY"))
    parser.add_argument("--sdk-only", action="store_true")
    args = parser.parse_args()
    if args.sdk_only and not args.binary:
        parser.error("--sdk-only requires --binary")
    with tempfile.TemporaryDirectory(prefix="reaction-settings-state-") as temporary:
        for name, key, suffix in (("JSON", "state_file", ".json"), ("SQLite", "db_file", ".sqlite3")):
            if not args.sdk_only:
                verify(**{key: str(Path(temporary) / ("settings" + suffix))})
                print("[ok]", name, "owned reaction preferences")
            if args.binary:
                verify_sdk(args.binary, **{key: str(Path(temporary) / ("sdk-settings" + suffix))})
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
