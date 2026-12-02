"""Verify post-commit call termination on explicit deletion and inactivity expiry."""
from __future__ import annotations

import argparse
import json
from contextlib import ExitStack, nullcontext
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest import TestCase
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_call_session_revocation import login_device
from scripts.validate_connection_resume import Peer, local_server
from server.main import _build_call_media_grant
from server.server.app import ServerApplication
from server.server.media_plane import serve_udp_in_thread
from server.server.protocol import MessageType
from server.server.relay_peer import RelayPeerSession
from server.server.state import InMemoryState


def verify(*, expire_account: bool = False, **storage) -> None:
    with ExitStack() as cleanup:
        relay_thread, relay = serve_udp_in_thread("127.0.0.1", 0)

        def stop_relay():
            relay.shutdown()
            relay.server_close()
            relay_thread.join(timeout=5)
            assert not relay_thread.is_alive()

        cleanup.callback(stop_relay)
        host, port = relay.server_address
        app = ServerApplication(call_relay_endpoint=f"{host}:{port}", **storage)
        grant = _build_call_media_grant(app.state)
        relay.call_grant = grant
        # Drive the production maintenance entry explicitly for a deterministic
        # inactivity deadline, without racing the fixture's background scan.
        cleanup.enter_context(patch("server.server.control_plane.ThreadedControlPlaneServer.service_actions",
                                    lambda _server: None))
        endpoint = cleanup.enter_context(local_server(app))
        alice, bob, mirror = [cleanup.enter_context(Peer(endpoint)) for _ in range(3)]
        alice.login("alice")
        bob.login("bob")
        login_device(mirror, "bob", "account-call-viewer")

        request_ids = {}

        def invite(sender, recipient, *, targeted=False):
            request_id = "account-cleanup-" + str(len(request_ids))
            payload = {"callee_user_id": recipient.actor, "request_id": request_id}
            if targeted:
                payload["callee_device_id"] = app.state.sessions[recipient.credential].device_id
            result = sender.request(MessageType.CALL_INVITE_REQUEST, payload)
            assert result["type"] == "call_state", result
            request_ids[result["payload"]["call_id"]] = (sender.actor, request_id)
            return {"call_id": result["payload"]["call_id"]}

        completed = invite(alice, bob, targeted=True)
        assert bob.request(MessageType.CALL_ACCEPT_REQUEST, completed)["payload"]["state"] == "accepted"
        assert alice.request(MessageType.CALL_END_REQUEST, completed)["payload"]["state"] == "ended"
        hidden = invite(alice, bob, targeted=True)
        assert alice.request(MessageType.CALL_END_REQUEST, hidden)["payload"]["state"] == "canceled"
        removed = bob.request(MessageType.CALL_HISTORY_DELETE_REQUEST, {
            **hidden, "delete_all": False, "for_everyone": False,
        })
        assert removed["type"] == "call_history_changed", removed
        accepted_out = invite(alice, bob, targeted=True)
        assert bob.request(MessageType.CALL_ACCEPT_REQUEST, accepted_out)["payload"]["state"] == "accepted"
        accepted_in = invite(bob, alice, targeted=True)
        assert alice.request(MessageType.CALL_ACCEPT_REQUEST, accepted_in)["payload"]["state"] == "accepted"
        ringing_out = invite(alice, bob)
        ringing_in = invite(bob, alice)
        expected = {
            accepted_out["call_id"]: "ended", accepted_in["call_id"]: "ended",
            ringing_out["call_id"]: "canceled", ringing_in["call_id"]: "canceled",
        }
        routes = [peer.request(MessageType.CALL_RENDEZVOUS_REQUEST, accepted_out)["payload"]
                  for peer in (alice, bob)]
        media = []
        for route in routes:
            peer = RelayPeerSession(
                host, port, route["relay_sender_id"], route["relay_recipient_id"],
                relay_key_b64=route["relay_key_b64"], relay_registration=route["relay_registration"],
            )
            cleanup.callback(peer.close)
            media.append(peer)
        media[0].send(b"before account removal")
        assert media[1].wait_for(1) == [b"before account removal"]
        if expire_account:
            stale = app.clock() - 31 * 86_400
            app.state.account_settings.setdefault(alice.actor, {})["account_inactivity"] = {
                "days": 30, "active_through_ms": int(stale * 1000), "revision": 1,
            }
            app.state.sessions[alice.credential].last_seen_at = stale

        def drain():
            for peer in (bob, mirror):
                response = peer.request(MessageType.CALL_HISTORY_LIST_REQUEST, {})
                assert response["type"] == "call_history_response", response

        def remove_account():
            if expire_account:
                app._next_account_inactivity_scan = 0
                app.maintain()
                return None
            return alice.request(MessageType.ACCOUNT_DELETE_REQUEST, {"password": "alice_pw"})

        drain()
        bob.pending.clear()
        mirror.pending.clear()
        original_save = InMemoryState.save_runtime_state
        failures = []

        def fail_staged_removal(state):
            if alice.actor not in state.users:
                assert not any(call_id in state.calls for call_id in expected)
                failures.append(True)
                raise OSError("owned staged account-removal failure")
            return original_save(state)

        expected_warning = (
            TestCase().assertLogs("server.server.services.account_lifecycle", level="WARNING")
            if expire_account else nullcontext()
        )
        with expected_warning, patch.object(InMemoryState, "save_runtime_state", fail_staged_removal):
            failed = remove_account()
        assert failures, "The fixture did not reach the staged deletion commit"
        if failed is not None:
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown", failed
        assert alice.actor in app.state.users and alice.credential in app.state.sessions
        assert app.state.calls[accepted_out["call_id"]].state == "accepted"
        assert completed["call_id"] in app.state.call_history
        drain()
        assert not any(event["type"] in ("call_state", "call_history_changed")
                       for peer in (bob, mirror) for event in peer.pending)
        media[0].send(b"staged failure kept media")
        assert media[1].wait_for(1) == [b"staged failure kept media"]
        bob.pending.clear()
        mirror.pending.clear()
        removed = remove_account()
        if removed is not None:
            assert removed["type"] == "account_delete_response", removed
            assert "terminated_calls" not in removed["payload"] and "call_history_changes" not in removed["payload"]
        assert alice.actor not in app.state.users and alice.credential not in app.state.sessions
        drain()

        def terminal_states(peer):
            events = [event["payload"] for event in peer.pending if event["type"] == "call_state"]
            assert all(event["detail"] == "participant_account_removed" for event in events)
            for event in events:
                caller, request_id = request_ids[event["call_id"]]
                owns = peer is bob and event["call_id"] != ringing_out["call_id"]
                assert event["owned_here"] == owns
                assert event["request_id"] == (request_id if owns and caller == bob.actor else "")
                assert all(credential not in json.dumps(event)
                           for credential in (alice.credential, bob.credential, mirror.credential))
            assert len(events) == len({event["call_id"] for event in events})
            return {event["call_id"]: event["state"] for event in events}

        assert terminal_states(bob) == expected
        assert terminal_states(mirror) == {ringing_out["call_id"]: "canceled"}
        for peer in (bob, mirror):
            changes = [event["payload"]["removed_call_ids"] for event in peer.pending
                       if event["type"] == "call_history_changed"]
            assert changes == [[completed["call_id"]]], changes
        for target in (accepted_out, accepted_in):
            assert grant(f"call-media-{target['call_id']}-a") is None
            assert grant(f"call-media-{target['call_id']}-b") is None
        media[0].send(b"removed account must not deliver")
        try:
            media[1].wait_for(1, timeout=0.2)
        except TimeoutError:
            pass
        else:
            raise AssertionError("A removed account retained encrypted media delivery")
        assert not app.state.calls and not app.state.call_history
    restarted = ServerApplication(**storage)
    assert alice.actor not in restarted.state.users
    assert not restarted.state.calls and not restarted.state.call_history


def verify_cpp(binary: Path, database_path: str) -> None:
    app = ServerApplication(db_file=database_path)
    with local_server(app) as endpoint:
        subprocess.run([str(binary.resolve()), "--account-call-cleanup", str(endpoint[1])],
                       check=True, timeout=30)
    assert "u_alice" not in app.state.users and not app.state.calls and not app.state.call_history


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=os.environ.get("TELEGRAM_CORE_SERVICE_CHAIN_BINARY"))
    args = parser.parse_args()
    with TemporaryDirectory(prefix="account-call-cleanup-") as directory:
        if args.binary is not None:
            verify_cpp(args.binary, str(Path(directory) / "cpp.sqlite"))
        for expire_account in (False, True):
            name = "expired" if expire_account else "deleted"
            verify(expire_account=expire_account, state_file=str(Path(directory) / f"{name}.json"))
            verify(expire_account=expire_account, db_file=str(Path(directory) / f"{name}.sqlite"))
    print("[ok] account deletion/expiry call signaling, device routing, hidden history, media denial and rollback")
