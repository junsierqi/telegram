"""Exercise automatic mute inside actual message and membership transactions."""

from __future__ import annotations

import sys
import tempfile
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from pathlib import Path
from threading import Event
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_channel_service import snapshot
from scripts.validate_connection_resume import Peer, local_server
from scripts.validate_direct_conversations import open_chat
from scripts.validate_notification_tones import upload
from server.server.app import ServerApplication
from server.server.protocol import MessageType as T
from server.server.state import ConversationMuteEntry


def rules(peer: Peer) -> dict:
    reply = peer.request(T.NOTIFICATION_RULES_GET_REQUEST, {})
    assert reply["type"] == "notification_rules_response", reply
    return reply["payload"]


def events(peer: Peer, kind: str) -> list[dict]:
    peer.request(T.SESSION_INFO_REQUEST, {})
    found = [frame["payload"] for frame in peer.pending if frame["type"] == kind]
    peer.pending.clear()
    return found


def change(peer: Peer, **values) -> dict:
    reply = peer.request(T.NOTIFICATION_RULES_UPDATE_REQUEST, values)
    assert reply["type"] == "notification_rules_response", reply
    return reply["payload"]


def send(peer: Peer, conversation_id: str, text: str) -> dict:
    return peer.request(T.MESSAGE_SEND, {"conversation_id": conversation_id, "text": text})


