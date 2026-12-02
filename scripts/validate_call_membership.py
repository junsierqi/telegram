"""Exercise negotiated exact-session phone-call leases and actual media expiry."""
from __future__ import annotations

from contextlib import ExitStack
import argparse
import os
from pathlib import Path
import sys
import subprocess
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from server.main import _build_call_media_grant
from server.server.app import ServerApplication
from server.server.media_plane import serve_udp_in_thread
from server.server.protocol import MessageType
from server.server.relay_peer import RelayPeerSession
from server.server.state import InMemoryState


class MembershipClock:
    def __init__(self):
        self.seconds = 0.0

    def __call__(self) -> float:
        return self.seconds


def verify(**storage) -> None:
    clock = MembershipClock()
    with ExitStack() as cleanup:
        thread, relay = serve_udp_in_thread("127.0.0.1", 0)

        def stop_relay():
            relay.shutdown()
            relay.server_close()
            thread.join(timeout=5)
            assert not thread.is_alive()

        cleanup.callback(stop_relay)
        host, port = relay.server_address
        app = ServerApplication(call_membership_clock=clock, call_relay_endpoint=f"{host}:{port}", **storage)
        grant = _build_call_media_grant(app.state, membership_clock=clock)
        relay.call_grant = grant
        cleanup.enter_context(patch("server.server.control_plane.ThreadedControlPlaneServer.service_actions", lambda _: None))
        endpoint = cleanup.enter_context(local_server(app))
        alice, bob, mirror = [cleanup.enter_context(Peer(endpoint)) for _ in range(3)]
        alice.login("alice")
        bob.login("bob")
        login = mirror.request(MessageType.LOGIN_REQUEST, {
            "username": "bob", "password": "bob_pw", "device_id": "connection-fixture-bob",
        })
        mirror.credential = login["payload"]["session_id"]
        mirror.actor = login["payload"]["user_id"]

        def action(peer, operation, call_id, **extra):
            return peer.request(MessageType(f"call_{operation}_request"), {"call_id": call_id, **extra})

        def ring(lease_supported):
            response = alice.request(MessageType.CALL_INVITE_REQUEST, {
                "callee_user_id": bob.actor, "kind": "audio", "lease_supported": lease_supported,
            })
            assert response["type"] == "call_state", response
            return response["payload"]["call_id"]

        call_id = ring(True)
        invalid = action(bob, "accept", call_id, lease_supported="yes")
        assert invalid["type"] == "error" and app.state.calls[call_id].state == "ringing", invalid
        assert action(bob, "accept", call_id, lease_supported=True)["type"] == "call_state"
        routes = [action(peer, "rendezvous", call_id)["payload"] for peer in (alice, bob)]
        media = []
        for route in routes:
            session = RelayPeerSession(
                host, port, route["relay_sender_id"], route["relay_recipient_id"],
                relay_key_b64=route["relay_key_b64"], relay_registration=route["relay_registration"],
            )
            cleanup.callback(session.close)
            media.append(session)
        media[0].send(b"live negotiated call")
        assert media[1].wait_for(1) == [b"live negotiated call"]
        clock.seconds = 30
        assert action(alice, "heartbeat", call_id)["type"] == "call_state"
        denied = action(mirror, "heartbeat", call_id)
        assert denied["type"] == "error" and denied["payload"]["code"] == "call_participant_denied", denied
        clock.seconds = 46
        assert alice.credential in app.state.sessions and bob.credential in app.state.sessions
        assert grant(routes[0]["relay_sender_id"]) is None and grant(routes[1]["relay_sender_id"]) is None
        media[0].send(b"expired callee membership")
        try:
            media[1].wait_for(1, timeout=0.2)
        except TimeoutError:
            pass
        else:
            raise AssertionError("An expired call membership still forwarded encrypted media")
        original_save = InMemoryState.save_runtime_state

        def fail_result(state):
            if call_id in state.call_history:
                raise OSError("owned expired-call history save failure")
            return original_save(state)

        with patch.object(InMemoryState, "save_runtime_state", fail_result):
            app.expire_ringing_calls()
            revive = action(bob, "heartbeat", call_id)
            assert revive["type"] == "error" and revive["payload"]["code"] == "call_not_active", revive
        assert app.state.calls[call_id].state == "accepted" and call_id not in app.state.call_history
        alice.request(MessageType.CALL_HISTORY_LIST_REQUEST, {})
        assert not any(event["type"] == "call_state" and event["payload"]["state"] == "ended"
                       for event in alice.pending)
        app.expire_ringing_calls()
        alice.request(MessageType.CALL_HISTORY_LIST_REQUEST, {})
        assert app.state.calls[call_id].state == "ended" and call_id in app.state.call_history
        assert any(event["type"] == "call_state" and event["payload"]["call_id"] == call_id
                   and event["payload"]["detail"] == "participant_membership_expired" for event in alice.pending)
        legacy = ring(False)
        assert action(bob, "accept", legacy)["type"] == "call_state"
        clock.seconds = 1000
        app.expire_ringing_calls()
        assert app.state.calls[legacy].state == "accepted", "A legacy peer was silently opted into leases"
        assert action(alice, "end", legacy)["type"] == "call_state"
    restored = ServerApplication(**storage)
    assert restored.state.call_history[call_id].outcome == "ended" and not restored.state.calls
    print("[ok] negotiated phone leases, exact-session renewal, encrypted expiry, rollback and legacy compatibility")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY"))
    args = parser.parse_args()
    with TemporaryDirectory(prefix="call-membership-") as directory:
        verify(state_file=str(Path(directory) / "state.json"))
        verify(db_file=str(Path(directory) / "state.sqlite"))
        if args.binary:
            app = ServerApplication(db_file=str(Path(directory) / "core.sqlite"))
            with local_server(app) as endpoint:
                subprocess.run([str(args.binary.resolve()), "--call-membership", str(endpoint[1])],
                               check=True, timeout=60)
