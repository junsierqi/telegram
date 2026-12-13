"""Exercise private account status writes, expiry and recovery through TCP."""
from __future__ import annotations

import json
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
from pathlib import Path
from threading import Event
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage):
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    get, set_status = MessageType.EMOJI_STATUS_GET_REQUEST, MessageType.EMOJI_STATUS_SET_REQUEST
    peer_details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    peer = {"conversation_id": "conv_alice_bob"}
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as second_device:
        alice.login("alice")
        bob.login("bob")
        second = second_device.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "status-alice-device",
        })["payload"]
        second_device.credential, second_device.actor = second["session_id"], second["user_id"]
        request = {"text": "🌙", "duration_seconds": 900, "revision": 0}
        assert bob.request(set_status, request)["payload"]["code"] == "conversation_permission_denied"
        assert alice.request(set_status, {**request, "text": "plain text"})["payload"]["code"] == "invalid_input_payload"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("no storage")):
            assert alice.request(set_status, request)["type"] == "error"
        initial = alice.request(get, {})["payload"]
        assert not initial["text"] and initial["revision"] == 0
        assert not bob.request(peer_details, peer)["payload"]["emoji_status"]["text"]
        assert not any(frame["type"] == "peer_emoji_status_changed" for frame in bob.pending)
        result = alice.request(set_status, request)["payload"]
        assert result == {"text": "🌙", "expires_at_ms": (now + 900) * 1000, "premium": True, "revision": 1}
        assert second_device.request(get, {})["payload"] == result
        published = bob.request(peer_details, peer)["payload"]["emoji_status"]
        assert published == {"text": "🌙", "expires_at_ms": (now + 900) * 1000}
        event, = [frame for frame in bob.pending if frame["type"] == "peer_emoji_status_changed"]
        assert event["session_id"] == bob.credential and event["actor_user_id"] == alice.actor
        assert event["payload"] == {"user_id": alice.actor}
        assert alice.request(peer_details, peer)["payload"]["emoji_status"] == {"text": "", "expires_at_ms": 0}
        assert any(frame["type"] == "emoji_status_changed" and frame["payload"] == result for frame in second_device.pending)
        assert second_device.request(set_status, request)["payload"]["code"] == "emoji_status_conflict"

    now += 901
    restored = ServerApplication(clock=lambda: now, **storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        expired = alice.request(get, {})["payload"]
        assert expired == {"text": "", "expires_at_ms": 0, "premium": True, "revision": 1}
        assert bob.request(peer_details, peer)["payload"]["emoji_status"] == {"text": "", "expires_at_ms": 0}
        permanent = alice.request(set_status, {"text": "☕", "revision": 1})["payload"]
        assert permanent["text"] == "☕" and permanent["expires_at_ms"] == 0 and permanent["revision"] == 2
        assert bob.request(peer_details, peer)["payload"]["emoji_status"] == {"text": "☕", "expires_at_ms": 0}
        cleared = alice.request(set_status, {"text": "", "revision": 2})["payload"]
        assert not cleared["text"] and cleared["revision"] == 3
        assert bob.request(peer_details, peer)["payload"]["emoji_status"] == {"text": "", "expires_at_ms": 0}


def verify_snapshot(storage: dict[str, str], operation: str) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True, "last_story_title": "Preserved status preference"}
    get, set_status = MessageType.EMOJI_STATUS_GET_REQUEST, MessageType.EMOJI_STATUS_SET_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    peer = {"conversation_id": "conv_alice_bob"}
    staged, release, snapshot_started, snapshot_finished = Event(), Event(), Event(), Event()
    original_save = app.state.save_runtime_state
    marker = "Independent committed emoji status snapshot"

    def sign_in_second(device: Peer) -> None:
        response = device.request(MessageType.LOGIN_REQUEST, {
            "username": "alice", "password": "alice_pw", "device_id": "status-snapshot-observer",
        })
        assert response["type"] == "login_response"
        device.credential = response["payload"]["session_id"]
        device.actor = response["payload"]["user_id"]

    def status_events(device: Peer) -> list[dict]:
        events = [frame for frame in device.pending
                  if frame["type"] in ("emoji_status_changed", "peer_emoji_status_changed")]
        device.pending.clear()
        return events

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as observer:
        alice.login("alice")
        bob.login("bob")
        sign_in_second(observer)
        if operation != "set":
            assert alice.request(set_status, {
                "text": "🌙", "duration_seconds": 900, "revision": 0,
            })["type"] == "emoji_status_response"
        initial = observer.request(get, {})["payload"]
        public = bob.request(details, peer)["payload"]["emoji_status"]
        status_events(observer)
        status_events(bob)
        before = deepcopy(app.state.account_features[alice.actor])
        foreign_before = deepcopy(app.state.account_features.get(bob.actor))
        request = {"text": "" if operation == "clear" else "☕",
                   "duration_seconds": 0 if operation == "clear" else 3600,
                   "revision": initial["revision"]}

        def failed_save() -> None:
            assert app.state.account_features[alice.actor] != before, "The status write was not staged"
            staged.set()
            assert release.wait(5), "The failed status write was not released"
            raise OSError("Owned emoji status persistence failure")

        def snapshot() -> None:
            snapshot_started.set()
            try:
                with app.state.persistence_guard():
                    app.state.users[bob.actor].bio = marker
                    original_save()
            finally:
                snapshot_finished.set()

        with (
            ThreadPoolExecutor(1, thread_name_prefix="status-request") as writers,
            ThreadPoolExecutor(1, thread_name_prefix="status-snapshot") as snapshots,
            patch.object(app.state, "save_runtime_state", side_effect=failed_save),
        ):
            failing = writers.submit(alice.request, set_status, request)
            saved = None
            try:
                assert staged.wait(5), "The actual status API did not reach its staged save"
                saved = snapshots.submit(snapshot)
                assert snapshot_started.wait(5), "The independent status snapshot did not start"
                snapshot_early = snapshot_finished.wait(.2)
            finally:
                release.set()
                failed = failing.result(timeout=8)
                if saved is not None:
                    saved.result(timeout=8)
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"

        restored = ServerApplication(clock=lambda: now, **storage)
        live = deepcopy(app.state.account_features[alice.actor])
        durable = deepcopy(restored.state.account_features[alice.actor])
        print("[emoji snapshot] " + json.dumps({
            "operation": operation, "snapshot_early": snapshot_early,
            "before": before, "live": live, "durable": durable,
        }, sort_keys=True))
        assert live == before, "Failed status write changed the live account features"
        assert durable == before, "Failed emoji status survived independent durable snapshot"
        assert not snapshot_early, "Independent snapshot bypassed the pending status transaction"
        assert restored.state.users[bob.actor].bio == marker
        assert restored.state.account_features.get(bob.actor) == foreign_before
        assert restored.emoji_status.get(alice.actor, now * 1000) == initial
        assert restored.emoji_status.published(alice.actor, now * 1000) == public
        assert observer.request(get, {})["payload"] == initial
        assert bob.request(details, peer)["payload"]["emoji_status"] == public
        assert not status_events(observer) and not status_events(bob), "Failed status write sent a success push"

    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as observer:
        alice.login("alice")
        bob.login("bob")
        sign_in_second(observer)
        assert observer.request(get, {})["payload"] == initial
        assert bob.request(details, peer)["payload"]["emoji_status"] == public
        status_events(observer)
        status_events(bob)
        retried = alice.request(set_status, request)
        assert retried["type"] == "emoji_status_response", "The actual status retry failed"
        result = retried["payload"]
        expires = (now + request["duration_seconds"]) * 1000 if request["duration_seconds"] else 0
        assert result == {"text": request["text"], "expires_at_ms": expires,
                          "revision": initial["revision"] + 1, "premium": True}
        assert observer.request(get, {})["payload"] == result
        assert bob.request(details, peer)["payload"]["emoji_status"] == {
            "text": result["text"], "expires_at_ms": result["expires_at_ms"],
        }
        own_event, = status_events(observer)
        peer_event, = status_events(bob)
        assert own_event["type"] == "emoji_status_changed" and own_event["payload"] == result
        assert own_event["session_id"] == observer.credential and own_event["actor_user_id"] == alice.actor
        assert peer_event["type"] == "peer_emoji_status_changed" and peer_event["payload"] == {"user_id": alice.actor}
        assert peer_event["session_id"] == bob.credential and peer_event["actor_user_id"] == alice.actor
        assert alice.request(set_status, request)["payload"]["code"] == "emoji_status_conflict"
        assert observer.request(get, {})["payload"] == result
        assert bob.request(details, peer)["payload"]["emoji_status"]["text"] == result["text"]
        assert not status_events(observer) and not status_events(bob), "Conflicting status retry sent success"
        committed = deepcopy(restored.state.account_features[alice.actor])
        assert committed["premium"] is True and committed["last_story_title"] == before["last_story_title"]
        reloaded = ServerApplication(clock=lambda: now, **storage)
        assert reloaded.state.account_features[alice.actor] == committed
        assert reloaded.state.account_features.get(bob.actor) == foreign_before
        assert reloaded.state.users[bob.actor].bio == marker
    print(f"[ok ] {operation}: status snapshot rollback, durable retry and scoped owner/peer pushes")


