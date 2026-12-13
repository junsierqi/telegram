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