def check(storage: dict[str, str]) -> None:
    app = ServerApplication(**storage)
    for name in ("automatic_stranger", "automatic_legacy", "automatic_paused"):
        app.auth_service.register(username=name, password=name + "_pw", display_name=name,
                                  device_id="owned-auto-registration-" + name)
    with (
        local_server(app) as endpoint,
        Peer(endpoint) as owner,
        Peer(endpoint) as companion,
        Peer(endpoint) as outsider,
        Peer(endpoint) as stranger,
        Peer(endpoint) as legacy,
        Peer(endpoint) as paused,
    ):
        owner.login("bob")
        signed = companion.request(T.LOGIN_REQUEST, {
            "username": "bob", "password": "bob_pw", "device_id": "owned-automatic-companion",
        })
        assert signed["type"] == "login_response", signed
        companion.credential = signed["payload"]["session_id"]
        companion.actor = signed["payload"]["user_id"]
        outsider.login("alice")
        stranger.login("automatic_stranger")
        legacy.login("automatic_legacy")
        paused.login("automatic_paused")
        policy = owner.request(T.ARCHIVE_SETTINGS_UPDATE_REQUEST, {
            "expected_revision": 0, "unarchive_policy": "any_unmuted", "archive_and_mute": True,
        })
        assert policy["type"] == "archive_settings_response", policy
        direct = open_chat(stranger, owner.actor)["conversation_id"]
        disabled = change(owner, revision=rules(owner)["revision"], category="private", enabled=False)
        unmuted = owner.request(T.CONVERSATION_MUTE_UPDATE_REQUEST, {
            "conversation_id": direct, "muted_until_ms": 0,
        })
        assert unmuted["type"] == "conversation_mute_update_response", unmuted
        current = rules(owner)
        entry = next(item for item in current["exceptions"] if item["conversation_id"] == direct)
        tone = upload(owner, (ROOT / "scripts/fixtures/notification-tone-short.mp3").read_bytes())["tone"]["tone_id"]
        before = change(owner, revision=current["revision"], exceptions=[{
            **entry, "sound_enabled": True, "inherit_sound": False,
            "preview_enabled": False, "tone_id": tone,
        }])
        entry = next(item for item in before["exceptions"] if item["conversation_id"] == direct)
        assert disabled["revision"] < before["revision"] and entry["muted_until_ms"] == 0
        for peer in (owner, companion, outsider):
            events(peer, "notification_rules_changed")
        previous = snapshot(owner, direct)
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned automatic save refusal")):
            failed = send(stranger, direct, "Owned refused first message")
        assert failed["type"] == "error" and failed["payload"]["code"] == "unknown", failed
        assert rules(owner) == before and snapshot(owner, direct) == previous
        assert not events(owner, "notification_rules_changed")
        assert not events(companion, "notification_rules_changed")
        assert ServerApplication(**storage).notification_rules.get(owner.actor) == before
        assert send(stranger, direct, "Owned automatic first message")["type"] == "message_deliver"
        after = rules(owner)
        changed = next(item for item in after["exceptions"] if item["conversation_id"] == direct)
        assert after["revision"] == before["revision"] + 1
        assert changed == {**entry, "muted_until_ms": -1}
        assert events(owner, "notification_rules_changed") == [after]
        assert events(companion, "notification_rules_changed") == [after]
        assert not events(outsider, "notification_rules_changed")
        automatic = snapshot(owner, direct)
        assert automatic["archived"] and automatic["muted_until_ms"] == -1
        assert automatic["preferences_state"]["version"] == previous["preferences_state"]["version"] + 1
        stale = owner.request(T.NOTIFICATION_RULES_UPDATE_REQUEST, {
            "revision": before["revision"], "exceptions": [{**entry, "sound_enabled": False, "tone_id": ""}],
        })
        assert stale["type"] == "error" and stale["payload"]["code"] == "notification_rules_conflict", stale
        assert rules(owner) == after and app.block_mute_service.get_mute(owner.actor, direct) == -1
        fresh = change(owner, revision=after["revision"], exceptions=[{**changed, "sound_enabled": False, "tone_id": ""}])
        fresh_entry = next(item for item in fresh["exceptions"] if item["conversation_id"] == direct)
        expected_fresh = {key: value for key, value in changed.items() if key != "tone_id"}
        expected_fresh["sound_enabled"] = False
        assert fresh_entry == expected_fresh
        assert snapshot(owner, direct)["preferences_state"] == automatic["preferences_state"]
        events(companion, "notification_rules_changed")
        saved = app.state.save_runtime_state
        with patch.object(app.state, "save_runtime_state", wraps=saved) as save:
            assert send(stranger, direct, "Owned repeated message")["type"] == "message_deliver"
        assert save.call_count == 1 and rules(owner) == fresh
        assert not events(companion, "notification_rules_changed")

        for kind in ("group", "channel"):
            previous_rules = rules(owner)
            created = stranger.request(T.CONVERSATION_CREATE, {
                "title": "Owned automatic " + kind, "peer_kind": kind,
                "participant_user_ids": [owner.actor] if kind == "group" else [],
            })
            assert created["type"] == "conversation_updated", created
            conversation_id = created["payload"]["conversation_id"]
            if kind == "channel":
                added = stranger.request(T.CONVERSATION_ADD_PARTICIPANT, {
                    "conversation_id": conversation_id, "user_id": owner.actor,
                })
                assert added["type"] == "conversation_updated", added
            invited = rules(owner)
            assert invited["revision"] == previous_rules["revision"] + 1
            assert events(companion, "notification_rules_changed") == [invited]
            row = next(item for item in invited["exceptions"] if item["conversation_id"] == conversation_id)
            assert row["muted_until_ms"] == -1 and row["category"] == ("groups" if kind == "group" else "channels")
            assert snapshot(owner, conversation_id)["archived"]

        contact = owner.request(T.CONTACT_ADD, {"target_user_id": outsider.actor})
        assert contact["type"] != "error", contact
        contact_rules = rules(owner)
        known = outsider.request(T.CONVERSATION_CREATE, {
            "title": "Owned known contact invitation", "participant_user_ids": [owner.actor],
        })
        assert known["type"] == "conversation_updated", known
        assert not snapshot(owner, known["payload"]["conversation_id"])["archived"]
        assert rules(owner) == contact_rules and not events(companion, "notification_rules_changed")

        bounded = stranger.request(T.CONVERSATION_CREATE, {"title": "Owned bounded invitation", "peer_kind": "channel"})
        bounded_id = bounded["payload"]["conversation_id"]
        accounts_before = deepcopy(app.state.account_settings)
        preferences_before = dict(app.state.conversation_preference_versions)
        with patch.dict(app.state.account_settings[owner.actor]["notification_rules"], {"revision": 2_147_483_647}):
            with patch.object(app.state, "save_runtime_state", wraps=saved) as save:
                refused = stranger.request(T.CONVERSATION_ADD_PARTICIPANT, {
                    "conversation_id": bounded_id, "user_id": owner.actor,
                })
            assert refused["type"] == "error" and refused["payload"]["code"] == "unknown", refused
            save.assert_not_called()
        assert app.state.account_settings == accounts_before
        assert app.state.conversation_preference_versions == preferences_before
        assert owner.actor not in app.state.conversations[bounded_id].participant_user_ids
        assert not events(companion, "notification_rules_changed")

        with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned invitation save refusal")):
            refused = stranger.request(T.CONVERSATION_ADD_PARTICIPANT, {
                "conversation_id": bounded_id, "user_id": owner.actor,
            })
        assert refused["type"] == "error" and refused["payload"]["code"] == "unknown", refused
        assert app.state.account_settings == accounts_before
        assert app.state.conversation_preference_versions == preferences_before
        assert owner.actor not in app.state.conversations[bounded_id].participant_user_ids
        assert not events(companion, "notification_rules_changed")
        retry = stranger.request(T.CONVERSATION_ADD_PARTICIPANT, {
            "conversation_id": bounded_id, "user_id": owner.actor,
        })
        assert retry["type"] == "conversation_updated", retry
        retried_rules = rules(owner)
        assert retried_rules["revision"] == contact_rules["revision"] + 1
        assert events(companion, "notification_rules_changed") == [retried_rules]

        legacy_id = open_chat(legacy, owner.actor)["conversation_id"]
        app.state.conversation_mutes[(owner.actor, legacy_id)] = ConversationMuteEntry(owner.actor, legacy_id, -2)
        app.state.save_runtime_state()
        legacy_rules = rules(owner)
        assert send(legacy, legacy_id, "Owned legacy automatic message")["type"] == "message_deliver"
        assert app.block_mute_service.get_mute(owner.actor, legacy_id) == -2
        assert rules(owner) == legacy_rules and not events(companion, "notification_rules_changed")

        paused_id = open_chat(paused, owner.actor)["conversation_id"]
        for refuse in (True, False):
            baseline = rules(owner)
            entered, release, reader_entered = Event(), Event(), Event()
            original_get = app.notification_rules.get

            def held_save(
                entered: Event = entered, release: Event = release, refuse: bool = refuse,
            ) -> None:
                entered.set()
                assert release.wait(5), "Owned save barrier was not released"
                if refuse:
                    raise OSError("Owned staged save refusal")
                saved()

            def observe_get(
                viewer: str, reader_entered: Event = reader_entered,
                get_rules: Callable[[str], dict] = original_get,
            ) -> dict:
                reader_entered.set()
                return get_rules(viewer)

            with (
                ThreadPoolExecutor(max_workers=2) as workers,
                patch.object(app.state, "save_runtime_state", side_effect=held_save),
            ):
                writing = workers.submit(send, paused, paused_id, "Owned staged policy message")
                try:
                    assert entered.wait(5)
                    reading = workers.submit(observe_get, owner.actor)
                    assert reader_entered.wait(5)
                    acquired = app.state.account_settings_lock.acquire(blocking=False)
                    if acquired:
                        app.state.account_settings_lock.release()
                    assert not acquired and not reading.done(), "Actual policy lock allowed an uncommitted rule read"
                    release.set()
                    response = writing.result(timeout=5)
                    committed = reading.result(timeout=5)
                finally:
                    release.set()
            assert committed == rules(owner)
            observed = events(companion, "notification_rules_changed")
            if refuse:
                assert response["type"] == "error" and response["payload"]["code"] == "unknown"
                assert committed == baseline and not observed
                assert not snapshot(owner, paused_id)["messages"]
                assert ServerApplication(**storage).notification_rules.get(owner.actor) == baseline
            else:
                assert response["type"] == "message_deliver"
                assert committed["revision"] == baseline["revision"] + 1
                assert observed == [committed]

        failure_id = open_chat(stranger, outsider.actor)["conversation_id"]
        enabled = outsider.request(T.ARCHIVE_SETTINGS_UPDATE_REQUEST, {
            "expected_revision": 0, "unarchive_policy": "any_unmuted", "archive_and_mute": True,
        })
        assert enabled["type"] == "archive_settings_response", enabled
        with (
            patch.object(app.archive_service, "_on_notification_rules_changed", side_effect=RuntimeError("owned publication failure")),
            patch("server.server.services.archive.logger.exception") as logged,
        ):
            assert send(stranger, failure_id, "Owned committed publication failure")["type"] == "message_deliver"
        logged.assert_called_once()
        assert snapshot(outsider, failure_id)["archived"]
        assert app.block_mute_service.get_mute(outsider.actor, failure_id) == -1
        final_owner = rules(owner)
        final_outsider = rules(outsider)
    restored = ServerApplication(**storage)
    assert restored.notification_rules.get(owner.actor) == final_owner
    assert restored.notification_rules.get(outsider.actor) == final_outsider
    assert restored.block_mute_service.get_mute(owner.actor, direct) == -1
    assert restored.block_mute_service.get_mute(owner.actor, legacy_id) == -2
    assert any(item["text"] == "Owned committed publication failure"
               for item in restored.state.conversations[failure_id].messages)
    assert not any(item["text"] == "Owned refused first message"
                   for item in restored.state.conversations[direct].messages)


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="owned-automatic-notification-mute-") as temporary:
        for kind in ("json", "sqlite"):
            folder = Path(temporary) / kind
            folder.mkdir()
            storage = {"state_file" if kind == "json" else "db_file": str(folder / "state")}
            check({**storage, "attachment_dir": str(folder / "blobs")})
            print(f"[ok] {kind} actual automatic mute revision/private events/stale conflict, "
                  "message/invitation rollback, sound/tone, no-op/legacy/bounds, "
                  "policy-reader exclusion, committed callback failure and reload")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
