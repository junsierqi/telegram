"""Real three-participant encrypted UDP routes negotiated over authenticated TCP."""
from __future__ import annotations

from contextlib import ExitStack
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
from server.main import _build_call_media_grant
from scripts.call_transport_fixture import drop_first_conference_media_state_reply
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.media_plane import serve_udp_in_thread
from server.server.protocol import MessageType, ErrorCode, ServiceError
from server.server.relay_peer import RelayPeerSession


def verify(binary: Path | None = None, native_binary: Path | None = None) -> None:
    with TemporaryDirectory(prefix="conference-media-") as directory:
        thread, relay = serve_udp_in_thread("127.0.0.1", 0)
        host, port = relay.server_address
        try:
            app = ServerApplication(
                db_file=str(Path(directory) / "calls.sqlite"), call_relay_endpoint=f"{host}:{port}",
            )
            app.auth_service.register(
                username="conference_guest", password="conference_guest_pw",
                display_name="Conference Guest", device_id="conference-guest-bootstrap",
            )
            relay.call_grant = _build_call_media_grant(app.state)
            with ExitStack() as cleanup:
                initialize = ThreadedControlPlaneServer.__init__
                owned_servers = []

                def capture_server(server, *args, **kwargs):
                    initialize(server, *args, **kwargs)
                    owned_servers.append(server)

                cleanup.enter_context(patch.object(ThreadedControlPlaneServer, "__init__", capture_server))
                endpoint = cleanup.enter_context(local_server(app))
                if binary is not None:
                    subprocess.run(
                        [str(binary.resolve()), "--conference-media", str(endpoint[1])],
                        check=True, timeout=30,
                    )
                if native_binary is not None:
                    update_media_state = app.conference_service.update_media_state
                    failed_media_updates = []

                    def fail_first_media_update(actor, session_id, conference_id, sequence, muted, camera):
                        record = app.state.conferences.get(conference_id)
                        if (actor == "u_alice" and muted and not failed_media_updates
                                and record and record.title == "Window integration"):
                            failed_media_updates.append(conference_id)
                            raise ServiceError(ErrorCode.UNKNOWN, "Could not update your microphone status. Try again.")
                        return update_media_state(actor, session_id, conference_id, sequence, muted, camera)

                    app.conference_service.update_media_state = fail_first_media_update
                    # Attach to the already owned TCP server before the native clients connect.
                    server = owned_servers[0]
                    dropped = drop_first_conference_media_state_reply(server, title="Window integration", sequence=2)
                    subprocess.run([str(native_binary.resolve()), str(endpoint[1])], check=True, timeout=60)
                    assert len(failed_media_updates) == 1 and dropped == failed_media_updates
                    app.conference_service.update_media_state = update_media_state
                peers = [cleanup.enter_context(Peer(endpoint)) for _ in range(3)]
                alice, bob, guest = peers
                for peer, user in zip(peers, ("alice", "bob", "conference_guest")):
                    peer.login(user)

                def request(peer, operation, **payload):
                    result = peer.request(MessageType(f"conference_{operation}_request"), payload)
                    expected = "conference_rendezvous_info" if operation == "rendezvous" else "conference_state"
                    assert result["type"] == expected, result
                    return result["payload"]

                created = request(alice, "create", title="Three peers", invited_user_ids=[bob.actor])
                target = {"conference_id": created["conference_id"]}
                assert created["media_available"]
                request(bob, "join", **target)
                denied = guest.request(MessageType.CONFERENCE_RENDEZVOUS_REQUEST, target)
                assert denied["type"] == "error" and denied["payload"]["code"] == "call_participant_denied"
                request(guest, "join", **target, link_token=created["link_token"])
                routes = {
                    peer.actor: {route["peer_user_id"]: route for route in request(peer, "rendezvous", **target)["peers"]}
                    for peer in peers
                }
                assert all(len(values) == 2 for values in routes.values())
                assert request(alice, "rendezvous", **target)["peers"] == list(routes[alice.actor].values())
                keys = set()
                sessions = {}

                def media_peer(route):
                    session = RelayPeerSession(
                        host, port, route["relay_sender_id"], route["relay_recipient_id"],
                        relay_key_b64=route["relay_key_b64"], relay_registration=route["relay_registration"],
                    )
                    cleanup.callback(session.close)
                    return session

                for index, first in enumerate(peers):
                    for second in peers[index + 1:]:
                        a, b = routes[first.actor][second.actor], routes[second.actor][first.actor]
                        assert a["relay_key_b64"] == b["relay_key_b64"]
                        assert a["relay_sender_id"] == b["relay_recipient_id"]
                        assert a["relay_registration"] != b["relay_registration"]
                        keys.add(a["relay_key_b64"])
                        sessions[first.actor, second.actor] = media_peer(a)
                        sessions[second.actor, first.actor] = media_peer(b)
                assert len(keys) == 3, "Conference pairs reused an encryption key"
                for (sender, recipient), session in sessions.items():
                    payload = f"PCM:{sender}:{recipient}".encode() + bytes(range(96))
                    session.send(payload)
                    assert sessions[recipient, sender].wait_for(1) == [payload]

                state_text = json.dumps(app.state._runtime_payload())
                assert all(key not in state_text for key in keys)
                assert all(route["relay_registration"] not in state_text
                           for values in routes.values() for route in values.values())

                request(alice, "revoke_link", **target, revision=1)
                sessions[alice.actor, bob.actor].send(b"existing participant after link revocation")
                assert sessions[bob.actor, alice.actor].wait_for(1) == [b"existing participant after link revocation"]
                prior_route = routes[alice.actor][bob.actor]
                renewed = request(alice, "rendezvous", **target, restart_media=True)["peers"]
                fresh = {route["peer_user_id"]: route for route in renewed}
                assert fresh[bob.actor]["relay_key_b64"] != prior_route["relay_key_b64"]
                assert fresh[bob.actor]["route_id"] != prior_route["route_id"]
                assert fresh[bob.actor]["relay_registration"] != prior_route["relay_registration"]
                bob_refresh = {
                    route["peer_user_id"]: route for route in request(bob, "rendezvous", **target)["peers"]
                }
                assert bob_refresh[guest.actor] == routes[bob.actor][guest.actor]
                assert bob_refresh[alice.actor]["relay_key_b64"] == fresh[bob.actor]["relay_key_b64"]
                sessions[alice.actor, bob.actor].send(b"must not pass from replaced socket")
                try:
                    sessions[bob.actor, alice.actor].wait_for(1, timeout=0.2)
                except TimeoutError:
                    pass
                else:
                    raise AssertionError("An old registration survived media reconnect")
                for user_id, route in fresh.items():
                    sessions[alice.actor, user_id].close()
                    sessions[alice.actor, user_id] = media_peer(route)
                    peer = next(peer for peer in peers if peer.actor == user_id)
                    refreshed = {
                        route["peer_user_id"]: route for route in request(peer, "rendezvous", **target)["peers"]
                    }
                    sessions[user_id, alice.actor].close()
                    sessions[user_id, alice.actor] = media_peer(refreshed[alice.actor])
                    routes[user_id] = refreshed
                routes[alice.actor] = fresh
                request(bob, "get", **target)
                notifications = [event["payload"] for event in bob.pending
                                 if event["type"] == "conference_state"]
                assert notifications and all("peers" not in event for event in notifications)
                assert all(route["relay_key_b64"] not in json.dumps(notifications)
                           for route in fresh.values())
                sessions[alice.actor, bob.actor].send(b"reconnected socket")
                assert sessions[bob.actor, alice.actor].wait_for(1) == [b"reconnected socket"]
                old_guest_route = routes[guest.actor][alice.actor]
                request(guest, "leave", **target)
                grant = _build_call_media_grant(app.state)
                assert grant(old_guest_route["relay_sender_id"]) is None
                sessions[guest.actor, alice.actor].send(b"must not pass after leave")
                try:
                    sessions[alice.actor, guest.actor].wait_for(1, timeout=0.2)
                except TimeoutError:
                    pass
                else:
                    raise AssertionError("A departed guest still delivered media")
                # Existing participant channels keep their keys; a new link is
                # a different conference and cannot recover any old pair key.
                second_call = request(alice, "create", title="New room", invited_user_ids=[])
                second_target = {"conference_id": second_call["conference_id"]}
                request(guest, "join", **second_target, link_token=second_call["link_token"])
                new_route = request(guest, "rendezvous", **second_target)["peers"][0]
                assert new_route["relay_key_b64"] not in keys
                assert grant(new_route["relay_sender_id"])
                # Revocation is checked per datagram without requiring a
                # subsequent control-plane request from the removed session.
                controller = cleanup.enter_context(Peer(endpoint))
                logged_in = controller.request(MessageType.LOGIN_REQUEST, {
                    "username": "conference_guest", "password": "conference_guest_pw",
                    "device_id": "conference-guest-control",
                })
                controller.credential = logged_in["payload"]["session_id"]
                controller.actor = logged_in["payload"]["user_id"]
                revoked = controller.request(MessageType.DEVICE_REVOKE_REQUEST, {
                    "device_id": "connection-fixture-conference_guest",
                })
                assert revoked["type"] == "device_list_response", revoked
                assert grant(new_route["relay_sender_id"]) is None
                assert grant(new_route["relay_recipient_id"]) is None
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned media delete failure")):
                    failed = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
                    assert failed["type"] == "error", failed
                assert grant(routes[alice.actor][bob.actor]["relay_sender_id"])
                request(alice, "end", **target, revision=2)
                assert all(grant(route["relay_sender_id"]) is None
                           for values in routes.values() for route in values.values())
                assert not any(route.conference_id == target["conference_id"]
                               for route in app.state.conference_media_routes.values())
                deleted = alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})
                assert deleted["type"] == "account_delete_response", deleted
                assert not app.state.conference_media_routes
        finally:
            relay.shutdown()
            relay.server_close()
            thread.join(timeout=5)
            assert not thread.is_alive()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY"))
    parser.add_argument("--native-binary", type=Path)
    arguments = parser.parse_args()
    verify(arguments.binary, arguments.native_binary)
    print("[ok] three-peer encrypted media, distinct pair keys, leave/end/revocation and room isolation")