def status_events(peer: Peer) -> list[dict]:
    events = [frame for frame in peer.pending
              if frame["type"] in ("emoji_status_changed", "peer_emoji_status_changed")]
    peer.pending.clear()
    return events


def login_status_observer(peer: Peer) -> None:
    response = peer.request(MessageType.LOGIN_REQUEST, {
        "username": "alice", "password": "alice_pw", "device_id": "legacy-status-observer",
    })
    assert response["type"] == "login_response"
    peer.credential = response["payload"]["session_id"]
    peer.actor = response["payload"]["user_id"]


def verify_status_notices(observer: Peer, bob: Peer, alice: Peer, expected: dict) -> None:
    assert observer.request(MessageType.EMOJI_STATUS_GET_REQUEST, {})["payload"] == expected
    public = bob.request(MessageType.PEER_PROFILE_DETAILS_REQUEST, {
        "conversation_id": "conv_alice_bob",
    })["payload"]["emoji_status"]
    assert public == {"text": expected["text"], "expires_at_ms": expected["expires_at_ms"]}
    own, = status_events(observer)
    peer, = status_events(bob)
    assert own["type"] == "emoji_status_changed" and own["payload"] == expected
    assert own["session_id"] == observer.credential and own["actor_user_id"] == alice.actor
    assert peer["type"] == "peer_emoji_status_changed"
    assert peer["payload"] == {"user_id": alice.actor}
    assert peer["session_id"] == bob.credential and peer["actor_user_id"] == alice.actor


