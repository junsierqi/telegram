"""Verify bounded, session-personalized incoming phone-call recovery over TCP."""
from __future__ import annotations

from contextlib import ExitStack
import threading
import argparse
import json
import os
from pathlib import Path
import sys
import subprocess
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from scripts.call_transport_fixture import drop_first_call_reply
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.app import ServerApplication
from server.server.protocol import MessageType


def verify(**storage) -> None:
    app = ServerApplication(**storage)
    app.auth_service.register(
        username="incoming_guest", password="incoming_guest_pw",
        display_name="Incoming Guest", device_id="incoming-guest-bootstrap",
    )
    with ExitStack() as cleanup:
        cleanup.enter_context(patch("server.server.control_plane.ThreadedControlPlaneServer.service_actions", lambda _: None))
        endpoint = cleanup.enter_context(local_server(app))
        alice, bob, mirror, other, outsider, caller_mirror = [
            cleanup.enter_context(Peer(endpoint)) for _ in range(6)
        ]
        alice.login("alice")
        bob.login("bob")
        outsider.login("incoming_guest")

        def login(peer, user, device):
            response = peer.request(MessageType.LOGIN_REQUEST, {
                "username": user, "password": user + "_pw", "device_id": device,
            })
            assert response["type"] == "login_response", "Owned incoming fixture login failed"
            peer.credential = response["payload"]["session_id"]
            peer.actor = response["payload"]["user_id"]

        login(mirror, "bob", "connection-fixture-bob")
        login(other, "bob", "incoming-other-device")
        login(caller_mirror, "alice", "connection-fixture-alice")

        def action(peer, operation, call_id):
            return peer.request(MessageType(f"call_{operation}_request"), {"call_id": call_id})

        def pending(peer, **extra):
            response = peer.request(MessageType.CALL_PENDING_REQUEST, extra)
            assert response["type"] == "call_pending", response
            return response["payload"]

        def ring(request_id=""):
            response = alice.request(MessageType.CALL_INVITE_REQUEST, {
                "callee_user_id": bob.actor, "callee_device_id": "connection-fixture-bob", "kind": "audio",
                "request_id": request_id,
            })
            assert response["type"] == "call_state", response
            assert response["payload"]["owned_here"]
            return response["payload"]["call_id"]

        call_id = ring("first-intent")
        assert ring("first-intent") == call_id
        incoming, = pending(bob)["calls"]
        assert incoming["call_id"] == call_id and incoming["state"] == "ringing"
        assert incoming["caller_display_name"] == "Alice" and incoming["callee_display_name"] == "Bob"
        assert not incoming["owned_here"]
        assert not incoming["request_id"]
        request = alice.request(MessageType.CALL_REQUEST_GET_REQUEST, {"request_id": "first-intent"})
        assert request["type"] == "call_state" and request["payload"]["call_id"] == call_id
        assert request["payload"]["request_id"] == "first-intent"
        denied_request = caller_mirror.request(MessageType.CALL_REQUEST_GET_REQUEST, {"request_id": "first-intent"})
        assert denied_request["type"] == "error" and denied_request["payload"]["code"] == "unknown_call"
        conflict = alice.request(MessageType.CALL_INVITE_REQUEST, {
            "callee_user_id": bob.actor, "callee_device_id": "connection-fixture-bob", "kind": "video",
            "request_id": "first-intent",
        })
        assert conflict["type"] == "error" and conflict["payload"]["code"] == "invalid_input_payload"
        notifications = [event for event in bob.pending if event["type"] == "call_state"
                         and event["payload"]["call_id"] == call_id and event["payload"]["state"] == "ringing"]
        assert len(notifications) == 1, "Replaying a creation request notified the callee again"
        assert pending(mirror)["calls"][0]["call_id"] == call_id
        assert not pending(other)["calls"] and not pending(outsider)["calls"]
        assert not pending(alice, user_id=bob.actor)["calls"]
        denied = action(outsider, "get", call_id)
        assert denied["type"] == "error" and denied["payload"]["code"] == "call_participant_denied", denied
        malformed = action(bob, "get", [])
        assert malformed["type"] == "error" and malformed["payload"]["code"] == "unknown_call", malformed
        record = app.state.calls[call_id]
        assert record.state == "ringing" and not record.relay_key_b64 and not record.callee_session_id
        accepted = action(bob, "accept", call_id)
        assert accepted["type"] == "call_state" and accepted["payload"]["owned_here"], accepted
        for peer, owns in ((alice, True), (bob, True), (mirror, False), (other, False), (caller_mirror, False)):
            response = action(peer, "get", call_id)
            assert response["type"] == "call_state" and response["payload"]["owned_here"] == owns, response
            assert response["payload"]["request_id"] == ("first-intent" if peer is alice else "")
            payload = json.dumps(response["payload"])
            assert all(credential not in payload for credential in (alice.credential, bob.credential, mirror.credential))
            assert all(field not in payload for field in ("caller_session_id", "callee_session_id", "relay_key_b64", "deadline_ms"))
        assert not pending(bob)["calls"]
        for peer in (mirror, caller_mirror):
            notifications = [event["payload"] for event in peer.pending
                             if event["type"] == "call_state" and event["payload"]["state"] == "accepted"]
            assert notifications and not any(event["owned_here"] for event in notifications)
        assert action(alice, "end", call_id)["type"] == "call_state"
        assert ring("first-intent") == call_id and app.state.calls[call_id].state == "ended"
        assert not pending(bob)["calls"]
        calls = [ring() for _ in range(33)]
        batch = pending(bob)
        assert len(batch["calls"]) == 32 and batch["has_more"]
        assert len({call["call_id"] for call in batch["calls"]}) == 32
        assert not pending(other)["calls"]
        for call in calls:
            assert action(alice, "end", call)["type"] == "call_state"
        assert not pending(bob)["calls"] and not app.call_session_service._pending_by_user
        removed_call = ring()
        with app.state.calls_lock:
            app.state.sessions.pop(alice.credential)
            app.expire_ringing_calls()
        assert not pending(bob)["calls"] and app.state.calls[removed_call].state == "canceled"
        assert not app.call_session_service._pending_by_user
        assert not app.call_session_service._requests
    restored = ServerApplication(**storage)
    assert not restored.state.calls and not restored.call_session_service._pending_by_user
    print("[ok] targeted pending recovery, exact-login ownership, private metadata, bounds and index cleanup")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY"))
    parser.add_argument("--qt-binary", type=Path)
    args = parser.parse_args()
    with TemporaryDirectory(prefix="incoming-calls-") as directory:
        verify(state_file=str(Path(directory) / "state.json"))
        verify(db_file=str(Path(directory) / "state.sqlite"))
        if args.binary:
            app = ServerApplication(db_file=str(Path(directory) / "core.sqlite"))
            with local_server(app) as endpoint:
                subprocess.run([str(args.binary.resolve()), "--incoming-calls", str(endpoint[1])],
                               check=True, timeout=60)

            app = ServerApplication(db_file=str(Path(directory) / "lost-reply.sqlite"))
            with ThreadedControlPlaneServer(("127.0.0.1", 0), app) as server:
                dropped = drop_first_call_reply(server)
                thread = threading.Thread(target=server.serve_forever, daemon=True)
                thread.start()
                try:
                    subprocess.run([str(args.binary.resolve()), "--call-request-recovery",
                                    str(server.server_address[1])], check=True, timeout=60)
                    assert len(dropped) == 1 and len(app.state.calls) == 1
                    assert app.state.calls[dropped[0]].state == "canceled"
                finally:
                    server.shutdown()
                    thread.join(5)
                    assert not thread.is_alive()

        if args.qt_binary:
            app = ServerApplication(db_file=str(Path(directory) / "qt.sqlite"))
            with local_server(app) as endpoint:
                subprocess.run([str(args.qt_binary.resolve()), str(endpoint[1])], check=True, timeout=60)
