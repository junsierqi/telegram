"""Verify Qt-free configured routes against owned relays and real durable Python services."""
from __future__ import annotations

import argparse
import base64
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import select
import socket
import socketserver
import subprocess
import sys
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts import validate_server_entrypoint as entrypoint
from scripts.validate_portable_tls import actual_service, certificates
from server.server.app import ServerApplication


def exact(stream: socket.socket, size: int) -> bytes:
    data = b""
    while len(data) < size:
        part = stream.recv(size - len(data))
        if not part:
            raise EOFError("Owned protocol fixture ended")
        data += part
    return data


class Relay(socketserver.BaseRequestHandler):
    def reply(self, data: bytes) -> None:
        if "fragment" in self.server.mode:
            for byte in data:
                self.request.sendall(bytes([byte]))
                time.sleep(0.001)
        else:
            self.request.sendall(data)

    def socks(self) -> bool:
        greeting = exact(self.request, 3)
        assert greeting[:2] == b"\x05\x01"
        method = 2 if self.server.auth else 0
        assert greeting[2] == method
        if "hold" in self.server.mode:
            self.server.stopping.wait(4)
            return False
        if "version" in self.server.mode:
            self.reply(b"\x04\x00")
            return False
        self.reply(bytes([5, method]))
        if self.server.auth:
            assert exact(self.request, 1) == b"\x01"
            username = exact(self.request, exact(self.request, 1)[0])
            password = exact(self.request, exact(self.request, 1)[0])
            assert username == b"owned-user" and password == b"owned-password"
            self.reply(b"\x01\x01" if "reject-auth" in self.server.mode else b"\x01\x00")
            if "reject-auth" in self.server.mode:
                return False
        header = exact(self.request, 4)
        assert header[:3] == b"\x05\x01\x00"
        if header[3] == 1:
            destination = socket.inet_ntop(socket.AF_INET, exact(self.request, 4))
        elif header[3] == 4:
            destination = socket.inet_ntop(socket.AF_INET6, exact(self.request, 16))
        else:
            assert header[3] == 3
            destination = exact(self.request, exact(self.request, 1)[0]).decode("ascii")
        port = int.from_bytes(exact(self.request, 2), "big")
        assert destination == self.server.target_host and port == self.server.target[1]
        self.server.target_observed += 1
        if "refuse" in self.server.mode:
            self.reply(b"\x05\x05\x00\x01\x00\x00\x00\x00\x00\x00")
            return False
        if "truncated" in self.server.mode:
            self.reply(b"\x05\x00\x00\x01\x7f")
            return False
        self.reply(b"\x05\x00\x00\x03\x03own\x00\x00")
        return True

    def http(self) -> bool:
        headers = b""
        while not headers.endswith(b"\r\n\r\n") and len(headers) < 16384:
            headers += exact(self.request, 1)
        authority = f"{'[' + self.server.target_host + ']' if ':' in self.server.target_host else self.server.target_host}:{self.server.target[1]}".encode("ascii")
        assert headers.startswith(b"CONNECT " + authority + b" HTTP/1.1\r\n")
        assert b"\r\nHost: " + authority + b"\r\n" in headers
        if self.server.auth:
            expected = base64.b64encode(b"owned-user:owned-password")
            assert b"\r\nProxy-Authorization: Basic " + expected + b"\r\n" in headers
        self.server.target_observed += 1
        if "hold" in self.server.mode:
            self.server.stopping.wait(4)
            return False
        if "reject-auth" in self.server.mode:
            self.reply(b"HTTP/1.1 407 Proxy Authentication Required\r\n\r\n")
            return False
        if "malformed" in self.server.mode:
            self.reply(b"HTTP/1.1 200 OK\r\nInvalid header\r\n\r\n")
            return False
        if "oversized" in self.server.mode:
            self.reply(b"HTTP/1.1 200 OK\r\nX-Owned: " + b"x" * 16384 + b"\r\n\r\n")
            return False
        if "truncated" in self.server.mode:
            self.reply(b"HTTP/1.1 200")
            return False
        if "interim" in self.server.mode:
            self.reply(b"HTTP/1.1 100 Continue\r\n\r\n")
        self.reply(b"HTTP/1.1 201 Connected\r\nContent-Length: 999\r\nTransfer-Encoding: chunked\r\n\r\n")
        return True

    def handle(self) -> None:
        self.request.settimeout(5)
        try:
            accepted = self.server.mode == "direct" or (
                self.socks() if self.server.mode.startswith("socks") else self.http()
            )
            if not accepted:
                return
            with socket.create_connection(self.server.target, timeout=3) as origin:
                self.server.origin_connections += 1
                while not self.server.stopping.is_set():
                    ready, _, _ = select.select([self.request, origin], [], [], .1)
                    if not ready:
                        continue
                    for source in ready:
                        data = source.recv(4096)
                        if not data:
                            return
                        (origin if source is self.request else self.request).sendall(data)
        except (OSError, EOFError):
            return
        except Exception as error:
            self.server.errors.append(type(error).__name__)