def verify_legacy_api(storage: dict[str, str]) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {
        "premium": True, "gifts_available": 2, "last_story_title": "Preserved legacy preference",
    }
    app.state.account_features["u_bob"] = {"premium": False, "foreign_preference": "Preserved"}
    get = MessageType.EMOJI_STATUS_GET_REQUEST
    update = MessageType.EMOJI_STATUS_SET_REQUEST
    old_get = MessageType.ACCOUNT_FEATURES_GET_REQUEST
    old_update = MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST
    peer_details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as observer:
        alice.login("alice")
        bob.login("bob")
        login_status_observer(observer)
        foreign = deepcopy(app.state.account_features[bob.actor])
        denied = bob.request(old_update, {"emoji_status": "\U0001f319", "story_title": "Must not save"})
        print("[legacy permission] " + json.dumps({"type": denied["type"], "payload": denied["payload"]}))
        assert denied["type"] == "error" and denied["payload"]["code"] == "conversation_permission_denied"
        assert app.state.account_features[bob.actor] == foreign
        assert not bob.request(get, {})["payload"]["text"]
        observer.request(get, {})
        bob.request(peer_details, {"conversation_id": "conv_alice_bob"})
        status_events(observer)
        status_events(bob)

        saved = alice.request(old_update, {"emoji_status": "  \U0001f319  "})
        assert saved["type"] == "account_features_response"
        result = alice.request(get, {})["payload"]
        assert result == {"text": "\U0001f319", "expires_at_ms": 0, "premium": True, "revision": 1}
        assert saved["payload"]["emoji_status"] == result["text"]
        assert alice.request(old_get, {})["payload"]["emoji_status"] == result["text"]
        verify_status_notices(observer, bob, alice, result)

        assert alice.request(old_update, {"emoji_status": "\U0001f319"})["payload"] == saved["payload"]
        assert observer.request(get, {})["payload"] == result
        bob.request(peer_details, {"conversation_id": "conv_alice_bob"})
        assert not status_events(observer) and not status_events(bob), "Legacy no-op sent status notices"
        timed = alice.request(update, {"text": "\u2615", "duration_seconds": 900, "revision": 1})["payload"]
        assert timed["revision"] == 2 and timed["expires_at_ms"] == (now + 900) * 1000
        assert alice.request(old_get, {})["payload"]["emoji_status"] == "\u2615"
        verify_status_notices(observer, bob, alice, timed)

        now += 901
        expired = alice.request(get, {})["payload"]
        assert expired == {"text": "", "expires_at_ms": 0, "premium": True, "revision": 2}
        assert alice.request(old_get, {})["payload"]["emoji_status"] == ""
        stored = deepcopy(app.state.account_features[alice.actor]["emoji_status_v2"])
        metadata = alice.request(old_update, {
            "emoji_status": "   ", "story_title": "Legacy metadata", "story_text": "Kept status",
            "gift_title": "Fixture metadata", "gift_recipient_user_id": bob.actor,
        })["payload"]
        assert metadata["stories_count"] == 1 and metadata["gifts_available"] == 1
        assert metadata["last_story_title"] == "Legacy metadata" and metadata["emoji_status"] == ""
        assert app.state.account_features[alice.actor]["emoji_status_v2"] == stored
        assert observer.request(get, {})["payload"] == expired
        bob.request(peer_details, {"conversation_id": "conv_alice_bob"})
        assert not status_events(observer) and not status_events(bob)

        canonical_before = deepcopy(app.state.account_features)
        for text in ("plain status", "\U0001f319" * 17, None, False, 42, [], {}):
            invalid = alice.request(old_update, {
                "emoji_status": text, "story_title": "Must not save", "gift_title": "Must not consume",
            })
            assert invalid["type"] == "error" and invalid["payload"]["code"] == "invalid_input_payload"
            assert app.state.account_features == canonical_before
        forged = alice.request(old_update, {"emoji_status": "\U0001f525"}, actor=bob.actor)
        assert forged["type"] == "error" and app.state.account_features == canonical_before
        observer.request(get, {})
        bob.request(peer_details, {"conversation_id": "conv_alice_bob"})
        assert not status_events(observer) and not status_events(bob)

        assert alice.request(old_update, {"emoji_status": "\U0001f525"})["payload"]["emoji_status"] == "\U0001f525"
        permanent = alice.request(get, {})["payload"]
        assert permanent == {"text": "\U0001f525", "expires_at_ms": 0, "premium": True, "revision": 3}
        verify_status_notices(observer, bob, alice, permanent)
        cleared = alice.request(update, {"text": "", "revision": 3})["payload"]
        assert not cleared["text"] and cleared["revision"] == 4
        assert app.state.account_features[alice.actor]["emoji_status"] == "\U0001f525"
        assert alice.request(old_get, {})["payload"]["emoji_status"] == ""
        verify_status_notices(observer, bob, alice, cleared)
        assert alice.request(old_update, {"emoji_status": "\u2615"})["payload"]["emoji_status"] == "\u2615"
        final = alice.request(get, {})["payload"]
        assert final == {"text": "\u2615", "expires_at_ms": 0, "premium": True, "revision": 5}
        verify_status_notices(observer, bob, alice, final)
        committed = deepcopy(app.state.account_features)

    restored = ServerApplication(clock=lambda: now, **storage)
    assert restored.state.account_features == committed
    assert restored.state.account_features[bob.actor] == foreign
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(get, {})["payload"] == final
        response = alice.request(old_get, {})["payload"]
        assert response["emoji_status"] == final["text"] and response["stories_count"] == 1
    print("[ok ] legacy/new authority, permission, wire fields, empty/no-op, expiry/clear, reload and scoped notices")


