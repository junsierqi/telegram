"""Verify exact-session call grants, device revocation and durable call cleanup."""
from __future__ import annotations

from contextlib import ExitStack
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from threading import Event, Thread
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from scripts.validate_connection_resume import Peer, local_server
from server.main import _build_call_media_grant
from server.server.app import ServerApplication
from server.server.media_plane import serve_udp_in_thread
from server.server.protocol import ErrorCode, MessageType, ServiceError
from server.server.relay_peer import RelayPeerSession


def login_device(peer: Peer, username: str, device_id: str) -> None:
    response = peer.request(MessageType.LOGIN_REQUEST, {
        "username": username, "password": username + "_pw", "device_id": device_id,
    })
    assert response["type"] == "login_response", response
    peer.credential = response["payload"]["session_id"]
    peer.actor = response["payload"]["user_id"]


def verify(**storage) -> None:
    thread, relay = serve_udp_in_thread("127.0.0.1", 0)
    host, port = relay.server_address
    try:
        app = ServerApplication(call_relay_endpoint=f"{host}:{port}", **storage)
        grant = _build_call_media_grant(app.state)
        relay.call_grant = grant
        with ExitStack() as cleanup:
            address = cleanup.enter_context(local_server(app))
            alice, bob, mirror, controller = [cleanup.enter_context(Peer(address)) for _ in range(4)]
            alice.login("alice")
            bob.login("bob")
            login_device(mirror, "bob", "connection-fixture-bob")
            login_device(controller, "bob", "call-revocation-controller")
            invitation = alice.request(MessageType.CALL_INVITE_REQUEST, {
                "callee_user_id": bob.actor, "callee_device_id": "connection-fixture-bob",
            })
            assert invitation["type"] == "call_state", invitation
            target = {"call_id": invitation["payload"]["call_id"]}
            with app.state.calls_lock, patch(
                "server.server.services.call_session.generate_key_b64", side_effect=RuntimeError("owned key failure"),
            ):
                try:
                    app.call_session_service.accept(
                        target["call_id"], bob.actor, "connection-fixture-bob", session_id=bob.credential,
                    )
                except RuntimeError:
                    pass
                else:
                    raise AssertionError("The key-generation failure did not reach the service boundary")
                record = app.state.calls[target["call_id"]]
                assert record.state == "ringing" and not record.relay_key_b64 and not record.callee_session_id
            assert bob.request(MessageType.CALL_ACCEPT_REQUEST, target)["payload"]["state"] == "accepted"
            for operation in (MessageType.CALL_RENDEZVOUS_REQUEST, MessageType.CALL_END_REQUEST):
                denied = mirror.request(operation, target)
                assert denied["type"] == "error" and denied["payload"]["code"] == "call_participant_denied", denied
            first = alice.request(MessageType.CALL_RENDEZVOUS_REQUEST, target)["payload"]
            second = bob.request(MessageType.CALL_RENDEZVOUS_REQUEST, target)["payload"]
            assert first["relay_key_b64"] == second["relay_key_b64"]

            def media_peer(route):
                session = RelayPeerSession(
                    host, port, route["relay_sender_id"], route["relay_recipient_id"],
                    relay_key_b64=route["relay_key_b64"], relay_registration=route["relay_registration"],
                )
                cleanup.callback(session.close)
                return session

            sending, receiving = media_peer(first), media_peer(second)
            sending.send(b"authenticated call frame")
            assert receiving.wait_for(1) == [b"authenticated call frame"]
            writing, release, sweep_started, sweep_finished = Event(), Event(), Event(), Event()
            original_save = app.state.save_runtime_state
            responses, errors = [], []

            def failing_revocation_write():
                if bob.credential not in app.state.sessions and not writing.is_set():
                    writing.set()
                    assert release.wait(5), "Owned revocation write was not released"
                    raise OSError("owned revoke failure")
                original_save()

            def revoke():
                try:
                    responses.append(controller.request(
                        MessageType.DEVICE_REVOKE_REQUEST, {"device_id": "connection-fixture-bob"},
                    ))
                except Exception as error:
                    errors.append(error)

            def sweep():
                sweep_started.set()
                app.expire_ringing_calls()
                sweep_finished.set()

            writer = Thread(target=revoke)
            sweeper = Thread(target=sweep)
            with patch.object(app.state, "save_runtime_state", side_effect=failing_revocation_write):
                writer.start()
                try:
                    assert writing.wait(5), "The revocation did not reach its durable write"
                    sweeper.start()
                    assert sweep_started.wait(5)
                    sweep_finished.wait(0.2)
                finally:
                    release.set()
                    writer.join(5)
                    if sweeper.ident is not None:
                        sweeper.join(5)
                assert not writer.is_alive() and not sweeper.is_alive() and not errors, errors
            failed, = responses
            assert failed["type"] == "error" and failed["payload"]["code"] == "unknown", failed
            assert app.state.calls[target["call_id"]].state == "accepted", "A failed revoke ended the call"
            assert grant(first["relay_sender_id"]) and grant(second["relay_sender_id"])
            sending.send(b"revocation rollback preserved the call")
            assert receiving.wait_for(1) == [b"revocation rollback preserved the call"]
            revoked = controller.request(MessageType.DEVICE_REVOKE_REQUEST, {"device_id": "connection-fixture-bob"})
            assert revoked["type"] == "device_list_response", revoked
            assert grant(first["relay_sender_id"]) is None and grant(second["relay_sender_id"]) is None
            sending.send(b"revoked media must not pass")
            try:
                receiving.wait_for(1, timeout=0.2)
            except TimeoutError:
                pass
            else:
                raise AssertionError("A revoked call participant still delivered encrypted media")
            ended = any(event["type"] == "call_state" and event["payload"]["call_id"] == target["call_id"]
                        and event["payload"]["state"] == "ended" for event in alice.pending)
            while not ended:
                event = alice.read()
                ended = (event["type"] == "call_state" and event["payload"]["call_id"] == target["call_id"]
                         and event["payload"]["state"] == "ended")
            history = alice.request(MessageType.CALL_HISTORY_LIST_REQUEST, {})["payload"]["entries"]
            assert (len(history) == 1 and history[0]["call_id"] == target["call_id"]
                    and history[0]["outcome"] == "ended"), history
            replacement = cleanup.enter_context(Peer(address))
            replacement.login("bob")
            assert replacement.credential != bob.credential
            assert grant(first["relay_sender_id"]) is None and grant(second["relay_sender_id"]) is None
            fresh = alice.request(MessageType.CALL_INVITE_REQUEST, {"callee_user_id": replacement.actor})
            fresh_target = {"call_id": fresh["payload"]["call_id"]}
            assert replacement.request(MessageType.CALL_ACCEPT_REQUEST, fresh_target)["payload"]["state"] == "accepted"
            fresh_route = replacement.request(MessageType.CALL_RENDEZVOUS_REQUEST, fresh_target)["payload"]
            assert fresh_route["relay_key_b64"] != second["relay_key_b64"]
            pending = alice.request(MessageType.CALL_INVITE_REQUEST, {"callee_user_id": replacement.actor})
            pending_id = pending["payload"]["call_id"]
            # A storage failure must keep cleanup retryable, while the relay
            # fails closed as soon as the exact login session is gone.
            with app.state.calls_lock:
                app.state.sessions.pop(alice.credential)
                with patch.object(app.state, "save_runtime_state", side_effect=OSError("owned history failure")):
                    app.expire_ringing_calls()
                    assert app.state.calls[fresh_target["call_id"]].state == "accepted"
                    assert grant(fresh_route["relay_sender_id"]) is None
                    try:
                        app.call_session_service.rendezvous(
                            fresh_target["call_id"], replacement.actor, "connection-fixture-bob",
                            session_id=replacement.credential,
                        )
                    except ServiceError as error:
                        assert error.code == ErrorCode.CALL_NOT_ACTIVE
                    else:
                        raise AssertionError("Storage failure allowed revoked call media negotiation")
                    try:
                        app.call_session_service.accept(
                            pending_id, replacement.actor, "connection-fixture-bob",
                            session_id=replacement.credential,
                        )
                    except ServiceError as error:
                        assert error.code == ErrorCode.CALL_NOT_RINGING
                    else:
                        raise AssertionError("A revoked caller's invitation was accepted")
                    assert app.state.calls[pending_id].state == "ringing"
                app.expire_ringing_calls()
                assert app.state.calls[fresh_target["call_id"]].state == "ended"
            history = controller.request(MessageType.CALL_HISTORY_LIST_REQUEST, {})["payload"]["entries"]
            assert {entry["call_id"]: entry["outcome"] for entry in history} == {
                target["call_id"]: "ended", fresh_target["call_id"]: "ended", pending_id: "canceled",
            }
        restarted = ServerApplication(**storage)
        assert not restarted.state.calls and len(restarted.state.call_history) == 3
    finally:
        relay.shutdown()
        relay.server_close()
        thread.join(timeout=5)
        assert not thread.is_alive()


if __name__ == "__main__":
    with TemporaryDirectory(prefix="call-session-revocation-") as directory:
        verify(state_file=str(Path(directory) / "calls.json"))
        verify(db_file=str(Path(directory) / "calls.sqlite"))
    print("[ok] exact-session call grants, encrypted media revocation, rollback, re-login and durable cleanup")
