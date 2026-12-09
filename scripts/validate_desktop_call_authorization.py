"""Verify actual desktop call authorization controls and scoped Qt state over TCP."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import threading
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from scripts.validate_connection_resume import local_server
from server.server.app import ServerApplication

INPUTS = (
    "client/src/app_desktop/main.cpp", "client/cmake/DesktopCalls.cmake",
    "client/cmake/DesktopApplication.cmake",
    "client/src/app_desktop/calls/call_authorization_controller.h",
    "client/src/app_desktop/calls/call_authorization_controller.cpp",
    "client/src/app_desktop/tests/call_authorization_test.cpp",
    "client/src/app_desktop/tests/call_authorization_smoke.h",
    "client/src/app_desktop/tests/call_authorization_smoke.cpp",
    "scripts/validate_desktop_call_authorization.py",
)


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def environment(qt_bin: Path, theme: str) -> dict[str, str]:
    values = dict(os.environ)
    values.update(
        QT_QPA_PLATFORM="offscreen", QT_QPA_FONTDIR="C:/Windows/Fonts", QT_SCALE_FACTOR="1",
        TELEGRAM_LIKE_THEME=theme, PATH=str(qt_bin) + os.pathsep + values.get("PATH", ""),
        QT_PLUGIN_PATH=str(qt_bin.parent / "plugins"),
        QT_QPA_PLATFORM_PLUGIN_PATH=str(qt_bin.parent / "plugins/platforms"),
    )
    return values


def output_log(output: str, path: Path) -> None:
    path.write_text(re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", output), encoding="utf-8")


def controller_case(binary: Path, qt_bin: Path, evidence: Path, storage_kind: str, mode: str) -> None:
    evidence.mkdir(parents=True, exist_ok=False)
    with TemporaryDirectory(prefix="call-authorization-controller-") as temporary:
        storage = {"db_file" if storage_kind == "sqlite" else "state_file": str(Path(temporary) / "state")}
        app = ServerApplication(**storage)
        original_dispatch = app.dispatch
        injected = threading.Event()

        def dispatch(request: dict[str, Any], **options: Any) -> dict[str, Any]:
            response = original_dispatch(request, **options)
            target = "session_call_settings_" + ("update_request" if mode == "ambiguous" else "get_request")
            if (mode != "normal" and not injected.is_set() and request.get("type") == target
                    and response.get("type") == "session_call_settings"):
                injected.set()
                response = {**response, "type": "error", "payload": {
                    "code": "unknown", "message": "Owned controller reply fixture",
                }}
            return response

        app.dispatch = dispatch
        with local_server(app) as endpoint:
            result = subprocess.run([str(binary), str(endpoint[1]), mode], capture_output=True,
                                    text=True, encoding="utf-8", errors="replace", timeout=120,
                                    env=environment(qt_bin, "light"), check=False)
        output_log(result.stdout + result.stderr, evidence / "controller.log")
        assert result.returncode == 0, f"Controller case failed: {storage_kind}/{mode}; see {evidence}"
        assert mode == "normal" or injected.is_set(), "Controller reply fixture was not used"
        restored = ServerApplication(**storage)
        assert all(not session.calls_disabled for session in restored.state.sessions.values()), (
            "Controller final enabled state or delayed-owner isolation was lost"
        )
        (evidence / "manifest.json").write_text(json.dumps({
            "storage": storage_kind, "case": mode, "result": "PASS", "injected": injected.is_set(),
            "boundary": "Real Qt controller/service, explicit delayed reply/destruction/invalid-owner and first error"
                        " fixtures; not actual Root account switching or independent process restart.",
        }, indent=2), encoding="utf-8")
    print("[ok] actual Qt call authorization controller", storage_kind, mode, flush=True)


def native_case(binary: Path, qt_bin: Path, expected_qt: str, evidence: Path, storage_kind: str, theme: str) -> None:
    evidence.mkdir(parents=True, exist_ok=False)
    before = {name: digest(ROOT / name) for name in INPUTS}
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns for name in INPUTS), "Rebuild actual call authorization inputs"
    binary_before = digest(binary)
    with TemporaryDirectory(prefix="desktop-call-authorization-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        capture.mkdir()
        storage = {"db_file" if storage_kind == "sqlite" else "state_file": str(folder / "state")}
        app = ServerApplication(**storage)
        with local_server(app) as endpoint:
            command = [str(binary), "--ui-call-authorization-smoke", "--host", endpoint[0], "--port", str(endpoint[1]),
                       "--user", "alice", "--password", "alice_pw", "--device", "call-authorization-desktop",
                       "--conversation", "conv_alice_bob", "--cache-file", "", "--smoke-save-dir", str(capture)]
            try:
                result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                        text=True, encoding="utf-8", errors="replace", timeout=120,
                                        env=environment(qt_bin, theme), check=False)
                output = result.stdout
            except subprocess.TimeoutExpired as error:
                raw = error.stdout or b""
                output = raw.decode("utf-8", errors="replace") if isinstance(raw, bytes) else raw
                output_log(output, evidence / "workflow-output.log")
                for path in capture.iterdir():
                    if path.is_file():
                        shutil.copy2(path, evidence / path.name)
                raise AssertionError("Actual call authorization process exceeded original120seconds") from error
        output_log(output, evidence / "workflow-output.log")
        for path in capture.iterdir():
            if path.is_file():
                shutil.copy2(path, evidence / path.name)
        assert before == {name: digest(ROOT / name) for name in INPUTS} and binary_before == digest(binary)
        assert result.returncode == 0, f"Actual native authorization failed; see {evidence}"
        assert "[ok] actual desktop call authorization rows" in output
        version = re.search(r"\[qt-version\] compile=([0-9.]+) runtime=([0-9.]+)", output)
        assert version and version.group(1) == version.group(2) == expected_qt
        report = json.loads((evidence / "call-authorization-result.json").read_text())
        assert report["actor"] == "u_alice" and report["calls_disabled"] and report["alternate_enabled"]
        assert report["local_opt_out_left_shared_call_ringing"] and report["preview_unchanged"]
        restored = ServerApplication(**storage)
        flags = sorted(session.calls_disabled for session in restored.state.sessions.values()
                       if session.user_id == report["actor"] and session.device_id == report["device"])
        assert flags == [False, True], "Actual Root and same-device alternate authorization persistence differs"
        for name in ("first_call", "second_call"):
            record = restored.state.call_history[report[name]]
            assert record.outcome == "ended" and record.callee_user_id == report["actor"]
        (evidence / "manifest.json").write_text(json.dumps({
            "storage": storage_kind, "theme": theme, "result": "PASS", "expected_qt": expected_qt,
            "source_sha256": before, "binary_sha256": binary_before,
            "boundary": "Actual Root Qt mouse controls and TCP calls, fresh durable reload; scoped covered/stale epoch"
                        " fixture, not actual Root account switching, independent process restart, physical audio or complete page alignment.",
        }, indent=2), encoding="utf-8")
    print("[ok] actual desktop call authorization", storage_kind, theme, flush=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--controller-binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--controller-only", action="store_true")
    args = parser.parse_args()
    binary = args.binary.resolve()
    controller = args.controller_binary.resolve(strict=True)
    for storage in ("sqlite", "json"):
        for mode in ("normal", "ambiguous", "load-error"):
            controller_case(controller, args.qt_bin, args.evidence_dir / ("controller-" + storage + "-" + mode), storage, mode)
    if not args.controller_only:
        for storage, theme in (("sqlite", "light"), ("json", "dark")):
            native_case(binary, args.qt_bin, args.expected_qt_version, args.evidence_dir / (storage + "-" + theme), storage, theme)


if __name__ == "__main__":
    main()
