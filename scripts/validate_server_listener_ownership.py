"""Verify owned TCP/HTTP endpoints reject competing live listeners."""
from __future__ import annotations

import argparse
import errno
import json
from pathlib import Path
import socket
import sys
import threading

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import Peer
from scripts.validate_web_bridge import _recv_envelope, _send_envelope, _ws_connect
from server.server.app import ServerApplication
from server.server.control_plane import ThreadedControlPlaneServer
from server.server.web_bridge import WebBridgeServer


def login(server, kind: str) -> None:
    address = server.server_address
    worker = threading.Thread(target=server.serve_forever, daemon=True)
    worker.start()
    try:
        if kind == "tcp":
            with Peer(address) as peer:
                peer.login("alice")
        else:
            with _ws_connect(*address) as connection:
                _send_envelope(connection, {
                    "type": "login_request", "correlation_id": "owned-listener-login",
                    "payload": {"username": "alice", "password": "alice_pw",
                                "device_id": "owned-listener-web"},
                })
                response = _recv_envelope(connection)
                assert response["type"] == "login_response", response.get("type")
                assert response["payload"]["user_id"] == "u_alice"
                assert response["payload"]["session_id"]
    finally:
        server.shutdown()
        worker.join(5)
        assert not worker.is_alive(), "Owned listener did not stop"


def refused(factory) -> int:
    try:
        competing = factory()
    except OSError as error:
        assert error.errno in (errno.EADDRINUSE, errno.EACCES, 10013, 10048), error
        return error.errno
    else:
        competing.close() if isinstance(competing, socket.socket) else competing.server_close()
        raise AssertionError("A competing listener bound the active service endpoint")


def raw_listener(address):
    connection = socket.socket()
    try:
        connection.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        connection.bind(address)
        connection.listen()
    except BaseException:
        connection.close()
        raise
    return connection


def verify(evidence: Path) -> dict:
    evidence.mkdir(parents=True, exist_ok=False)
    app = ServerApplication(attachment_dir=str(evidence / "blobs"))
    rows = []
    for kind, server_type in (("tcp", ThreadedControlPlaneServer), ("web", WebBridgeServer)):
        with server_type(("127.0.0.1", 0), app) as first:
            address = first.server_address
            errors = [refused(lambda other=other: other(address, app))
                      for other in (ThreadedControlPlaneServer, WebBridgeServer)]
            errors.append(refused(lambda: raw_listener(address)))
            login(first, kind)
        with server_type(address, app) as restored:
            login(restored, kind)
        for _ in range(12):
            with server_type(address, app):
                pass
        rows.append({"kind": kind, "competing_bind_errnos": errors,
            "authenticated_api_before_and_after_rebind": True, "rapid_rebinds": 12})
    return {"passed": True, "platform": sys.platform, "rows": rows,
        "validation_type": "real-product-path",
        "boundary": "Owned loopback production TCP/WebSocket server classes and real login APIs. Tests live endpoint ownership and same-endpoint restart; no external service, global socket setting, foreign platform or full-stage inference."}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    arguments = parser.parse_args()
    result = verify(arguments.evidence_dir.resolve())
    (arguments.evidence_dir / "verification.json").write_text(
        json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print("Service TCP/WebSocket listener ownership and restart checks passed")


if __name__ == "__main__":
    main()
