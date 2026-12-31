"""Exercise device proxy policy and actual desktop UI against owned durable services."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts._desktop_runtime import require_qt_core
from scripts.validate_proxy_transport import relay
from scripts.validate_server_entrypoint import cli_server


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def component_program(binary: Path, explicit: Path | None) -> Path:
    if explicit is not None:
        assert explicit.is_file(), "Explicit desktop proxy component program is missing"
        return explicit.resolve()
    filename = "desktop_proxy_connections_test" + (".exe" if sys.platform == "win32" else "")
    candidates = [binary.parent / filename]
    if sys.platform == "darwin" and binary.parent.name == "MacOS":
        candidates.append(binary.parent.parent.parent.parent / filename)
    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()
    raise AssertionError("Build desktop_proxy_connections_test beside the selected desktop program")


def run(args: argparse.Namespace, output: Path) -> None:
    binary = args.binary.resolve()
    component = component_program(binary, args.component_binary)
    sources = {
        "client/src/app_desktop/main.cpp",
        "client/src/app_desktop/accounts/authentication_controller.cpp",
        "client/src/app_desktop/localization/intro_language_suggestion_controller.cpp",
        "client/cmake/DesktopProxyConnections.cmake",
        "client/cmake/DesktopApplication.cmake",
        "client/cmake/DesktopAccountSessions.cmake",
    }
    sources.update(str(path.relative_to(ROOT)).replace("\\", "/")
                   for directory, pattern in ((ROOT / "client/src/app_desktop/proxy", "*.*"),
                                              (ROOT / "client/src/app_desktop/tests", "proxy*.*"))
                   for path in directory.glob(pattern) if path.suffix in (".h", ".cpp"))
    hashes = {name: digest(ROOT / name) for name in sorted(sources)}
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns for name in sources), (
        "Rebuild the selected desktop binary from current proxy integration inputs"
    )
    native_sources = list((ROOT / "client/src/app_desktop/proxy").glob("*.*"))
    assert all(path.stat().st_mtime_ns <= component.stat().st_mtime_ns for path in native_sources), (
        "Rebuild the selected desktop proxy component from current inputs"
    )
    programs = {str(path): digest(path) for path in (binary, component)}
    environment = {key: value for key, value in os.environ.items()
                   if not key.startswith("TELEGRAM_PROXY_FIXTURE_")}
    environment.setdefault("QT_QPA_PLATFORM", "offscreen")
    environment["TELEGRAM_LIKE_THEME"] = args.theme
    if args.qt_bin:
        require_qt_core(args.qt_bin)
        environment["PATH"] = str(args.qt_bin) + os.pathsep + environment.get("PATH", "")
        environment["QT_PLUGIN_PATH"] = str(args.qt_bin.parent / "plugins")
        if sys.platform == "linux":
            environment["LD_LIBRARY_PATH"] = str(args.qt_bin.parent / "lib") + os.pathsep + environment.get("LD_LIBRARY_PATH", "")
    rows = []

    def execute(name: str, command: list[str], env: dict[str, str], timeout: int) -> str:
        started = time.monotonic()
        result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True,
                                encoding="utf-8", errors="replace", timeout=timeout)
        (output / (name + ".log")).write_text(result.stdout + result.stderr, encoding="utf-8")
        rows.append({"name": name, "return_code": result.returncode,
                     "seconds": time.monotonic() - started})
        (output / "progress.json").write_text(json.dumps(rows, indent=2) + "\n", encoding="utf-8")
        print("Desktop proxy", name, result.returncode, flush=True)
        assert result.returncode == 0, name + ": " + result.stdout[-3000:] + result.stderr[-3000:]
        return result.stdout

    execute("component-unit", [str(component), str(output / "unit.ini"), "unit"], environment, 45)
    for mode in ("credential-write", "credential-read", "credential-erase"):
        execute(mode, [str(component), str(output / "cold-device.ini"), mode], environment, 45)
    for storage in ("json", "sqlite"):
        for kind, mode in (("socks5", "socks-auth-fragment"), ("http", "http-auth-fragment-interim")):
            name = storage + "-" + kind
            service = output / (name + "-service")
            service.mkdir()
            settings = output / (name + "-device")
            settings.mkdir()
            with cli_server(service, output, name, storage, None) as (child, address):
                with relay(address, mode, True) as proxy, socket.socket() as unavailable:
                    unavailable.bind(("127.0.0.1", 0))
                    native = execute(name + "-component", [str(component), str(output / (name + ".ini")),
                        "network", str(address[1]), str(proxy.server_address[1]), kind], environment, 60)
                    assert "owned desktop policy probe ok" in native
                    for phase in ("prepare", "cold", "cleanup"):
                        env = {**environment, "TELEGRAM_PROXY_FIXTURE_PORT": str(proxy.server_address[1]),
                               "TELEGRAM_PROXY_FIXTURE_TYPE": kind, "TELEGRAM_PROXY_FIXTURE_PHASE": phase,
                               "TELEGRAM_PROXY_FIXTURE_UNAVAILABLE_PORT": str(unavailable.getsockname()[1])}
                        command = [str(binary), "--ui-proxy-runtime-smoke", "--host", address[0],
                            "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                            "--device", "owned-desktop-proxy", "--cache-file", "",
                            "--smoke-save-dir", str(settings)]
                        text = execute(name + "-" + phase, command, env, args.app_timeout)
                        assert "[ok ] actual desktop proxy UI, Python authority and protected device phase " + phase in text
                        if args.expected_qt_version:
                            expected = args.expected_qt_version
                            assert f"[qt-version] compile={expected} runtime={expected}" in text
                        phase_evidence = output / (name + "-" + phase)
                        phase_evidence.mkdir()
                        for frame in settings.glob("*.png"):
                            shutil.copy2(frame, phase_evidence / frame.name)
                        for configuration in settings.rglob("*.ini"):
                            assert b"owned-password" not in configuration.read_bytes(), (
                                "Proxy password appeared in plaintext device settings"
                            )
                    # Native initial/reconnect (2), UI custom/failure recovery/direct/custom/offline recovery (4),
                    # then separate cold and cleanup desktop processes (1 each).
                    assert proxy.origin_connections == 8, "Actual UI/cold connection count differs from the owned proxy path"
                    rows.append({"name": name + "-proxy-path", "origin_connections": proxy.origin_connections})
            assert child.poll() is not None, "Owned Python service did not stop"
    assert hashes == {name: digest(ROOT / name) for name in hashes}, "Source changed during desktop proxy acceptance"
    assert programs == {name: digest(Path(name)) for name in programs}, "Program changed during desktop proxy acceptance"
    frames = {str(path.relative_to(output)): digest(path) for path in output.rglob("*.png")}
    assert frames, "Actual proxy UI frames were not captured"
    (output / "verification.json").write_text(json.dumps({"passed": True, "source_hashes": hashes,
        "program_hashes": programs, "rows": rows, "frames": frames,
        "boundary": "Owned native policy controls and actual UI configuration, live transitions, protected cold load and deletion with Python JSON/SQLite. Injected OS policy unit cases are fixtures; other platform/full UI/install acceptance remains separate."}, indent=2) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--component-binary", type=Path)
    parser.add_argument("--qt-bin", type=Path)
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--app-timeout", type=int, default=90)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    assert args.binary.is_file(), "Explicit desktop program is missing"
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True, exist_ok=True)
        run(args, args.evidence_dir.resolve())
    else:
        with tempfile.TemporaryDirectory(prefix="telegram-desktop-proxy-") as directory:
            run(args, Path(directory))
    print("Desktop proxy runtime validation passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
