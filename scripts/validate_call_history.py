"""Verify private call history, pagination, deletion and persistence over live TCP."""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def check_history(**storage):
    now = 100.0
    app = ServerApplication(clock=lambda: now, **storage)
    app.auth_service.register(username="call_stranger", password="call_stranger_pw",
                              display_name="Stranger", device_id="call-history-fixture")
    list_calls = MessageType.CALL_HISTORY_LIST_REQUEST
    delete_calls = MessageType.CALL_HISTORY_DELETE_REQUEST
    hangup = MessageType.CALL_END_REQUEST

    def invite(caller, callee, kind="audio"):
        reply = caller.request(MessageType.CALL_INVITE_REQUEST, {"callee_user_id": callee.actor, "kind": kind})
        assert reply["type"] == "call_state", reply["type"]
        return reply["payload"]["call_id"]

    def history(peer, **page):
        reply = peer.request(list_calls, page)
        assert reply["type"] == "call_history_response", reply["type"]
        return reply["payload"]

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, Peer(endpoint) as stranger:
        alice.login("alice")
        bob.login("bob")
        stranger.login("call_stranger")
        ended = invite(alice, bob, "video")
        now += 1
        assert bob.request(MessageType.CALL_ACCEPT_REQUEST, {"call_id": ended})["payload"]["state"] == "accepted"
        assert history(alice)["entries"] == []
        now += 4
        with patch.object(app.state, "save_runtime_state", side_effect=OSError("injected call history failure")):
            assert alice.request(hangup, {"call_id": ended})["payload"]["code"] == "unknown"
        assert history(alice)["entries"] == []
        assert alice.request(hangup, {"call_id": ended})["payload"]["state"] == "ended"
        own, = history(alice)["entries"]
        other, = history(bob)["entries"]
        assert own == {"call_id": ended, "peer_user_id": bob.actor, "peer_display_name": "Bob", "outgoing": True,
                       "kind": "video", "outcome": "ended", "started_at_ms": 100000,
                       "ended_at_ms": 105000, "duration_ms": 4000,
                       "conversation_id": "conv_alice_bob",
                       "message_id": app.state.call_history[ended].message_id,
                       "message_version": app.state.call_history[ended].message_version}
        assert own["message_id"] and other["message_id"] == own["message_id"]
        assert other["conversation_id"] == own["conversation_id"]
        assert other["peer_user_id"] == alice.actor and not other["outgoing"]
        assert history(stranger)["entries"] == []
        assert stranger.request(delete_calls, {"call_id": ended, "for_everyone": True})["payload"]["code"] == "unknown_call"

        now += 1
        declined = invite(bob, alice)
        assert alice.request(MessageType.CALL_DECLINE_REQUEST, {"call_id": declined})["payload"]["state"] == "declined"
        now += 1
        canceled = invite(alice, bob)
        assert alice.request(hangup, {"call_id": canceled})["payload"]["state"] == "canceled"
        page = history(alice, limit=2)
        assert [entry["outcome"] for entry in page["entries"]] == ["canceled", "declined"]
        older = history(alice, before=page["next_before"], limit=2)
        assert [entry["call_id"] for entry in older["entries"]] == [ended] and not older["next_before"]
        assert alice.request(list_calls, {"before": "invalid", "limit": 20})["type"] == "error"
        assert alice.request(list_calls, {"limit": True})["type"] == "error"

        with patch.object(app.state, "save_runtime_state", side_effect=OSError("injected deletion failure")):
            assert alice.request(delete_calls, {"call_id": canceled})["payload"]["code"] == "unknown"
        assert len(history(alice)["entries"]) == 3
        assert alice.request(delete_calls, {"call_id": canceled})["payload"]["removed_call_ids"] == [canceled]
        assert [entry["call_id"] for entry in history(alice)["entries"]] == [declined, ended]
        assert len(history(bob)["entries"]) == 3
        assert alice.request(delete_calls, {"call_id": declined, "for_everyone": True})["payload"]["removed_call_ids"] == [declined]
        assert [entry["call_id"] for entry in history(bob)["entries"]] == [canceled, ended]
        assert any(frame["type"] == "call_history_changed" and frame["payload"]["removed_call_ids"] == [declined]
                   for frame in bob.pending)
        assert not any(frame["type"] == "call_history_changed" for frame in stranger.pending)

    restored = ServerApplication(**storage)
    assert not restored.state.calls, "active call credentials survived a restart"
    with local_server(restored) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")
        assert [entry["call_id"] for entry in history(alice)["entries"]] == [ended]
        exported = restored.account_lifecycle_service.export(alice.actor)["call_history"]
        assert [entry["call_id"] for entry in exported] == [ended]
        assert set(bob.request(delete_calls, {"delete_all": True})["payload"]["removed_call_ids"]) == {canceled, ended}
        assert history(bob)["entries"] == []
        assert [entry["call_id"] for entry in history(alice)["entries"]] == [ended]
        restored.account_lifecycle_service.delete(alice.actor, password="alice_pw")
        assert not restored.state.call_history


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="telegram-call-history-") as directory:
        check_history(db_file=str(Path(directory) / "runtime.sqlite3"))
        print("[ok ] SQLite call history paging, per-user and shared deletion, rollback and restart")
        check_history(state_file=str(Path(directory) / "runtime.json"))
        print("[ok ] JSON call history paging, per-user and shared deletion, rollback and restart")
