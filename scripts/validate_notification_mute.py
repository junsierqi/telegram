"""Verify coherent peer mute intent over existing private TCP APIs and storage."""

from __future__ import annotations

import sys
import tempfile
import time
from copy import deepcopy
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_conversation_unread_state import login
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.state import ConversationMuteEntry

PEER = "conv_alice_bob"
GET = MessageType.NOTIFICATION_RULES_GET_REQUEST
UPDATE = MessageType.NOTIFICATION_RULES_UPDATE_REQUEST
MUTE = MessageType.CONVERSATION_MUTE_UPDATE_REQUEST


def rules(peer: Peer) -> dict:
    response = peer.request(GET, {})
    assert response["type"] == "notification_rules_response", response
    return response["payload"]


def events(peer: Peer) -> list[dict]:
    peer.request(MessageType.SESSION_INFO_REQUEST, {})
    result = [entry for entry in peer.pending
              if entry["type"] in ("notification_rules_changed", "conversation_preferences_changed")]
    peer.pending.clear()
    return result


def check_storage(storage: dict[str, str]) -> None:
    app = ServerApplication(**storage)
    conversation = app.state.conversations[PEER]
    now = int(time.time() * 1000)

    def enabled(at: int = now) -> bool:
        return app.notification_rules.delivery_policy("u_bob", conversation, at)[0]

    def durable_state() -> tuple:
        return deepcopy((app.state.account_settings, app.state.conversation_mutes,
                         app.state.conversation_preference_versions))

    with local_server(app) as endpoint, Peer(endpoint) as primary, Peer(endpoint) as secondary, Peer(endpoint) as alice:
        login(primary, "bob", "effective-mute-primary")
        login(secondary, "bob", "effective-mute-secondary")
        login(alice, "alice", "effective-mute-other")
        baseline = rules(primary)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("No-op must not save")) as save:
            reply = primary.request(MUTE, {"conversation_id": PEER, "muted_until_ms": 0})
            assert reply["type"] == "conversation_mute_update_response", reply
            save.assert_not_called()
        assert rules(primary) == baseline and not events(secondary)
        changed = primary.request(UPDATE, {"revision": baseline["revision"], "category": "private", "enabled": False})
        assert changed["type"] == "notification_rules_response" and not enabled()
        events(secondary)
        reply = primary.request(MUTE, {"conversation_id": PEER, "muted_until_ms": 0})
        assert reply["type"] == "conversation_mute_update_response", reply
        assert enabled(), "Actual explicit unmute did not override a disabled category"
        inherited_unmute = rules(primary)
        assert inherited_unmute["revision"] == changed["payload"]["revision"] + 1
        assert inherited_unmute["exceptions"][0]["muted_until_ms"] == 0
        assert reply["preferences_state"]["version"] == 0, "Rule-only intent changed scalar version"
        pushed = events(secondary)
        assert [entry["type"] for entry in pushed] == ["notification_rules_changed"], pushed
        assert pushed[0]["payload"] == inherited_unmute
        assert not events(alice), "Private mute policy leaked to another participant"

        reply = primary.request(MUTE, {"conversation_id": PEER, "muted_until_ms": -1})
        assert reply["preferences_state"]["version"] == 1 and not enabled()
        muted = rules(primary)
        assert muted["exceptions"][0]["muted_until_ms"] == -1
        pushed = events(secondary)
        assert {entry["type"] for entry in pushed} == {"notification_rules_changed", "conversation_preferences_changed"}
        override = {"conversation_id": PEER, "muted_until_ms": 0,
                    "sound_enabled": False, "preview_enabled": False}
        reply = primary.request(UPDATE, {"revision": muted["revision"], "exceptions": [override]})
        assert reply["type"] == "notification_rules_response" and enabled(), reply
        assert app.block_mute_service.get_mute("u_bob", PEER) == 0
        assert app.state.conversation_preference_versions[("u_bob", PEER)] == 2
        assert app.notification_rules.delivery_policy("u_bob", conversation, now)[:3] == (True, False, False)
        assert {entry["type"] for entry in events(secondary)} == {
            "notification_rules_changed", "conversation_preferences_changed"}
        current = rules(primary)
        before = durable_state()
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("No-op must not save")) as save:
            reply = primary.request(UPDATE, {"revision": current["revision"], "exceptions": [override]})
            assert reply["type"] == "notification_rules_response", reply
            save.assert_not_called()
        assert durable_state() == before and not events(secondary), "No-op published or changed policy"

        timed = {**override, "muted_until_ms": now + 60_000}
        reply = primary.request(UPDATE, {"revision": current["revision"], "exceptions": [timed]})
        assert reply["type"] == "notification_rules_response", reply
        assert not enabled() and enabled(now + 60_000), "Expired explicit mute inherited a disabled category"
        assert app.block_mute_service.get_mute("u_bob", PEER) == now + 60_000
        events(secondary)
        before = durable_state()
        current = rules(primary)
        for message_type, payload in (
            (MUTE, {"conversation_id": PEER, "muted_until_ms": 0}),
            (UPDATE, {"revision": current["revision"], "exceptions": [override]}),
            (UPDATE, {"revision": current["revision"], "category": "private", "clear_exceptions": True}),
        ):
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Owned atomic mute refusal")):
                refused = primary.request(message_type, payload)
            assert refused["type"] == "error" and refused["payload"]["code"] == "unknown", refused
            assert durable_state() == before, "Failed save changed coupled rules, scalar or watermark"
            assert not events(secondary), "Failed save published accepted policy"
        restored = ServerApplication(**storage)
        assert restored.notification_rules.get("u_bob") == current
        assert restored.block_mute_service.get_mute("u_bob", PEER) == now + 60_000
        assert restored.notification_rules.delivery_policy("u_bob", restored.state.conversations[PEER], now + 60_000)[0]
        reply = primary.request(UPDATE, {"revision": current["revision"], "category": "private", "clear_exceptions": True})
        assert reply["type"] == "notification_rules_response" and not enabled(), reply
        assert not reply["payload"]["exceptions"] and app.block_mute_service.get_mute("u_bob", PEER) == 0
        assert app.state.conversation_preference_versions[("u_bob", PEER)] == 4
        assert not events(alice), "Coupled private update leaked to another account"
        assert app.notification_rules.get("u_alice")["revision"] == 0


