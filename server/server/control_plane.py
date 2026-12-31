from __future__ import annotations

import json
import os
import socket
import socketserver
import ssl
import sys
import time
from contextlib import closing, nullcontext
from typing import Any

from .app import ServerApplication
from .outbound_queue import OutboundQueue
from .protocol import ErrorCode, ErrorResponsePayload, MessageType, ServiceError, make_response


_RPC_OPERATION_TYPES = frozenset(kind.value for kind in MessageType)


def _request_correlation_id(message: object) -> str:
    value = message.get("correlation_id") if isinstance(message, dict) else None
    if isinstance(value, str) and value and len(value) <= 256 and "\0" not in value:
        return value
    return "corr_transport_error"


def _diagnostic_label(value: object) -> str:
    if (isinstance(value, str) and 0 < len(value) <= 96
            and all(character.isascii() and (character.isalnum() or character in "_-") for character in value)):
        return value
    return "<invalid>"


def _diagnostic_correlation(value: object) -> str:
    if value == "corr_transport_error":
        return value
    if isinstance(value, str):
        if value.startswith("rpc_") and 0 < len(value[4:]) <= 20 and value[4:].isascii() and value[4:].isdecimal():
            return value
        if value.startswith("push_"):
            return "<push>"
    return "<opaque>"


def _trace_rpc(enabled: bool, phase: str, message: object = None, **metrics: int | str) -> None:
    if not enabled:
        return
    envelope = message if isinstance(message, dict) else {}
    event = {
        "phase": phase,
        "operation": (envelope.get("type") if isinstance(envelope.get("type"), str)
                      and envelope["type"] in _RPC_OPERATION_TYPES else "<invalid>"),
        "correlation": _diagnostic_correlation(envelope.get("correlation_id")),
        **metrics,
    }
    try:
        sys.stderr.write("[control-plane-rpc] " + json.dumps(event, ensure_ascii=True) + "\n")
    except (OSError, ValueError):
        pass  # A closed diagnostic sink must not fail an otherwise valid RPC.


class _ControlPlaneHandler(socketserver.StreamRequestHandler):
    def handle(self) -> None:
        app: ServerApplication = self.server.app  # type: ignore[attr-defined]
        # Retain WAL state between request transactions without sharing a transaction.
        storage = closing(app.state._connect_sqlite()) if app.state.db_file else nullcontext()
        with storage:
            self._handle_requests()

    def _handle_requests(self) -> None:
        app: ServerApplication = self.server.app  # type: ignore[attr-defined]
        diagnostics = os.environ.get("TELEGRAM_RPC_DIAGNOSTICS") == "1"

        def abort() -> None:
            _trace_rpc(diagnostics, "connection_abort")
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
            frame = (json.dumps(envelope, ensure_ascii=False) + "\n").encode("utf-8")
            outbox.submit(frame)
            _trace_rpc(diagnostics, "enqueued", envelope, byte_count=len(frame))

        registered_session_id: str | None = None

        try:
            while True:
                raw_line = self.rfile.readline()
                if not raw_line:
                    return

                business_replies = []
                message = None
                started = time.monotonic()
                try:
                    message = json.loads(raw_line.decode("utf-8"))
                    _trace_rpc(diagnostics, "dispatch_enter", message)
                    response = app.dispatch(message, business_replies=business_replies)
                except Exception as exc:
                    _trace_rpc(diagnostics, "dispatch_exception", message,
                               error_type=_diagnostic_label(type(exc).__name__))
                    response = make_response(
                        MessageType.ERROR,
                        correlation_id=_request_correlation_id(message),
                        payload=ErrorResponsePayload(
                            code=ErrorCode.UNKNOWN.value,
                            message="The server could not complete this request. Try again.",
                        ),
                    ).to_dict()
                _trace_rpc(diagnostics, "dispatch_exit", response,
                           elapsed_ms=int((time.monotonic() - started) * 1000))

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

    def server_bind(self) -> None:
        if sys.platform == "win32":
            self.allow_reuse_address = False
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        super().server_bind()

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
        print(f"[server] listening on {server.server_address[0]}:{server.server_address[1]}")
        server.serve_forever()
