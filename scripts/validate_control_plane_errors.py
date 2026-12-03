"""Verify correlated TCP errors, recovery and bounded opt-in RPC diagnostics."""
from __future__ import annotations

import argparse
from contextlib import redirect_stderr
import io
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.validate_connection_resume import local_server
from server.server.app import ServerApplication


PRIVATE_CANARY = "owned_private_payload_canary"


def request(correlation: object) -> dict:
    return {
        "type": "login_request", "correlation_id": correlation, "sequence": 1,
        "actor_user_id": PRIVATE_CANARY, "session_id": PRIVATE_CANARY,
        "payload": {"username": "alice", "password": PRIVATE_CANARY},
    }


def exchange(stream, frame: object, *, encoded: bool = False) -> dict:
    data = frame if encoded else json.dumps(frame).encode("utf-8")
    stream.write(data + b"\n")
    stream.flush()
    line = stream.readline(1024 * 1024)
    assert line and line.endswith(b"\n"), "Owned TCP error boundary lost its response"
    return json.loads(line)


def verify_boundary(diagnostics: bool) -> None:
    app = ServerApplication()
    output = io.StringIO()
    with patch.dict(os.environ, {"TELEGRAM_RPC_DIAGNOSTICS": "1" if diagnostics else "0"}), \
            redirect_stderr(output), local_server(app) as address:
        with socket.create_connection(address, timeout=5) as connection, connection.makefile("rwb") as stream:
            with patch.object(app, "dispatch", side_effect=RuntimeError(PRIVATE_CANARY)):
                for correlation in ("rpc_1", "rpc_owned_exception", "rpc_unicode_恢复", "rpc_1\nuntrusted", "push_u_bob",
                                    "", None, 23, [], {}, "bad\0id", "x" * 257):
                    response = exchange(stream, request(correlation))
                    expected = (correlation if isinstance(correlation, str) and correlation
                                and len(correlation) <= 256 and "\0" not in correlation
                                else "corr_transport_error")
                    assert response["correlation_id"] == expected, "Unexpected failure lost its RPC correlation"
                    assert response["type"] == "error" and response["payload"]["code"] == "unknown"
                    assert PRIVATE_CANARY not in json.dumps(response), "Internal failure or credentials were echoed"
                untrusted = request("rpc_before_malformed")
                untrusted["type"] = PRIVATE_CANARY
                response = exchange(stream, untrusted)
                assert response["correlation_id"] == "rpc_before_malformed"
                response = exchange(stream, b"{invalid-json", encoded=True)
                assert response["correlation_id"] == "corr_transport_error", "Malformed input reused the prior RPC"
                response = exchange(stream, b"\xff", encoded=True)
                assert response["correlation_id"] == "corr_transport_error"
                response = exchange(stream, ["not", "an", "envelope"])
                assert response["correlation_id"] == "corr_transport_error"
            login = request("rpc_after_error")
            login.update(actor_user_id="", session_id="")
            login["payload"] = {"username": "alice", "password": "alice_pw", "device_id": "error-boundary"}
            response = exchange(stream, login)
            assert response["type"] == "login_response" and response["correlation_id"] == "rpc_after_error", \
                "The same TCP connection did not recover after unexpected and malformed requests"
    text = output.getvalue()
    assert PRIVATE_CANARY not in text and "alice_pw" not in text
    prefix = "[control-plane-rpc] "
    if diagnostics:
        lines = text.splitlines()
        assert lines and all(line.startswith(prefix) and len(line) < 600 for line in lines)
        events = [json.loads(line[len(prefix):]) for line in lines]
        assert {"dispatch_enter", "dispatch_exception", "dispatch_exit", "enqueued"}.issubset(
            event["phase"] for event in events)
        allowed = {"phase", "operation", "correlation", "error_type", "elapsed_ms", "byte_count"}
        assert all(set(event).issubset(allowed) for event in events)
        assert any(event["correlation"] == "<opaque>" for event in events), "Opaque labels were not masked"
        assert any(event["correlation"] == "<push>" for event in events) and "push_u_bob" not in text
        assert any(event["correlation"] == "rpc_1" for event in events)
    else:
        assert prefix not in text, "Normal server operation emitted opt-in RPC diagnostics"
    print(f"[ok] actual TCP correlated errors, malformed/consecutive input and recovery; diagnostics={diagnostics}")


def verify_trace_sink_failure() -> None:
    class ClosedSink(io.StringIO):
        def write(self, text):
            raise OSError(PRIVATE_CANARY)

    app = ServerApplication()
    with patch.dict(os.environ, {"TELEGRAM_RPC_DIAGNOSTICS": "1"}), \
            redirect_stderr(ClosedSink()), local_server(app) as address:
        with socket.create_connection(address, timeout=5) as connection, connection.makefile("rwb") as stream:
            login = request("rpc_1")
            login.update(actor_user_id="", session_id="")
            login["payload"] = {"username": "alice", "password": "alice_pw", "device_id": "closed-sink"}
            assert exchange(stream, login)["type"] == "login_response"
    print("[ok] failed diagnostic sink did not fail a valid TCP request")


def verify_sdk(binary: Path, diagnostics: bool) -> None:
    app = ServerApplication()
    output = io.StringIO()
    with patch.dict(os.environ, {"TELEGRAM_RPC_DIAGNOSTICS": "1" if diagnostics else "0"}), \
            redirect_stderr(output), local_server(app) as address, \
            patch.object(app, "dispatch", side_effect=RuntimeError(PRIVATE_CANARY)):
        environment = os.environ.copy()
        environment["TELEGRAM_BUSINESS_HOURS_DIAGNOSTICS"] = "0"
        result = subprocess.run([
            str(binary.resolve()), "--host", address[0], "--port", str(address[1]),
            "--user", "alice", "--password", "alice_pw", "--device", "error-boundary-sdk",
            "--heartbeat", "0",
        ], input="", text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            env=environment, timeout=10)
    assert result.returncode == 1 and "login failed: unknown" in result.stdout, \
        "Actual SDK did not consume the correlated unknown error"
    assert "transport_error" not in result.stdout
    assert PRIVATE_CANARY not in result.stdout + output.getvalue() and "alice_pw" not in result.stdout
    if diagnostics:
        assert "[rpc] operation=login_request correlation=rpc_1" in result.stdout
        assert "response=error code=unknown" in result.stdout
    else:
        assert "[rpc]" not in result.stdout
    print(f"[ok] actual Qt-free SDK received unknown instead of transport_error; diagnostics={diagnostics}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, help="Built portable app_chat for actual SDK checks")
    args = parser.parse_args()
    if args.binary is not None and not args.binary.is_file():
        parser.error("--binary must be a built app_chat executable")
    for enabled in (False, True):
        verify_boundary(enabled)
        if args.binary is not None:
            verify_sdk(args.binary, enabled)
    verify_trace_sink_failure()
    if args.binary is None:
        print("UNVERIFIED C++ SDK: provide --binary app_chat; TCP boundary checks above are real")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