def verify_legacy_fallback(storage: dict[str, str], raw: str) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True, "emoji_status": raw, "other": "Preserved"}
    get = MessageType.EMOJI_STATUS_GET_REQUEST
    old_get = MessageType.ACCOUNT_FEATURES_GET_REQUEST
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        expected = raw if raw == "\U0001f319" else ""
        initial = alice.request(get, {})["payload"]
        assert initial["text"] == expected and initial["revision"] == 0
        assert alice.request(old_get, {})["payload"]["emoji_status"] == expected
        cleared = alice.request(MessageType.EMOJI_STATUS_SET_REQUEST, {"text": "", "revision": 0})["payload"]
        assert not cleared["text"] and cleared["revision"] == (1 if expected else 0)
        assert alice.request(old_get, {})["payload"]["emoji_status"] == ""
        assert app.state.account_features[alice.actor]["emoji_status"] == raw
        assert app.state.account_features[alice.actor]["other"] == "Preserved"
        committed = deepcopy(app.state.account_features)
    restored = ServerApplication(clock=lambda: now, **storage)
    assert restored.state.account_features == committed
    assert restored.emoji_status.get("u_alice", now * 1000) == cleared
    assert restored._account_features_payload("u_alice").emoji_status == ""
    print("[ok ] valid/invalid historical legacy fallback and canonical clear without destructive migration")


