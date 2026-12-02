"""An unfinished TLS handshake must not block other local clients."""
from __future__ import annotations

import json
from pathlib import Path
import socket
import ssl
import sys
import tempfile
import threading
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.generate_tls_dev_cert import generate_self_signed_cert
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer


def verify_accept_isolation() -> None:
    accepted = threading.Event()

    class ObservedServer(ThreadedControlPlaneServer):
        def get_request(self):
            accepted.set()
            return super().get_request()

    with tempfile.TemporaryDirectory(prefix="tls-accept-") as directory:
        cert, key = generate_self_signed_cert(
            cert_file=Path(directory) / "server.crt",
            key_file=Path(directory) / "server.key",
        )
        with ObservedServer(
            ("127.0.0.1", 0), ServerApplication(),
            tls_cert_file=str(cert), tls_key_file=str(key),
        ) as server:
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            stalled = socket.create_connection(server.server_address, timeout=2)
            try:
                assert accepted.wait(2), "The stalled local client was not accepted"
                context = ssl.create_default_context(cafile=str(cert))
                with socket.create_connection(server.server_address, timeout=2) as raw:
                    with context.wrap_socket(raw, server_hostname="localhost") as healthy:
                        request = {
                            "type": "login_request", "correlation_id": "tls-isolation",
                            "session_id": "", "actor_user_id": "", "sequence": 1,
                            "payload": {"username": "alice", "password": "alice_pw",
                                        "device_id": "tls-isolation-fixture"},
                        }
                        healthy.sendall((json.dumps(request) + "\n").encode())
                        with healthy.makefile("rb") as reader:
                            response = json.loads(reader.readline())
                            assert response["type"] == "login_response", "Healthy TLS login failed"
                            established_at = time.monotonic()
                            stalled.settimeout(7)
                            try:
                                assert not stalled.recv(1), "The unfinished TLS connection remained open"
                            except ConnectionResetError:
                                pass
                            # Stay idle beyond the handshake-only timeout.
                            threading.Event().wait(max(0, 5.2 - (time.monotonic() - established_at)))
                            request.update({
                                "type": "conversation_sync", "correlation_id": "tls-after-timeout",
                                "session_id": response["payload"]["session_id"],
                                "actor_user_id": response["payload"]["user_id"],
                                "sequence": 2, "payload": {},
                            })
                            healthy.sendall((json.dumps(request) + "\n").encode())
                            while True:
                                response = json.loads(reader.readline())
                                if response["correlation_id"] == "tls-after-timeout":
                                    break
                            assert response["type"] == "conversation_sync", "Established TLS became unusable"
            finally:
                stalled.close()
                server.shutdown()
                thread.join(5)
                assert not thread.is_alive(), "The owned accept loop did not stop"
    print("[ok] stalled TLS handshake isolated and expired; established TLS retained login/sync")


if __name__ == "__main__":
    verify_accept_isolation()
