"""A slow owned transport must not hold conference request/state locks."""
from __future__ import annotations

from contextlib import ExitStack
import json
import socket
import ssl
import tempfile
from pathlib import Path
import sys
import threading
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import Peer, local_server
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.protocol import MessageType
from server.server.outbound_queue import OutboundQueue


def verify_slow_recipient() -> None:
    app = ServerApplication()
    blocked = threading.Event()
    release = threading.Event()
    target = []
    initialize = ThreadedControlPlaneServer.__init__

    def serve(server, *args, **kwargs):
        initialize(server, *args, **kwargs)
        original = server.RequestHandlerClass

        class SlowStream:
            def __init__(self, stream):
                self.stream = stream

            def write(self, data):
                envelope = json.loads(data)
                if (target and envelope.get("session_id") == target[0]
                        and envelope.get("type") == "conference_state"
                        and envelope.get("correlation_id", "").startswith("push_")):
                    blocked.set()
                    release.wait(3)
                return self.stream.write(data)

            def __getattr__(self, name):
                return getattr(self.stream, name)

        class Handler(original):
            def setup(self):
                super().setup()
                self.wfile = SlowStream(self.wfile)

        server.RequestHandlerClass = Handler

    with ExitStack() as cleanup:
        cleanup.enter_context(patch.object(ThreadedControlPlaneServer, "__init__", serve))
        address = cleanup.enter_context(local_server(app))
        alice = cleanup.enter_context(Peer(address))
        bob = cleanup.enter_context(Peer(address))
        observer = cleanup.enter_context(Peer(address))
        alice.login("alice")
        bob.login("bob")
        observer.login("alice")
        target.append(bob.credential)
        created = threading.Event()
        observed = threading.Event()
        errors = []

        def create():
            try:
                response = alice.request(MessageType.CONFERENCE_CREATE_REQUEST, {
                    "title": "Slow recipient fixture", "invited_user_ids": [bob.actor],
                })
                assert response["type"] == "conference_state", "Conference creation did not succeed"
            except Exception as error:
                errors.append(type(error).__name__)
            finally:
                created.set()

        producer = threading.Thread(target=create, daemon=True)
        reader = None
        producer.start()
        try:
            assert blocked.wait(3), "The owned slow writer did not receive its push"
            created_promptly = created.wait(.4)
            room = next(record for record in app.state.conferences.values()
                        if record.title == "Slow recipient fixture")

            def observe():
                try:
                    response = observer.request(MessageType.CONFERENCE_GET_REQUEST, {
                        "conference_id": room.conference_id,
                    })
                    assert response["type"] == "conference_state", "The concurrent roster read failed"
                except Exception as error:
                    errors.append(type(error).__name__)
                finally:
                    observed.set()

            reader = threading.Thread(target=observe, daemon=True)
            reader.start()
            observed_promptly = observed.wait(.4)
        finally:
            release.set()
            producer.join(5)
            if reader:
                reader.join(5)
        assert not producer.is_alive() and (reader is None or not reader.is_alive())
        assert not errors, "The owned transport fixture failed: " + ",".join(errors)
        assert created_promptly, "A slow recipient blocked authenticated conference creation"
        assert observed_promptly, "A slow recipient held the shared conference state lock"
    print("[ok] slow control-plane recipient did not block conference creation or roster reads")