def check_legacy_and_bounds(storage: dict[str, str]) -> None:
    app = ServerApplication(**storage)
    key = ("u_bob", PEER)
    app.state.conversation_mutes[key] = ConversationMuteEntry(*key, -2)
    app.state.conversation_preference_versions[key] = 4
    app.state.save_runtime_state()
    with local_server(app) as endpoint, Peer(endpoint) as bob:
        bob.login("bob")
        legacy = rules(bob)
        assert legacy["revision"] == 0 and legacy["exceptions"][0]["muted_until_ms"] == -1
        assert "notification_rules" not in app.state.account_settings.get("u_bob", {})
        change = {**legacy["exceptions"][0], "sound_enabled": False, "inherit_sound": False}
        saved = bob.request(UPDATE, {"revision": 0, "exceptions": [change]})
        assert saved["type"] == "notification_rules_response" and saved["payload"]["revision"] == 1
        assert app.block_mute_service.get_mute(*key) == -2 and app.state.conversation_preference_versions[key] == 4
        normalized = bob.request(MUTE, {"conversation_id": PEER, "muted_until_ms": -1})
        assert normalized["type"] == "conversation_mute_update_response", normalized
        assert normalized["preferences_state"]["muted_until_ms"] == -1
        assert normalized["preferences_state"]["version"] == 5 and rules(bob)["revision"] == 1
        events(bob)
        for scalar_version, rule_revision in ((2_147_483_647, 1), (5, 2_147_483_647)):
            app.state.conversation_preference_versions[key] = scalar_version
            app.state.account_settings["u_bob"]["notification_rules"]["revision"] = rule_revision
            app.state.save_runtime_state()
            before = deepcopy((app.state.account_settings, app.state.conversation_mutes,
                               app.state.conversation_preference_versions))
            for message_type, payload in (
                (MUTE, {"conversation_id": PEER, "muted_until_ms": 0}),
                (UPDATE, {"revision": rule_revision, "exceptions": [{**change, "muted_until_ms": 0}]}),
            ):
                rejected = bob.request(message_type, payload)
                assert rejected["type"] == "error" and rejected["payload"]["code"] == "unknown", rejected
                assert deepcopy((app.state.account_settings, app.state.conversation_mutes,
                                 app.state.conversation_preference_versions)) == before
                assert not events(bob), "Overflow published accepted mute state"
            with patch.object(app.state, "save_runtime_state", side_effect=OSError("Bounded no-op must not save")) as save:
                assert bob.request(MUTE, {"conversation_id": PEER, "muted_until_ms": -1})["type"] == "conversation_mute_update_response"
                assert bob.request(UPDATE, {"revision": rule_revision, "exceptions": [change]})["type"] == "notification_rules_response"
                save.assert_not_called()
            assert not events(bob)
            restored = ServerApplication(**storage)
            assert restored.state.conversation_preference_versions[key] == scalar_version
            assert restored.notification_rules.get("u_bob")["revision"] == rule_revision
            assert restored.block_mute_service.get_mute(*key) == -1


