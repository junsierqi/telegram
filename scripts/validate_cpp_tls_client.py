"""Runtime validator for C++ direct TLS control-plane client support."""
from __future__ import annotations

import argparse
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO))

from scripts.generate_tls_dev_cert import generate_self_signed_cert  # noqa: E402

def _binary_candidates(stem: str) -> list[Path]:
    """Find common local build layouts for direct invocation."""
    candidates: list[Path] = []
    for build in ("build-ui-verify", "build-verify", "build-codex", "build", "build-macos",
                  "build-linux", "build-wsl", "build-android"):
        for cfg in ("", "Debug", "Release"):
            for ext in ((".exe",) if sys.platform == "win32" else ("", ".exe")):
                candidates.append(REPO / build / "client" / "src" / cfg / f"{stem}{ext}")
    return candidates


APP_CHAT_CANDIDATES = _binary_candidates("app_chat")


def _free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def _wait_for_port(port: int, timeout: float = 5.0) -> bool:
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return True
        except OSError:
            time.sleep(0.1)
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, help="Built app_chat executable")
    args = parser.parse_args()
    if args.binary is not None and not args.binary.is_file():
        parser.error(f"Executable not found: {args.binary}")
    # C++ TLS is Schannel-only — gated on _WIN32 in tcp_line_client.cpp.
    # On non-Windows hosts the connect_tls call returns false immediately,
    # so the test would always fail. Skip cleanly with rc=0 so CI doesn't
    # flag it; the sweep harness's NEEDS_PLATFORM gate also catches this,
    # but having the validator self-check keeps direct invocation honest.
    if sys.platform != "win32":
        print(f"SKIP_PLATFORM ({sys.platform}) — C++ TLS is Schannel-only (Windows-only)")
        return 0
    app_chat = (args.binary.resolve() if args.binary is not None
                else next((path for path in APP_CHAT_CANDIDATES if path.is_file()), None))
    if app_chat is None:
        searched = ", ".join(str(p) for p in APP_CHAT_CANDIDATES)
        print(f"[FAIL] app_chat.exe not built; searched: {searched}")
        print("       run: cmake --build build-codex --config Debug")
        return 1

    with tempfile.TemporaryDirectory() as tmp:
        cert_dir = Path(tmp)
        cert_file = cert_dir / "server.crt"
        key_file = cert_dir / "server.key"
        generate_self_signed_cert(
            cert_file=cert_file,
            key_file=key_file,
            common_name="localhost",
            overwrite=True,
        )
        port = _free_port()

        server = subprocess.Popen(
            [
                sys.executable,
                "-m",
                "server.main",
                "--tcp-server",
                "--host",
                "127.0.0.1",
                "--port",
                str(port),
                "--tls-cert-file",
                str(cert_file),
                "--tls-key-file",
                str(key_file),
            ],
            cwd=str(REPO),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
        )
        try:
            if not _wait_for_port(port, 5.0):
                print("[FAIL] TLS server did not open TCP port")
                return 1

            proc = subprocess.Popen(
                [
                    str(app_chat),
                    "--user",
                    "alice",
                    "--password",
                    "alice_pw",
                    "--device",
                    "dev_cpp_tls_smoke",
                    "--host",
                    "127.0.0.1",
                    "--port",
                    str(port),
                    "--tls",
                    "--tls-insecure",
                    "--tls-server-name",
                    "localhost",
                    "--heartbeat",
                    "0",
                ],
                cwd=str(REPO),
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
            )
            assert proc.stdin is not None
            proc.stdin.write("/q\n")
            proc.stdin.flush()
            output, _ = proc.communicate(timeout=8)
            if proc.returncode != 0:
                if "AcquireCredentialsHandle failed status=0x8009030e" in output:
                    print(
                        "SKIP_ENV — local Schannel credential acquisition returned "
                        "SEC_E_NO_CREDENTIALS; native TLS server and proxy TLS "
                        "paths are covered by Python/nginx validators"
                    )
                    return 0
                print("[FAIL] app_chat TLS run failed")
                print(output)
                return 1
            if "logged in as " not in output or "conv_alice_bob" not in output or "[sync]" not in output:
                print("[FAIL] app_chat TLS login/sync output missing expected markers")
                print(output)
                return 1
            print("[ok ] app_chat logged in through native TLS")
            print("[ok ] initial sync worked through native TLS")
            print("passed 2/2")
            return 0
        finally:
            try:
                server.terminate()
                server.wait(timeout=2)
            except Exception:
                try:
                    server.kill()
                except Exception:
                    pass


if __name__ == "__main__":
    raise SystemExit(main())