def verify_legacy_atomic(storage: dict[str, str]) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True, "gifts_available": 2, "other": "Preserved"}
    app.state.account_features["u_bob"] = {"premium": False, "foreign": "Preserved"}
    get = MessageType.EMOJI_STATUS_GET_REQUEST
    old_get = MessageType.ACCOUNT_FEATURES_GET_REQUEST
    old_update = MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST
    details = MessageType.PEER_PROFILE_DETAILS_REQUEST
    peer = {"conversation_id": "conv_alice_bob"}
    marker = "Legacy mixed atomic snapshot"
    request = {"emoji_status": "\u2615", "story_title": marker, "story_text": "One transaction",
               "gift_title": "Fixture metadata", "gift_recipient_user_id": "u_bob"}
    staged, release, snapshot_started, snapshot_finished, reader_started = (Event() for _ in range(5))
    original_save = app.state.save_runtime_state
    business_saves: list[dict] = []
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as observer:
        alice.login("alice")
        bob.login("bob")
        login_status_observer(observer)
        initial = alice.request(MessageType.EMOJI_STATUS_SET_REQUEST, {
            "text": "\U0001f319", "duration_seconds": 900, "revision": 0,
        })["payload"]
        observer.request(get, {})
        bob.request(details, peer)
        status_events(observer)
        status_events(bob)
        original_projection = observer.request(old_get, {})["payload"]
        before = deepcopy(app.state.account_features[alice.actor])
        foreign = deepcopy(app.state.account_features[bob.actor])

        def failed_save() -> None:
            features = app.state.account_features[alice.actor]
            if (features.get("last_story_title") == marker
                    or features.get("emoji_status_v2", {}).get("text") == "\u2615"):
                business_saves.append(deepcopy(features))
            if features.get("last_story_title") == marker:
                staged.set()
                assert release.wait(5), "Mixed legacy save was not released"
                raise OSError("Owned mixed legacy persistence failure")
            original_save()

        def snapshot() -> None:
            snapshot_started.set()
            with app.state.persistence_guard():
                app.state.users[bob.actor].bio = marker
                original_save()
            snapshot_finished.set()

        def read_projection() -> dict:
            reader_started.set()
            return observer.request(old_get, {})

        with ThreadPoolExecutor(3) as pool, patch.object(app.state, "save_runtime_state", side_effect=failed_save):
            writing = pool.submit(alice.request, old_update, request)
            reading = saved = None
            try:
                assert staged.wait(5), "Mixed legacy API did not reach its staged save"
                reading = pool.submit(read_projection)
                saved = pool.submit(snapshot)
                assert reader_started.wait(5) and snapshot_started.wait(5)
                snapshot_early = snapshot_finished.wait(.2)
                reader_early = reading.done()
            finally:
                release.set()
                failed = writing.result(timeout=8)
                projection = reading.result(timeout=8) if reading else None
                if saved:
                    saved.result(timeout=8)
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown"
        assert len(business_saves) == 1, "Legacy mixed update committed status separately"
        assert not snapshot_early and not reader_early
        assert projection and projection["payload"] == original_projection
        assert app.state.account_features[alice.actor] == before
        assert app.state.account_features[bob.actor] == foreign
        assert observer.request(get, {})["payload"] == initial
        bob.request(details, peer)
        assert not status_events(observer) and not status_events(bob)

    restored = ServerApplication(clock=lambda: now, **storage)
    assert restored.state.account_features["u_alice"] == before
    assert restored.state.account_features["u_bob"] == foreign
    assert restored.state.users["u_bob"].bio == marker
    assert restored.emoji_status.get("u_alice", now * 1000) == initial
    committed_save = restored.state.save_runtime_state
    retry_saves: list[dict] = []

    def count_save() -> None:
        if restored.state.account_features["u_alice"].get("last_story_title") == marker:
            retry_saves.append(deepcopy(restored.state.account_features["u_alice"]))
        committed_save()

    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as observer:
        alice.login("alice")
        bob.login("bob")
        login_status_observer(observer)
        observer.request(get, {})
        bob.request(details, peer)
        status_events(observer)
        status_events(bob)
        with patch.object(restored.state, "save_runtime_state", side_effect=count_save):
            retried = alice.request(old_update, request)
        assert retried["type"] == "account_features_response" and len(retry_saves) == 1
        assert retried["payload"]["stories_count"] == 1 and retried["payload"]["gifts_available"] == 1
        result = alice.request(get, {})["payload"]
        assert result == {"text": "\u2615", "expires_at_ms": 0, "premium": True, "revision": 2}
        assert retried["payload"]["emoji_status"] == result["text"]
        verify_status_notices(observer, bob, alice, result)
        committed = deepcopy(restored.state.account_features)
    reloaded = ServerApplication(clock=lambda: now, **storage)
    assert reloaded.state.account_features == committed
    assert reloaded.state.account_features["u_bob"] == foreign
    assert reloaded.state.users["u_bob"].bio == marker
    print("[ok ] legacy single mixed save, blocked reader/snapshot, exact rollback/reload and atomic retry notices")