def check_existing_deadline_sound(storage: dict[str, str], kind: str) -> None:
    app = ServerApplication(**storage)
    now = int(time.time() * 1000)
    until = now - 1000 if kind == "expired" else now + 400 * 86400 * 1000
    key = ("u_bob", PEER)
    with local_server(app) as endpoint, Peer(endpoint) as bob:
        bob.login("bob")
        reply = bob.request(MUTE, {"conversation_id": PEER, "muted_until_ms": until})
        assert reply["type"] == "conversation_mute_update_response", reply
        scalar = app.block_mute_service.get_mute(*key)
        before = rules(bob)
        entry, = before["exceptions"]
        assert entry["muted_until_ms"] == until
        changed = {**entry, "sound_enabled": False, "inherit_sound": False}
        reply = bob.request(UPDATE, {"revision": before["revision"], "exceptions": [changed]})
        assert reply["type"] == "notification_rules_response", reply
        current = reply["payload"]
        assert current["revision"] == before["revision"] + 1
        assert current["exceptions"][0]["muted_until_ms"] == until
        assert current["exceptions"][0]["sound_enabled"] is False
        assert app.block_mute_service.get_mute(*key) == scalar
        assert app.state.conversation_preference_versions[key] == 1
        assert app.notification_rules.delivery_policy(
            key[0], app.state.conversations[PEER], now)[0] == (kind == "expired")
        invalid_until = until - 1 if kind == "expired" else until + 1
        before_state = deepcopy((app.state.account_settings, app.state.conversation_mutes,
                                 app.state.conversation_preference_versions))
        rejected = bob.request(UPDATE, {"revision": current["revision"],
                                       "exceptions": [{**changed, "muted_until_ms": invalid_until}]})
        assert rejected["type"] == "error" and rejected["payload"]["code"] == "invalid_input_payload", rejected
        assert deepcopy((app.state.account_settings, app.state.conversation_mutes,
                         app.state.conversation_preference_versions)) == before_state
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("No-op must not save")) as save:
            assert bob.request(UPDATE, {"revision": current["revision"], "exceptions": [changed]})["type"] == "notification_rules_response"
            save.assert_not_called()
        restored = ServerApplication(**storage)
        assert restored.notification_rules.get(key[0]) == current
        assert restored.block_mute_service.get_mute(*key) == scalar
        assert restored.state.conversation_preference_versions[key] == 1


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="effective-peer-mute-") as directory:
        for name, option, suffix in (("JSON", "state_file", "json"), ("SQLite", "db_file", "sqlite3")):
            check_storage({option: str(Path(directory) / f"state.{suffix}")})
            check_legacy_and_bounds({option: str(Path(directory) / f"legacy.{suffix}")})
            for kind in ("expired", "long"):
                check_existing_deadline_sound(
                    {option: str(Path(directory) / f"{kind}.{suffix}")}, kind)
            print(f"[ok] {name} real TCP inherited/explicit mute, two-API intent, expiry, private events, no-op, rollback and reload", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
