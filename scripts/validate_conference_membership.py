"""Exercise conference membership leases through authenticated TCP requests."""
from __future__ import annotations

from contextlib import ExitStack
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from server.main import _build_call_media_grant
from server.server.app import ServerApplication
from server.server.media_plane import serve_udp_in_thread
from server.server.protocol import MessageType
from server.server.relay_peer import RelayPeerSession


class MembershipClock:
    def __init__(self):
        self.seconds = 0.0

    def __call__(self) -> float:
        return self.seconds


def verify(**storage) -> None:
    with ExitStack() as cleanup:
        relay_thread, relay = serve_udp_in_thread("127.0.0.1", 0)

        def stop_relay():
            relay.shutdown()
            relay.server_close()
            relay_thread.join(timeout=5)
            assert not relay_thread.is_alive()

        cleanup.callback(stop_relay)
        _verify(relay, cleanup, **storage)


def _verify(relay, cleanup: ExitStack, **storage) -> None:
    clock = MembershipClock()
    host, port = relay.server_address
    app = ServerApplication(
        call_relay_endpoint=f"{host}:{port}", call_membership_clock=clock, **storage,
    )
    grant = _build_call_media_grant(app.state, membership_clock=clock)
    relay.call_grant = grant

    def media_peer(route):
        session = RelayPeerSession(
            host, port, route["relay_sender_id"], route["relay_recipient_id"],
            relay_key_b64=route["relay_key_b64"], relay_registration=route["relay_registration"],
        )
        cleanup.callback(session.close)
        return session

    def request(peer, operation, **payload):
        response = peer.request(MessageType(f"conference_{operation}_request"), payload)
        assert response["type"] == "conference_state", response
        return response["payload"]

    def route(peer, conference_id):
        response = peer.request(MessageType.CONFERENCE_RENDEZVOUS_REQUEST, {
            "conference_id": conference_id,
        })
        assert response["type"] == "conference_rendezvous_info", response
        return response["payload"]["peers"][0]

    with local_server(app) as endpoint, Peer(endpoint) as alice, Peer(endpoint) as bob, \
            Peer(endpoint) as mirror:
        alice.login("alice")
        bob.login("bob")
        login = mirror.request(MessageType.LOGIN_REQUEST, {
            "username": "bob", "password": "bob_pw", "device_id": "connection-fixture-bob",
        })
        mirror.credential = login["payload"]["session_id"]
        mirror.actor = login["payload"]["user_id"]
        created = request(alice, "create", title="Lease fixture", invited_user_ids=[bob.actor])
        conference_id = created["conference_id"]
        target = {"conference_id": conference_id}
        request(bob, "join", **target)
        original = route(alice, conference_id)
        returning = route(bob, conference_id)
        sender = original["relay_sender_id"]
        recipient = original["relay_recipient_id"]
        assert grant(sender) is not None and grant(recipient) is not None
        clock.seconds = 30
        request(alice, "get", **target)
        request(mirror, "get", **target)
        # Completing UDP registration does not renew control-plane membership.
        sending, receiving = media_peer(original), media_peer(returning)
        sending.send(b"live membership frame")
        assert receiving.wait_for(1) == [b"live membership frame"]
        clock.seconds = 46
        # The relay denies both directions before the periodic cleanup runs.
        assert grant(sender) is None and grant(recipient) is None
        sending.send(b"expired membership frame")
        try:
            receiving.wait_for(1, timeout=0.2)
        except TimeoutError:
            pass
        else:
            raise AssertionError("Expired membership forwarded encrypted media")
        app.expire_ringing_calls()
        current = request(alice, "get", **target)
        assert [member["user_id"] for member in current["participants"]] == [alice.actor]
        assert not app.state.conference_media_routes
        assert any(event["type"] == "conference_state"
                   and event["payload"]["conference_id"] == conference_id
                   and len(event["payload"]["participants"]) == 1 for event in alice.pending)
        request(bob, "join", **target)
        replacement = route(bob, conference_id)
        assert replacement["route_id"] != original["route_id"]
        assert replacement["relay_key_b64"] != original["relay_key_b64"]
        assert grant(sender) is None and grant(replacement["relay_sender_id"]) is not None
        clock.seconds = 92
        app.expire_ringing_calls()
        assert not app.state.conference_rooms and not app.state.conference_media_routes
        assert request(alice, "get", **target)["participants"] == []
        assert not app.state.conference_rooms
        # Idle durable links must not exhaust the limit on simultaneous rooms.
        for index in range(33):
            idle = request(alice, "create", title=f"Idle {index}", invited_user_ids=[],
                           join_creator=False)
            assert idle["participants"] == []
        assert not app.state.conference_rooms
        active = []
        for index in range(32):
            active.append(request(alice, "create", title=f"Active {index}", invited_user_ids=[]))
        denied = alice.request(MessageType.CONFERENCE_CREATE_REQUEST, {
            "title": "Over capacity", "invited_user_ids": [],
        })
        assert denied["type"] == "error" and denied["payload"]["code"] == "call_not_active"
        idle = request(alice, "create", title="Still shareable", invited_user_ids=[],
                       join_creator=False)
        denied = alice.request(MessageType.CONFERENCE_JOIN_REQUEST, {
            "conference_id": idle["conference_id"],
        })
        assert denied["type"] == "error" and denied["payload"]["code"] == "call_not_active"
        clock.seconds = 138
        # Joining can reclaim expired capacity without waiting for maintenance.
        joined = request(alice, "join", conference_id=idle["conference_id"])
        assert len(joined["participants"]) == 1
        request(alice, "leave", conference_id=idle["conference_id"])
        app.expire_ringing_calls()
        assert not app.state.conference_rooms and not app.state.conference_media_routes
    restarted = ServerApplication(**storage)
    assert len(restarted.state.conferences) == len(app.state.conferences)
    assert not restarted.state.conference_rooms and not restarted.state.conference_media_routes


if __name__ == "__main__":
    with TemporaryDirectory(prefix="conference-membership-") as directory:
        verify(state_file=str(Path(directory) / "calls.json"))
        verify(db_file=str(Path(directory) / "calls.sqlite"))
    print("[ok] exact-session membership leases, relay expiry, fresh keys, idle links and room capacity")
