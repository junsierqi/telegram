"""Run the Qt-free OpenSSL client against owned real Python TLS services."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import socket
import socketserver
import ssl
import subprocess
import sys
import threading
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.generate_tls_dev_cert import generate_self_signed_cert
from scripts import validate_server_entrypoint as entrypoint
from server.server.app import ServerApplication


def certificates(root: Path) -> tuple[Path, Path]:
    root.mkdir(parents=True)
    certificate, key = generate_self_signed_cert(
        cert_file=root / "server.pem", key_file=root / "server-key.pem",
    )
    key.chmod(0o600)
    return certificate.resolve(), key.resolve()


@contextmanager
def actual_service(root: Path, evidence: Path, name: str, storage: str,
                   tls_files: tuple[Path, Path]):
    root.mkdir(parents=True, exist_ok=True)
    original = entrypoint.cli_command

    def command(path: Path, backend: str, port: int = 0) -> list[str]:
        return original(path, backend, port) + [
            "--tls-cert-file", str(tls_files[0]), "--tls-key-file", str(tls_files[1]),
        ]

    with patch.object(entrypoint, "cli_command", command), entrypoint.cli_server(
        root, evidence, name, storage, None,
    ) as owned:
        yield owned


@contextmanager
def listener(mode: str, tls_files: tuple[Path, Path]):
    """Bounded loopback-only negative/lifecycle fixture; no application-service claim."""
    stopping = threading.Event()
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(str(tls_files[0]), str(tls_files[1]))

    class Handler(socketserver.BaseRequestHandler):
        def handle(self) -> None:
            self.request.settimeout(5)
            try:
                if mode == "plaintext":
                    self.request.sendall(b"Owned plaintext fixture\n")
                    return
                if mode == "handshake-timeout":
                    stopping.wait(15)
                    return
                self.request.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
                with context.wrap_socket(self.request, server_side=True) as connection:
                    if mode == "idle-close":
                        stopping.wait(.1)
                    else:
                        # Intentionally never read application bytes: exercise sender backpressure.
                        stopping.wait(15)
                    connection.close()
            except (ConnectionError, ssl.SSLError, TimeoutError):
                # Rejection/disconnect is the expected behavior of these owned peers.
                pass

    class Server(socketserver.ThreadingTCPServer):
        # server_close joins this fixture's handlers after stopping wakes them.
        daemon_threads = False

    with Server(("127.0.0.1", 0), Handler) as server:
        serving = threading.Thread(target=server.serve_forever)
        serving.start()
        try:
            yield server.server_address
        finally:
            stopping.set()
            server.shutdown()
            serving.join(timeout=5)
            assert not serving.is_alive(), "Owned TLS fixture accept loop did not stop"


def run_client(binary: Path, evidence: Path, label: str, address: tuple[str, int],
               name: str, mode: str, environment: dict[str, str], marker: Path | None = None) -> dict:
    command = [str(binary), address[0], str(address[1]), name, mode]
    if marker is not None:
        command.append(str(marker))
    try:
        result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                                text=True, encoding="utf-8", errors="replace", timeout=60)
    except subprocess.TimeoutExpired as error:
        output = "".join(value.decode("utf-8", errors="replace") if isinstance(value, bytes)
                         else value or "" for value in (error.stdout, error.stderr))
        (evidence / (label + ".log")).write_text(output, encoding="utf-8")
        (evidence / (label + "-status.json")).write_text(json.dumps({
            "name": label, "mode": mode, "timed_out": True, "timeout_seconds": 60,
            "return_code": None, "passed": False,
        }, indent=2) + "\n")
        raise
    (evidence / (label + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
    markers = {
        "exercise": "portable TLS auth permission large-frame push concurrency reconnect ok",
        "reopen": "portable TLS durable restart ok",
        "reject": "portable TLS rejection ok",
        "invalid-verify": "portable TLS rejection ok",
        "cancel": "portable TLS pending write cancellation ok",
    }
    expected = markers.get(mode, "portable TLS connection lifecycle ok")
    row = {"name": label, "mode": mode, "return_code": result.returncode,
           "marker": expected, "marker_present": expected in result.stdout}
    (evidence / (label + "-status.json")).write_text(json.dumps(row, indent=2) + "\n")
    assert result.returncode == 0 and row["marker_present"], f"TLS case failed; see {label}.log"
    print("[ok ] portable TLS", label, flush=True)
    return row


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    if sys.platform not in {"linux", "darwin"}:
        print(f"SKIP_PLATFORM ({sys.platform}) — portable OpenSSL desktop TLS requires Linux/macOS")
        return 0
    binary = args.binary.resolve()
    if not binary.is_file():
        parser.error("Portable TLS executable does not exist")
    evidence = args.evidence_dir.resolve()
    evidence.mkdir(parents=True, exist_ok=False)
    tls_files = certificates(evidence / "owned-certificate")
    other_files = certificates(evidence / "other-certificate")
    environment = {**os.environ, "SSL_CERT_FILE": str(tls_files[0])}
    rows = []
    processes = []
    try:
        for storage in ("json", "sqlite"):
            root = evidence / (storage + "-service")
            marker = evidence / (storage + "-durable-attachment.txt")
            with actual_service(root, evidence, storage + "-first", storage, tls_files) as (child, address):
                processes.append(child.pid)
                rows.append(run_client(binary, evidence, storage + "-exercise", address,
                                       "localhost", "exercise", environment, marker))
                rows.append(run_client(binary, evidence, storage + "-ip", address,
                                       "127.0.0.1", "connect", environment))
                if storage == "json":
                    for label, name, trust, mode in (
                        ("wrong-dns", "wrong-owned.invalid", tls_files[0], "reject"),
                        ("wrong-ip", "127.0.0.2", tls_files[0], "reject"),
                        ("wrong-ca", "localhost", other_files[0], "reject"),
                        ("invalid-verify-mode", "wrong-owned.invalid", other_files[0], "invalid-verify"),
                        ("explicit-insecure", "wrong-owned.invalid", other_files[0], "insecure"),
                    ):
                        rows.append(run_client(binary, evidence, label, address, name, mode,
                                               {**environment, "SSL_CERT_FILE": str(trust)}))
            assert child.poll() is not None
            options = {"db_file": str(root / "state.sqlite3")} if storage == "sqlite" else {
                "state_file": str(root / "state.json"),
            }
            restored = ServerApplication(attachment_dir=str(root / "blobs"), **options)
            assert restored.state.users and restored.state.sessions
            assert any(message.get("text") == "Owned verified portable TLS message"
                       for message in restored.state.conversations["conv_alice_bob"].messages)
            with actual_service(root, evidence, storage + "-restarted", storage, tls_files) as (restarted, address):
                assert restarted.pid != child.pid
                processes.append(restarted.pid)
                rows.append(run_client(binary, evidence, storage + "-reopen", address,
                                       "localhost", "reopen", environment, marker))
            assert restarted.poll() is not None
        for mode in ("plaintext", "handshake-timeout", "idle-close", "cancel"):
            with listener(mode, tls_files) as address:
                rows.append(run_client(binary, evidence, mode, address, "localhost",
                                       "reject" if mode in {"plaintext", "handshake-timeout"} else mode,
                                       environment))
        proof = {"passed": True, "platform": sys.platform, "cases": rows,
                 "service_pids": processes, "distinct_service_processes": len(set(processes)) == 4,
                 "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
                 "boundary": "Actual Qt-free Core/OpenSSL and Python CLI TLS with JSON/SQLite, "
                             "permission and durable restart. Negative/backpressure peers are owned "
                             "fixtures. Native UI, other platforms and full stages require separate evidence."}
        (evidence / "verification.json").write_text(json.dumps(proof, indent=2) + "\n")
        return 0
    finally:
        for _, key in (tls_files, other_files):
            key.unlink(missing_ok=True)


if __name__ == "__main__":
    raise SystemExit(main())
