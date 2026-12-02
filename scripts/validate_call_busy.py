"""Verify busy decline signaling, permissions and durable legacy history."""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.protocol import MessageType
from server.server.state import InMemoryState


def verify(**storage) -> None:
    app = ServerApplication(**storage)
    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob:
        alice.login("alice")
        bob.login("bob")

        def ring():
            response = alice.request(MessageType.CALL_INVITE_REQUEST, {
                "callee_user_id": bob.actor, "kind": "audio",
            })
            assert response["type"] == "call_state", response
            return response["payload"]["call_id"]

        call_id = ring()
        denied = alice.request(MessageType.CALL_DECLINE_REQUEST, {"call_id": call_id, "reason": "busy"})
        assert denied["type"] == "error" and denied["payload"]["code"] == "call_participant_denied", denied
        invalid = bob.request(MessageType.CALL_DECLINE_REQUEST, {"call_id": call_id, "reason": "invalid"})
        assert invalid["type"] == "error" and invalid["payload"]["code"] == "invalid_input_payload", invalid
        original_save = InMemoryState.save_runtime_state

        def fail_result(state):
            if call_id in state.call_history:
                raise OSError("owned busy result storage failure")
            return original_save(state)

        with patch.object(InMemoryState, "save_runtime_state", fail_result):
            failed = bob.request(MessageType.CALL_DECLINE_REQUEST, {"call_id": call_id, "reason": "busy"})
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown", failed
        assert app.state.calls[call_id].state == "ringing" and call_id not in app.state.call_history
        alice.request(MessageType.CALL_HISTORY_LIST_REQUEST, {})
        assert not any(event["type"] == "call_state" and event["payload"]["state"] == "declined"
                       for event in alice.pending)
        result = bob.request(MessageType.CALL_DECLINE_REQUEST, {"call_id": call_id, "reason": "busy"})
        assert result["type"] == "call_state" and result["payload"]["state"] == "declined", result
        assert result["payload"]["detail"] == "busy_by_callee"
        alice.request(MessageType.CALL_HISTORY_LIST_REQUEST, {})
        assert any(event["type"] == "call_state" and event["payload"]["call_id"] == call_id
                   and event["payload"]["detail"] == "busy_by_callee" for event in alice.pending)

        legacy_id = ring()
        legacy = bob.request(MessageType.CALL_DECLINE_REQUEST, {"call_id": legacy_id})
        assert legacy["type"] == "call_state" and legacy["payload"]["detail"] == "declined_by_callee", legacy
        active_id = ring()
        accepted = bob.request(MessageType.CALL_ACCEPT_REQUEST, {"call_id": active_id})
        assert accepted["type"] == "call_state", accepted
        denied = bob.request(MessageType.CALL_DECLINE_REQUEST, {"call_id": active_id, "reason": "busy"})
        assert denied["type"] == "error" and denied["payload"]["code"] == "call_not_ringing", denied
        assert app.state.calls[active_id].state == "accepted"
        ended = alice.request(MessageType.CALL_END_REQUEST, {"call_id": active_id})
        assert ended["type"] == "call_state", ended
    restored = ServerApplication(**storage)
    assert restored.state.call_history[call_id].outcome == "declined"
    assert restored.state.call_history[legacy_id].outcome == "declined"
    assert restored.state.call_history[active_id].outcome == "ended"
    print("[ok] busy decline permissions, signaling, storage rollback and compatible durable history")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY"))
    args = parser.parse_args()
    with TemporaryDirectory(prefix="call-busy-") as directory:
        verify(state_file=str(Path(directory) / "state.json"))
        verify(db_file=str(Path(directory) / "state.sqlite"))
        if args.binary:
            app = ServerApplication(db_file=str(Path(directory) / "core.sqlite"))
            with local_server(app) as endpoint:
                subprocess.run([str(args.binary.resolve()), "--call-busy", str(endpoint[1])],
                               check=True, timeout=60)