def verify_queue_limits() -> None:
    written = []
    aborts = []
    ordered = OutboundQueue(written.append, lambda: aborts.append(True))
    for index in range(50):
        ordered.submit(str(index).encode())
    ordered.close()
    ordered.close()
    assert written == [str(index).encode() for index in range(50)] and not aborts
    try:
        ordered.submit(b"late")
    except ConnectionError:
        pass
    else:
        raise AssertionError("A closed outbox accepted another frame")

    entered = threading.Event()
    release = threading.Event()
    written.clear()
    aborts.clear()

    def blocked_write(data):
        entered.set()
        assert release.wait(3), "The blocked queue fixture was not released"
        written.append(data)

    def abort():
        aborts.append(True)
        release.set()

    bounded = OutboundQueue(blocked_write, abort, max_pending_bytes=16, max_frame_bytes=64)
    try:
        large = b"x" * 40
        bounded.submit(large)
        assert entered.wait(2)
        bounded.submit(b"a" * 8)
        bounded.submit(b"b" * 8)
        try:
            bounded.submit(b"c")
        except ConnectionError:
            pass
        else:
            raise AssertionError("The queue exceeded its normal-byte budget")
    finally:
        release.set()
        bounded.close()
    assert bounded.failed and aborts == [True] and written == [large]

    for limit, frame in (("size", b"x" * 65), ("count", b"second")):
        entered.clear()
        release.clear()
        aborts.clear()
        outbox = OutboundQueue(blocked_write, abort, max_pending_bytes=64,
                               max_frame_bytes=64, max_pending_frames=1)
        try:
            if limit == "count":
                outbox.submit(b"first")
                assert entered.wait(2)
            try:
                outbox.submit(frame)
            except ConnectionError:
                pass
            else:
                raise AssertionError("An outbox frame/count limit was not enforced")
        finally:
            release.set()
            outbox.close()
        assert outbox.failed and aborts == [True]

    failed = threading.Event()

    def broken_write(_):
        raise OSError("Owned transport write failure")

    outbox = OutboundQueue(broken_write, failed.set)
    outbox.submit(b"frame")
    assert failed.wait(2) and outbox.failed
    outbox.close()
    for drain in (False, True):
        entered.clear()
        release.clear()
        aborts.clear()
        outbox = OutboundQueue(blocked_write, abort)
        outbox.submit(b"blocked during close")
        assert entered.wait(2)
        outbox.close(drain=drain)
        assert aborts == [True], "Closing a blocked writer did not interrupt its transport"
        assert not outbox._thread.is_alive(), "A closed transport left its writer running"
    print("[ok] FIFO, large single frames, byte/count bounds, failed writes and writer shutdown")


def verify_tls_duplex() -> None:
    from scripts.generate_tls_dev_cert import generate_self_signed_cert

    class TlsPeer(Peer):
        def __init__(self, address, context):
            raw = socket.create_connection(address, timeout=5)
            self.socket = context.wrap_socket(raw, server_hostname="localhost")
            self.stream = self.socket.makefile("rwb")
            self.pending = []
            self.sequence = 0
            self.credential = ""
            self.actor = ""

        def close(self):
            self.stream.close()
            self.socket.close()

    with tempfile.TemporaryDirectory(prefix="control-outbox-tls-") as directory:
        certificate, key = generate_self_signed_cert(
            cert_file=Path(directory) / "server.crt", key_file=Path(directory) / "server.key",
        )
        app = ServerApplication()
        with ThreadedControlPlaneServer(
            ("127.0.0.1", 0), app, tls_cert_file=str(certificate), tls_key_file=str(key),
        ) as server:
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            context = ssl.create_default_context(cafile=str(certificate))
            try:
                with TlsPeer(server.server_address, context) as alice, \
                        TlsPeer(server.server_address, context) as bob:
                    alice.login("alice")
                    bob.login("bob")
                    for index in range(8):
                        response = alice.request(MessageType.MESSAGE_SEND, {
                            "conversation_id": "conv_alice_bob", "text": f"TLS queued {index}",
                        })
                        assert response["type"] == "message_deliver", (
                            "TLS send did not acknowledge at index " + str(index) + ": "
                            + str(response.get("payload", {}).get("code", response["type"]))
                        )
                    response = bob.request(MessageType.CONVERSATION_SYNC, {})
                    assert response["type"] == "conversation_sync", "TLS sync did not reply"
                    received = [event["payload"]["text"] for event in bob.pending
                                if event["type"] == "message_deliver"
                                and event["payload"].get("text", "").startswith("TLS queued ")]
                    assert received == [f"TLS queued {index}" for index in range(8)], \
                        "TLS concurrent pushes changed ordering or lost data"
            finally:
                server.shutdown()
                thread.join(5)
                assert not thread.is_alive(), "The owned TLS server did not stop"
    print("[ok] TLS concurrent request/reply and ordered pushes over the same connection")


if __name__ == "__main__":
    verify_queue_limits()
    verify_slow_recipient()
    verify_tls_duplex()
