"""Probe owned service readiness publication while its JSON writer is paused."""

from __future__ import annotations

import argparse
import hashlib
import json
import socket
import subprocess
import sys
import time
from pathlib import Path
from unittest.mock import patch


def wait_for(path: Path, process: subprocess.Popen) -> None:
    deadline = time.monotonic() + 15
    while not path.exists() and process.poll() is None and time.monotonic() < deadline:
        time.sleep(0.01)
    assert path.exists() and process.poll() is None, (
        f"Owned fixture did not reach {path.name}"
    )


def slow_service(source: Path, root: Path) -> None:
    sys.path.insert(0, str(source / "scripts"))
    from validate_attachment_download import serve

    original = Path.write_text

    def slow_write(path: Path, text: str, *args, **kwargs) -> int:
        if path.name not in {"ready-prepare.json", "ready-prepare.tmp"}:
            return original(path, text, *args, **kwargs)
        with path.open("w", encoding="utf-8") as stream:
            midpoint = len(text) // 2
            stream.write(text[:midpoint])
            stream.flush()
            original(
                root / "write-entered.json",
                json.dumps({"writer": path.name}),
                encoding="utf-8",
            )
            deadline = time.monotonic() + 15
            while not (root / "write-release").exists() and time.monotonic() < deadline:
                time.sleep(0.01)
            if not (root / "write-release").exists():
                raise TimeoutError("Owned readiness writer release")
            stream.write(text[midpoint:])
        return len(text)

    with patch.object(Path, "write_text", slow_write):
        serve(root, "prepare", False)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--evidence-dir", required=True, type=Path)
    parser.add_argument("--serve-slow", action="store_true")
    args = parser.parse_args()
    source, root = args.source.resolve(), args.evidence_dir.resolve()
    if args.serve_slow:
        slow_service(source, root)
        return 0
    root.mkdir(parents=True, exist_ok=False)
    path = source / "scripts/validate_attachment_download.py"
    before = hashlib.sha256(path.read_bytes()).hexdigest()
    command = [
        sys.executable,
        str(Path(__file__).resolve()),
        "--source",
        str(source),
        "--evidence-dir",
        str(root),
        "--serve-slow",
    ]
    with (root / "service.log").open("w", encoding="utf-8") as output:
        process = subprocess.Popen(
            command, cwd=source, stdout=output, stderr=subprocess.STDOUT
        )
        try:
            wait_for(root / "write-entered.json", process)
            ready = root / "ready-prepare.json"
            visible_during_write = ready.exists()
            invalid_during_write = False
            if visible_during_write:
                try:
                    json.loads(ready.read_text())
                except json.JSONDecodeError:
                    invalid_during_write = True
            (root / "write-release").write_text("release", encoding="utf-8")
            sys.path.insert(0, str(source / "scripts"))
            from validate_attachment_download import read_service_ready

            info = read_service_ready(ready, process, time.monotonic() + 15)
            original_read = Path.read_text
            attempts = 0

            def temporarily_unreadable(path: Path, *args, **kwargs) -> str:
                nonlocal attempts
                if path == ready:
                    attempts += 1
                    if attempts == 1:
                        raise PermissionError("Owned one-shot file-open timing fixture")
                return original_read(path, *args, **kwargs)

            with patch.object(Path, "read_text", temporarily_unreadable):
                assert read_service_ready(ready, process, time.monotonic() + 15) == info
            assert attempts == 2
            malformed = root / "malformed-ready.json"
            malformed.write_text("{", encoding="utf-8")
            try:
                read_service_ready(malformed, process, time.monotonic() + 15)
            except json.JSONDecodeError:
                pass
            else:
                raise AssertionError("Malformed final readiness JSON was accepted or retried")
            try:
                read_service_ready(root / "missing-ready.json", process, time.monotonic())
            except AssertionError:
                pass
            else:
                raise AssertionError("Expired readiness deadline was ignored")
            assert info["pid"] == process.pid
            sys.path.insert(0, str(source))
            from server.server.protocol import MessageType, make_envelope

            message = dict(
                make_envelope(
                    MessageType.LOGIN_REQUEST, correlation_id="ready-probe", sequence=1
                ),
                payload={
                    "username": "alice",
                    "password": "alice_pw",
                    "device_id": "ready-probe",
                },
            )
            with socket.create_connection(
                tuple(info["address"]), timeout=5
            ) as connection:
                connection.sendall((json.dumps(message) + "\n").encode())
                with connection.makefile("rb") as stream:
                    response = json.loads(stream.readline())
            assert response["type"] == "login_response", response.get("type")
            result = {
                "source_sha256": before,
                "visible_during_write": visible_during_write,
                "invalid_during_write": invalid_during_write,
                "real_tcp_login": True,
                "pid": process.pid,
                "expected_atomic": True,
                "permission_retry_attempts": attempts,
                "malformed_json_rejected": True,
                "expired_deadline_rejected": True,
            }
            (root / "result.json").write_text(
                json.dumps(result, indent=2) + "\n", encoding="utf-8"
            )
            assert not visible_during_write, (
                "The consumer can observe incomplete readiness JSON"
            )
            assert before == hashlib.sha256(path.read_bytes()).hexdigest()
        finally:
            (root / "write-release").write_text("release", encoding="utf-8")
            if process.poll() is None:
                process.terminate()
            process.wait(timeout=10)
    print("[ok] owned readiness publication probe and real TCP login")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