@contextmanager
def relay(target: tuple[str, int], mode: str, auth: bool = False,
          target_host: str = "127.0.0.1", ipv6: bool = False):
    class Server(socketserver.ThreadingTCPServer):
        address_family = socket.AF_INET6 if ipv6 else socket.AF_INET
        daemon_threads = False

    with Server(("::1" if ipv6 else "127.0.0.1", 0), Relay) as server:
        server.mode = mode
        server.auth = auth
        server.target = target
        server.target_host = target_host
        server.target_observed = 0
        server.origin_connections = 0
        server.errors = []
        server.stopping = threading.Event()
        worker = threading.Thread(target=server.serve_forever, kwargs={"poll_interval": .02})
        worker.start()
        try:
            yield server
        finally:
            server.stopping.set()
            server.shutdown()
            worker.join(timeout=5)
            assert not worker.is_alive(), "Owned relay accept loop did not stop"
    assert not server.errors, "Owned proxy protocol fixture failed: " + str(server.errors)


def run_client(binary: Path, evidence: Path, label: str, arguments: list[str],
               environment: dict[str, str]) -> dict:
    command = [str(binary), *arguments]
    try:
        result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                                text=True, encoding="utf-8", errors="replace", timeout=60)
    except subprocess.TimeoutExpired:
        (evidence / (label + "-status.json")).write_text(
            json.dumps({"passed": False, "timed_out": True}) + "\n", encoding="utf-8")
        raise
    (evidence / (label + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
    mode = arguments[arguments.index("--case") + 1]
    row = {"name": label, "case": mode, "return_code": result.returncode,
           "marker_present": "proxy Core " + mode + " ok" in result.stdout}
    row["passed"] = result.returncode == 0 and row["marker_present"]
    (evidence / (label + "-status.json")).write_text(
        json.dumps(row, indent=2) + "\n", encoding="utf-8")
    assert row["passed"], "Configured Core case failed; see " + label + ".log"
    print("[ok ] configured Core", label, flush=True)
    return row


def route_arguments(server, address: tuple[str, int], mode: str, marker: Path,
                    tls: bool = False, insecure: bool = False) -> list[str]:
    arguments = ["--route", "socks5" if server.mode.startswith("socks") else "http",
                 "--proxy-host", server.server_address[0],
                 "--proxy-port", str(server.server_address[1]),
                 "--host", server.target_host, "--port", str(address[1]),
                 "--case", mode, "--marker", str(marker)]
    if server.auth:
        arguments.append("--auth")
    if server.address_family == socket.AF_INET6:
        arguments.append("--ipv6")
    if tls:
        arguments += ["--tls", "--tls-name", "localhost"]
    if insecure:
        arguments.append("--insecure")
    return arguments


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    binary = args.binary.resolve()
    if not binary.is_file():
        parser.error("Configured Core test executable does not exist")
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    environment = dict(os.environ)
    rows = [run_client(binary, evidence, "configuration", ["--case", "configuration"], environment)]
    processes = []
    ipv6 = {"available": False, "reason": ""}
    try:
        with socket.socket(socket.AF_INET6) as probe:
            probe.bind(("::1", 0))
        ipv6["available"] = True
    except OSError as error:
        ipv6["reason"] = type(error).__name__
    tls_files = certificates(evidence / "owned-certificate")
    try:
        for storage in ("json", "sqlite"):
            for route in ("socks", "http"):
                for tls in (False, True):
                    label = storage + "-" + route + ("-tls" if tls else "-plain")
                    root = evidence / (label + "-service")
                    root.mkdir()
                    marker = evidence / (label + "-attachment.txt")
                    context = (lambda name: actual_service(root, evidence, name, storage, tls_files)) \
                        if tls else (lambda name: entrypoint.cli_server(root, evidence, name, storage, None))
                    trust = {**environment, "SSL_CERT_FILE": str(tls_files[0])}
                    # Schannel uses the OS trust store. The owned self-signed positive is explicitly insecure.
                    insecure = tls and sys.platform == "win32"
                    with context(label + "-first") as (child, address):
                        processes.append(child.pid)
                        with relay(address, route + "-auth-fragment-interim", True,
                                   "owned-service.invalid") as server:
                            if insecure:
                                rows.append(run_client(binary, evidence, label + "-untrusted",
                                    route_arguments(server, address, "reject", marker, True), trust))
                            rows.append(run_client(binary, evidence, label + "-write",
                                route_arguments(server, address, "write", marker, tls, insecure), trust))
                            rows.append(run_client(binary, evidence, label + "-lifecycle",
                                route_arguments(server, address, "lifecycle", marker, tls, insecure), trust))
                            assert server.origin_connections >= 4
                    assert child.poll() is not None
                    options = {"db_file": str(root / "state.sqlite3")} if storage == "sqlite" else {
                        "state_file": str(root / "state.json")}
                    restored = ServerApplication(attachment_dir=str(root / "blobs"), **options)
                    assert any(message.get("text") == "Owned configured proxy message"
                               for message in restored.state.conversations["conv_alice_bob"].messages)
                    del restored
                    with context(label + "-cold") as (cold, address):
                        processes.append(cold.pid)
                        with relay(address, route) as server:
                            rows.append(run_client(binary, evidence, label + "-read",
                                route_arguments(server, address, "read", marker, tls, insecure), trust))
                            assert server.origin_connections == 1
                    assert cold.poll() is not None
        root = evidence / "negative-service"
        root.mkdir()
        with entrypoint.cli_server(root, evidence, "negative-service", "sqlite", None) as (child, address):
            processes.append(child.pid)
            for mode, auth in (("socks-reject-auth", True), ("socks-version", False),
                               ("socks-refuse", False), ("socks-truncated", False),
                               ("socks-hold", False), ("http-reject-auth", True),
                               ("http-malformed", False), ("http-oversized", False),
                               ("http-truncated", False), ("http-hold", False)):
                with relay(address, mode, auth) as server:
                    rows.append(run_client(binary, evidence, mode,
                        route_arguments(server, address, "reject", evidence / "unused"), environment))
                    assert server.origin_connections == 0, "Rejected route reached the origin"
            rows.append(run_client(binary, evidence, "direct-ipv6-preference-ipv4",
                ["--route", "direct", "--host", "127.0.0.1", "--port", str(address[1]),
                 "--ipv6", "--case", "write", "--marker", str(evidence / "direct-ipv4.txt")],
                environment))
            if ipv6["available"]:
                # An owned IPv6 endpoint forwards unchanged application bytes to the real service.
                with relay(address, "direct", target_host="::1", ipv6=True) as server:
                    rows.append(run_client(binary, evidence, "direct-ipv6-endpoint",
                        ["--route", "direct", "--host", "::1", "--port",
                         str(server.server_address[1]), "--ipv6", "--case", "write",
                         "--marker", str(evidence / "direct-ipv6.txt")], environment))
                    assert server.origin_connections == 2
                # Reserve the matching IPv6 port without listening. A refusal belongs to this
                # fixture, and the successful localhost route must reach the IPv4 CLI listener.
                with socket.socket(socket.AF_INET6) as refused:
                    refused.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 1)
                    try:
                        refused.bind(("::1", address[1]))
                    except OSError as error:
                        ipv6["fallback_control_unavailable"] = type(error).__name__
                    else:
                        resolved = socket.getaddrinfo("localhost", address[1], socket.AF_UNSPEC,
                                                      socket.SOCK_STREAM, socket.IPPROTO_TCP)
                        assert all(item[4][0] in {"127.0.0.1", "::1"} for item in resolved)
                        ipv6["localhost_families"] = sorted({int(item[0]) for item in resolved})
                        rows.append(run_client(binary, evidence, "direct-localhost-fallback",
                            ["--route", "direct", "--host", "localhost", "--port", str(address[1]),
                             "--ipv6", "--case", "write", "--marker",
                             str(evidence / "direct-fallback.txt")], environment))
                for route in ("socks", "http"):
                    with relay(address, route, target_host="::1", ipv6=True) as server:
                        rows.append(run_client(binary, evidence, route + "-ipv6",
                            route_arguments(server, address, "write", evidence / (route + "-ipv6.txt")),
                            environment))
                        assert server.origin_connections == 2
        proof = {"passed": True, "platform": sys.platform, "cases": rows, "ipv6": ipv6,
                 "service_pids": processes, "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
                 "windows_tls_positive_explicit_insecure": sys.platform == "win32",
                 "boundary": "Actual Core SDK through owned loopback SOCKS/CONNECT relays to real Python "
                             "CLI JSON/SQLite service and cold reload. Protocol negatives are fixtures. "
                             "IPv6 relay endpoint and encoded target use an IPv4 origin; this does not "
                             "claim an IPv6 service listener. Desktop UI/system proxy and stages pending."}
        (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n", encoding="utf-8")
        return 0
    finally:
        tls_files[1].unlink(missing_ok=True)


if __name__ == "__main__":
    raise SystemExit(main())
