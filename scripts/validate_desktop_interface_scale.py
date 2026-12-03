"""Exercise actual scale controls with isolated preferences and controlled restart."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_connection_resume import local_server
from server.server.app import ServerApplication


def verify(binary: Path, evidence: Path, qt_bin: Path | None,
           expected_qt: str | None, theme: str) -> None:
    inputs = [ROOT / name for name in (
        "client/src/app_desktop/main.cpp", "client/src/app_desktop/tests/interface_scale_smoke.h",
        "client/src/app_desktop/tests/interface_scale_smoke.cpp", "client/cmake/DesktopApplication.cmake",
    )]
    assert all(path.stat().st_mtime_ns <= binary.stat().st_mtime_ns for path in inputs), "Rebuild scale workflow inputs"
    hashes = {path.relative_to(ROOT).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest() for path in inputs}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="desktop-interface-scale-") as temporary:
        folder = Path(temporary)
        capture = folder / "ui"
        preferences = capture / "Telegram-like"
        preferences.mkdir(parents=True)
        (preferences / "app_desktop_workflow_test.ini").write_bytes(
            ("[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n").encode())
        app = ServerApplication(db_file=str(folder / "service.sqlite3"))
        environment = os.environ.copy()
        environment["QT_QPA_PLATFORM"] = "offscreen"
        environment["TELEGRAM_LIKE_THEME"] = theme
        if qt_bin is not None:
            environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
            environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
            environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
        with local_server(app) as address:
            command = [str(binary.resolve()), "--ui-interface-scale-smoke", "--host", address[0],
                       "--port", str(address[1]), "--user", "alice", "--password", "alice_pw",
                       "--device", "interface-scale-" + theme, "--conversation", "conv_alice_bob",
                       "--cache-file", "", "--smoke-save-dir", str(capture)]
            try:
                child = subprocess.run(command, env=environment, text=True, stdout=subprocess.PIPE,
                                       stderr=subprocess.STDOUT, timeout=100)
            except subprocess.TimeoutExpired as failure:
                for picture in capture.glob("*.png"):
                    shutil.copy2(picture, evidence / picture.name)
                output = failure.stdout or b""
                if isinstance(output, bytes):
                    output = output.decode("utf-8", errors="replace")
                (evidence / "timeout-output.log").write_bytes(
                    re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", output).encode())
                raise AssertionError("Actual interface-scale workflow timed out") from None
        for picture in capture.glob("*.png"):
            shutil.copy2(picture, evidence / picture.name)
        output = re.sub(r"sess_[A-Za-z0-9_-]+", "<credential>", child.stdout)
        (evidence / "workflow-output.log").write_bytes(output.encode())
        if child.returncode:
            print(output)
        assert child.returncode == 0, "Actual interface-scale workflow failed"
        assert "[ok] actual interface-scale confirmation" in output
        versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", output)
        assert versions and versions[1] == versions[2]
        if expected_qt is not None:
            assert versions[1] == expected_qt
        assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
        assert hashes == {path.relative_to(ROOT).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest() for path in inputs}
        (evidence / "verification.json").write_bytes(json.dumps({
            "validation_type": "real-product-path actual Qt controls/local preferences; fixture-only process launch",
            "binary_sha256": binary_hash, "source_sha256": hashes, "theme": theme,
            "compiled_qt": versions[1], "runtime_qt": versions[2], "settings_isolated": True,
            "actual_os_restart_accepted": False, "whole_page_pixel_parity_accepted": False,
            "screenshots": {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in evidence.glob("*.png")},
        }, indent=2).encode())
    print("[ok] actual interface-scale confirmation/cancel/keyboard/local persistence and controlled restart")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, default=os.environ.get("TELEGRAM_QT_BIN"))
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--evidence-dir", type=Path)
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    if not args.binary.is_file():
        parser.error("--binary must be a built desktop application")
    with tempfile.TemporaryDirectory(prefix="scale-evidence-") as temporary:
        verify(args.binary, args.evidence_dir or Path(temporary), args.qt_bin, args.expected_qt_version, args.theme)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
