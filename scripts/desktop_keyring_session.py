"""Start and stop only an owned disposable Linux desktop CI credential session."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import secrets
import selectors
import shutil
import signal
import subprocess
import sys
import time


def process_identity(pid: int) -> dict | None:
    directory = Path("/proc") / str(pid)
    try:
        fields = (directory / "stat").read_text().rsplit(")", 1)[1].split()
        return {
            "pid": pid,
            "start_ticks": fields[19],
            "executable": str((directory / "exe").resolve(strict=True)),
            "uid": directory.stat().st_uid,
        }
    except (FileNotFoundError, ProcessLookupError):
        return None


def stop_owned(identity: dict) -> None:
    pid = identity["pid"]
    if pid <= 1 or identity["uid"] != os.getuid():
        raise RuntimeError("Invalid owned credential process identity")
    current = process_identity(pid)
    if current is None:
        return
    if current != identity:
        raise RuntimeError("Credential process identity changed; refusing to signal it")
    os.kill(pid, signal.SIGTERM)
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        current = process_identity(pid)
        if current is None or current != identity:
            return
        time.sleep(0.05)
    if process_identity(pid) == identity:
        os.kill(pid, signal.SIGKILL)


def private_json(path: Path, value: dict) -> None:
    descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, "w", encoding="utf-8") as stream:
        json.dump(value, stream, indent=2)
        stream.write("\n")


def start(state_file: Path, environment_file: Path) -> None:
    tools = {name: shutil.which(name) for name in ("dbus-daemon", "gnome-keyring-daemon", "gdbus")}
    if not all(tools.values()):
        raise RuntimeError("Owned Linux credential session requires DBus, GNOME Keyring and gdbus")
    directory = state_file.parent
    directory.mkdir(mode=0o700, parents=True, exist_ok=False)
    os.chmod(directory, 0o700)
    identities = []
    processes = []
    success = False
    try:
        with (directory / "dbus.log").open("xb") as log:
            bus = subprocess.Popen(
                [tools["dbus-daemon"], "--session", "--nofork", "--print-address=1"],
                stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=log,
                start_new_session=True,
            )
        processes.append(bus)
        identity = process_identity(bus.pid)
        if identity is None:
            raise RuntimeError("Owned DBus process did not start")
        identities.append(identity)
        with selectors.DefaultSelector() as selector:
            selector.register(bus.stdout, selectors.EVENT_READ)
            if not selector.select(timeout=10):
                raise RuntimeError("Owned DBus address was not published")
            address = bus.stdout.readline(4096).decode("utf-8").strip()
        bus.stdout.close()
        if not address.startswith("unix:") or "\n" in address or "\r" in address:
            raise RuntimeError("Owned DBus address was invalid")
        environment = os.environ.copy()
        environment.pop("GNOME_KEYRING_CONTROL", None)
        environment.pop("GNOME_KEYRING_PID", None)
        environment["DBUS_SESSION_BUS_ADDRESS"] = address
        environment["XDG_DATA_HOME"] = str(directory / "data")
        environment["XDG_RUNTIME_DIR"] = str(directory / "runtime")
        Path(environment["XDG_RUNTIME_DIR"]).mkdir(mode=0o700)
        with (directory / "keyring.log").open("xb") as log:
            keyring = subprocess.Popen(
                [tools["gnome-keyring-daemon"], "--foreground", "--unlock", "--components=secrets",
                 "--control-directory=" + str(directory / "control")],
                env=environment, stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT,
                start_new_session=True,
            )
        processes.append(keyring)
        identity = process_identity(keyring.pid)
        if identity is None:
            raise RuntimeError("Owned credential daemon did not start")
        identities.append(identity)
        keyring.stdin.write((secrets.token_urlsafe(32) + "\n").encode("ascii"))
        keyring.stdin.close()
        deadline = time.monotonic() + 10
        available = False
        while time.monotonic() < deadline:
            if bus.poll() is not None or keyring.poll() is not None:
                raise RuntimeError("Owned credential process exited before readiness")
            result = subprocess.run(
                [tools["gdbus"], "call", "--session", "--dest", "org.freedesktop.DBus",
                 "--object-path", "/org/freedesktop/DBus", "--method",
                 "org.freedesktop.DBus.NameHasOwner", "org.freedesktop.secrets"],
                env=environment, capture_output=True, timeout=2,
            )
            if result.returncode == 0 and result.stdout.strip() == b"(true,)":
                available = True
                break
            time.sleep(0.05)
        if not available:
            raise RuntimeError("Owned SecretService did not become ready")
        private_json(state_file, {"schema": 1, "processes": identities, "stopped": False})
        with environment_file.open("a", encoding="utf-8") as stream:
            stream.write("DBUS_SESSION_BUS_ADDRESS=" + address + "\n")
        success = True
        print("[ok] disposable owned Linux credential session ready; no user keyring changed")
    finally:
        if not success:
            for identity in reversed(identities):
                stop_owned(identity)
            for process in processes:
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    pass


def stop(state_file: Path) -> None:
    if not state_file.is_file():
        print("[ok] no owned credential session was started")
        return
    state = json.loads(state_file.read_text(encoding="utf-8"))
    if state.get("schema") != 1 or state_file.stat().st_uid != os.getuid():
        raise RuntimeError("Invalid owned credential session state")
    if not state.get("stopped"):
        for identity in reversed(state["processes"]):
            stop_owned(identity)
        state["stopped"] = True
        state_file.write_text(json.dumps(state, indent=2) + "\n", encoding="utf-8")
    print("[ok] stopped only the exact owned credential processes")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("start", "stop"))
    parser.add_argument("--state-file", required=True, type=Path)
    parser.add_argument("--environment-file", type=Path)
    args = parser.parse_args()
    if sys.platform != "linux":
        parser.error("This owned CI lifecycle helper is Linux-only")
    if args.action == "start":
        if args.environment_file is None:
            parser.error("start requires --environment-file")
        start(args.state_file.resolve(), args.environment_file.resolve())
    else:
        stop(args.state_file.resolve())


if __name__ == "__main__":
    main()