def verify_duration_contract(storage: dict[str, str]) -> None:
    now = 1_800_000_000
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    get = MessageType.EMOJI_STATUS_GET_REQUEST
    set_status = MessageType.EMOJI_STATUS_SET_REQUEST
    durations = (900, 1800, 3600, 7200, 10800, 14400, 28800, 43200,
                 86400, 172800, 259200, 604800, 1209600, 2678400, 5356800, 8035200)
    with local_server(app) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        for revision, seconds in enumerate(durations):
            response = alice.request(set_status, {
                "text": "\U0001f319", "duration_seconds": seconds, "revision": revision,
            })
            assert response["type"] == "emoji_status_response"
            assert response["payload"] == {
                "text": "\U0001f319", "expires_at_ms": (now + seconds) * 1000,
                "premium": True, "revision": revision + 1,
            }
            restored = ServerApplication(clock=lambda: now, **storage)
            assert restored.emoji_status.get(alice.actor, now * 1000) == response["payload"]
        committed = deepcopy(app.state.account_features)
        canonical = alice.request(get, {})["payload"]
        for seconds in (-1, True, 1.5, "7200", 8035201):
            invalid = alice.request(set_status, {
                "text": "\U0001f319", "duration_seconds": seconds, "revision": 16,
            })
            assert invalid["type"] == "error"
            assert invalid["payload"]["code"] == "invalid_input_payload"
            assert alice.request(get, {})["payload"] == canonical
            assert app.state.account_features == committed
            restored = ServerApplication(clock=lambda: now, **storage)
            assert restored.state.account_features == committed
        assert alice.request(set_status, {
            "text": "", "duration_seconds": 7200, "revision": 16,
        })["payload"]["code"] == "invalid_input_payload"
        assert app.state.account_features == committed
        restored = ServerApplication(clock=lambda: now, **storage)
        assert restored.state.account_features == committed
        assert alice.request(get, {})["payload"] == canonical
    print("[ok ] all16 source durations, exact expiry/reload and atomic invalid duration refusal")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-emoji-status-") as directory:
        verify(db_file=str(Path(directory) / "status.sqlite"))
        print("[ok ] SQLite entitlement, validation, device updates, rollback, expiry and clearing")
        verify(state_file=str(Path(directory) / "status.json"))
        print("[ok ] JSON entitlement, validation, device updates, rollback, expiry and clearing")
        for operation in ("set", "replace", "clear"):
            verify_snapshot({"db_file": str(Path(directory) / f"{operation}.sqlite")}, operation)
            verify_snapshot({"state_file": str(Path(directory) / f"{operation}.json")}, operation)
        verify_duration_contract({"db_file": str(Path(directory) / "durations.sqlite")})
        verify_duration_contract({"state_file": str(Path(directory) / "durations.json")})
        verify_legacy_api({"db_file": str(Path(directory) / "legacy.sqlite")})
        verify_legacy_api({"state_file": str(Path(directory) / "legacy.json")})
        verify_legacy_atomic({"db_file": str(Path(directory) / "legacy-atomic.sqlite")})
        verify_legacy_atomic({"state_file": str(Path(directory) / "legacy-atomic.json")})
        for kind, raw in (("valid", "\U0001f319"), ("invalid", "plain status")):
            verify_legacy_fallback({"db_file": str(Path(directory) / f"fallback-{kind}.sqlite")}, raw)
            verify_legacy_fallback({"state_file": str(Path(directory) / f"fallback-{kind}.json")}, raw)
