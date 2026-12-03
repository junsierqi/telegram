"""Exercise the repeatable weekly schedule over the real service."""
from __future__ import annotations

import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.services import business_hours as business_hours_module


def verify_catalog_readiness() -> None:
    business_hours_module._timezones.cache_clear()
    now = [datetime(2026, 1, 15, tzinfo=timezone.utc).timestamp()]
    try:
        with patch.object(business_hours_module, "available_timezones",
                          wraps=business_hours_module.available_timezones) as enumeration:
            app = ServerApplication(clock=lambda: now[0])
            assert enumeration.call_count == 1, "Cold timezone catalog was not prepared before serving"
            with patch.object(business_hours_module, "available_timezones",
                              side_effect=AssertionError("Zone-file enumeration occurred after readiness")):
                with local_server(app) as address, Peer(address) as alice:
                    alice.login("alice")
                    reply = alice.request(MessageType.BUSINESS_TIMEZONES_REQUEST, {})
                    assert reply["type"] == "business_timezones_response"
                    winter = {item["id"]: item["utc_offset"] for item in reply["payload"]["timezones"]}
                    assert winter["America/New_York"] == -5 * 3600 and winter["UTC"] == 0
                    now[0] = datetime(2026, 7, 15, tzinfo=timezone.utc).timestamp()
                    reply = alice.request(MessageType.BUSINESS_TIMEZONES_REQUEST, {})
                    summer = {item["id"]: item["utc_offset"] for item in reply["payload"]["timezones"]}
                    assert summer["America/New_York"] == -4 * 3600 and summer["UTC"] == 0
                # A second application reuses zone objects without freezing the
                # request's current instant or repeating filesystem enumeration.
                ServerApplication(clock=lambda: now[0])
            assert enumeration.call_count == 1
    finally:
        business_hours_module._timezones.cache_clear()
    print("[ok ] cold timezone I/O finishes before serving; first RPC and DST remain correct")


def verify(**storage):
    now = datetime(2026, 1, 15, tzinfo=timezone.utc).timestamp()
    app = ServerApplication(clock=lambda: now, **storage)
    app.state.account_features["u_alice"] = {"premium": True}
    get = MessageType.BUSINESS_HOURS_GET_REQUEST
    update = MessageType.BUSINESS_HOURS_UPDATE_REQUEST
    timezones = MessageType.BUSINESS_TIMEZONES_REQUEST
    peer_hours = MessageType.PEER_BUSINESS_HOURS_REQUEST
    alice_chat = {"conversation_id": "conv_alice_bob"}
    request = {
        "enabled": True, "timezone": "America/New_York", "revision": 0,
        "week": [{"start": 10020, "end": 10140}, {"start": 50, "end": 90}, {"start": 500, "end": 700}],
    }
    expected = [{"start": 0, "end": 90}, {"start": 500, "end": 700}, {"start": 10020, "end": 10080}]

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as second, Peer(endpoint) as bob:
        alice.login("alice")
        second.login("alice")
        bob.login("bob")
        assert alice.request(get, {})["payload"] == {
            "enabled": False, "timezone": "", "week": [], "revision": 0, "premium": True,
        }
        assert bob.request(peer_hours, alice_chat)["payload"] == {"available": False}
        winter = {zone["id"]: zone["utc_offset"] for zone in alice.request(timezones, {})["payload"]["timezones"]}
        assert winter["America/New_York"] == -5 * 3600 and winter["UTC"] == 0
        now = datetime(2026, 7, 15, tzinfo=timezone.utc).timestamp()
        summer = {zone["id"]: zone["utc_offset"] for zone in alice.request(timezones, {})["payload"]["timezones"]}
        assert summer["America/New_York"] == -4 * 3600
        assert bob.request(update, request)["payload"]["code"] == "conversation_permission_denied"
        assert alice.request(update, {**request, "timezone": "../New_York"})["payload"]["code"] == "invalid_input_payload"
        assert alice.request(update, {**request, "week": [{"start": 700, "end": 500}]})[
            "payload"]["code"] == "invalid_input_payload"
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("disk")):
            assert alice.request(update, request)["type"] == "error"
        assert alice.request(get, {})["payload"]["revision"] == 0
        saved = alice.request(update, request)["payload"]
        assert saved["revision"] == 1 and saved["week"] == expected and saved["enabled"]
        assert second.request(get, {})["payload"] == saved
        assert any(frame["type"] == "business_hours_changed" and frame["payload"] == saved for frame in second.pending)
        assert bob.request(get, {})["payload"]["week"] == []
        assert second.request(update, request)["payload"]["code"] == "business_hours_conflict"
        assert not any(frame["type"] == "business_hours_changed" for frame in bob.pending)
        assert alice.request(update, {**request, "revision": 1})["payload"] == saved
        now = datetime(2026, 7, 20, 14, tzinfo=timezone.utc).timestamp()
        assert bob.request(peer_hours, alice_chat)["payload"] == {
            "available": True, "timezone": "America/New_York", "week": expected, "open_now": True,
        }
        now += 2 * 3600
        assert not bob.request(peer_hours, alice_chat)["payload"]["open_now"]
        assert alice.request(MessageType.BLOCK_USER_REQUEST, {"target_user_id": "u_bob"})["type"] != "error"
        assert bob.request(peer_hours, alice_chat)["payload"]["code"] == "blocked_by_recipient"
        assert alice.request(MessageType.UNBLOCK_USER_REQUEST, {"target_user_id": "u_bob"})["type"] != "error"
        assert bob.request(peer_hours, alice_chat)["payload"]["available"]

    restored = ServerApplication(**storage)
    with local_server(restored) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(get, {})["payload"] == saved
        disabled = alice.request(update, {**request, "enabled": False, "revision": 1})["payload"]
        assert not disabled["enabled"] and disabled["week"] == expected and disabled["revision"] == 2
        with Peer(endpoint) as bob:
            bob.login("bob")
            assert bob.request(peer_hours, alice_chat)["payload"] == {"available": False}

    with local_server(ServerApplication(**storage)) as endpoint, Peer(endpoint) as alice:
        alice.login("alice")
        assert alice.request(get, {})["payload"] == disabled


if __name__ == "__main__":
    verify_catalog_readiness()
    with tempfile.TemporaryDirectory(prefix="telegram-business-hours-") as directory:
        verify(db_file=str(Path(directory) / "hours.sqlite"))
        print("[ok ] SQLite weekly schedule, time zones, DST, conflict, rollback and restart")
        verify(state_file=str(Path(directory) / "hours.json"))
        print("[ok ] JSON weekly schedule, time zones, DST, conflict, rollback and restart")
