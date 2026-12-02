from __future__ import annotations

import json
import socket
import socketserver
import ssl
from typing import Any

from .app import ServerApplication
from .outbound_queue import OutboundQueue
from .protocol import ErrorCode, ErrorResponsePayload, MessageType, ServiceError, make_response


class _ControlPlaneHandler(socketserver.StreamRequestHandler):
    def handle(self) -> None:
        app: ServerApplication = self.server.app  # type: ignore[attr-defined]

        def abort() -> None:
            try:
                self.connection.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

        def write_frame(frame: bytes) -> None:
            self.wfile.write(frame)
            self.wfile.flush()

        outbox = OutboundQueue(write_frame, abort)

        def writer(envelope: dict[str, Any]) -> None:
            # Preserve UTF-8 framing and FIFO ordering for replies and pushes.
            outbox.submit((json.dumps(envelope, ensure_ascii=False) + "\n").encode("utf-8"))

        registered_session_id: str | None = None

        try:
            while True:
                raw_line = self.rfile.readline()
                if not raw_line:
                    return

                business_replies = []
                try:
                    message = json.loads(raw_line.decode("utf-8"))
                    response = app.dispatch(message, business_replies=business_replies)
                except Exception as exc:  # pragma: no cover - debug path
                    response = make_response(
                        MessageType.ERROR,
                        correlation_id="corr_transport_error",
                        payload=ErrorResponsePayload(
                            code=ErrorCode.UNKNOWN.value,
                            message=str(exc),
                        ),
                    ).to_dict()

                # Successful authenticated requests can resume an existing
                # credential without logging in again. Error envelopes echo
                # untrusted request metadata and must never acquire a route.
                session_id = response.get("session_id")
                actor_user_id = response.get("actor_user_id")
                if (
                    response.get("type") != MessageType.ERROR.value
                    and isinstance(session_id, str) and session_id
                    and isinstance(actor_user_id, str) and actor_user_id
                    and session_id != registered_session_id
                ):
                    with app._access_state():
                        try:
                            session = app.auth_service.resolve_session(session_id)
                        except ServiceError:
                            # Successful deletion may already have invalidated
                            # this credential by the time the request returns.
                            pass
                        else:
                            if session.user_id == actor_user_id:
                                if registered_session_id is not None:
                                    app.connection_registry.unregister(registered_session_id, writer)
                                app.connection_registry.register(session_id, writer)
                                registered_session_id = session_id

                try:
                    writer(response)
                finally:
                    # The customer's send acknowledgement precedes the automatic responses on this socket.
                    app.publish_business_replies(business_replies)
        except OSError:
            # Peer disconnects and a failed/overloaded outbox close this socket.
            pass
        finally:
            if registered_session_id is not None:
                app.connection_registry.unregister(registered_session_id, writer)
            outbox.close(drain=not outbox.failed)


class ThreadedControlPlaneServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(
        self,
        server_address: tuple[str, int],
        app: ServerApplication,
        *,
        tls_cert_file: str | None = None,
        tls_key_file: str | None = None,
    ) -> None:
        if bool(tls_cert_file) != bool(tls_key_file):
            raise ValueError("tls_cert_file and tls_key_file must be configured together")
        context: ssl.SSLContext | None = None
        if tls_cert_file and tls_key_file:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(certfile=tls_cert_file, keyfile=tls_key_file)
        super().__init__(server_address, _ControlPlaneHandler)
        self.app = app
        self._ssl_context = context
        self.tls_enabled = context is not None

    def process_request_thread(self, request: Any, client_address: Any) -> None:
        if self._ssl_context is not None:
            try:
                timeout = request.gettimeout()
                request.settimeout(5.0)
                request = self._ssl_context.wrap_socket(request, server_side=True)
                request.settimeout(timeout)
            except OSError:
                # An incomplete or invalid handshake belongs to this connection,
                # never to the accept loop or an authenticated service session.
                request.close()
                return
        super().process_request_thread(request, client_address)

    def service_actions(self) -> None:
        self.app.maintain()


def serve_tcp(
    host: str,
    port: int,
    state_file: str | None = None,
    *,
    app: ServerApplication | None = None,
    db_file: str | None = None,
    pg_dsn: str | None = None,
    attachment_dir: str | None = None,
    tls_cert_file: str | None = None,
    tls_key_file: str | None = None,
) -> None:
    if app is None:
        app = ServerApplication(
            state_file=state_file,
            db_file=db_file,
            pg_dsn=pg_dsn,
            attachment_dir=attachment_dir,
        )
    print("[server] control plane starting")
    print(f"[server] listening on {host}:{port}")
    print(f"[server] tls={'enabled' if tls_cert_file else 'disabled'}")
    print(f"[server] {app.auth_service.describe()}")
    print(f"[server] {app.chat_service.describe()}")
    print(f"[server] {app.presence_service.describe()}")
    print(f"[server] {app.remote_session_service.describe()}")

    with ThreadedControlPlaneServer(
        (host, port),
        app,
        tls_cert_file=tls_cert_file,
        tls_key_file=tls_key_file,
    ) as server:
        server.serve_forever()
