"""Verify bounded own-process Windows native diagnostic controls and original exits."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time


def verify(binary: Path, qt_bin: Path, evidence: Path) -> None:
    if sys.platform != "win32":
        raise RuntimeError("This check requires a Windows MSVC-x64 App build")
    binary = binary.resolve(strict=True)
    qt_bin = qt_bin.resolve(strict=True)
    evidence.mkdir(parents=True, exist_ok=False)
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    environment = {
        key: value for key, value in os.environ.items()
        if not key.upper().startswith(("QT_", "QML_", "TELEGRAM_"))
    }
    environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
    private_argument = "owned_diagnostic_argument_must_not_be_logged"
    cases = (
        ("normal", 0), ("disabled", 0), ("handled-av", 0),
        ("unhandled-av", 0xC0000005), ("disabled-av", 0xC0000005),
        ("startup-stall", 0), ("invalid", 2), ("", 2),
        ("handled-write-av", 0), ("handled-execute-av", 0), ("handled-short-av", 0),
    )
    rows = []
    for mode, expected_exit in cases:
        started = time.monotonic()
        result = subprocess.run(
            [str(binary), "--native-windows-diagnostics-control", mode,
             "--password", private_argument],
            env=environment, capture_output=True, text=True, encoding="utf-8",
            errors="replace", timeout=15, check=False,
        )
        output = result.stdout + result.stderr
        log = evidence / ((mode or "empty") + ".log")
        log.write_text(output, encoding="utf-8", newline="\n")
        status = {
            "mode": mode, "exit": result.returncode,
            "windows_exit_hex": f"0x{result.returncode & 0xFFFFFFFF:08X}",
            "seconds": time.monotonic() - started, "expected_exit": expected_exit,
            "log": log.name, "sha256": hashlib.sha256(log.read_bytes()).hexdigest(),
        }
        rows.append(status)
        (evidence / "progress.json").write_text(json.dumps(rows, indent=2) + "\n")
        assert result.returncode & 0xFFFFFFFF == expected_exit, status
        assert private_argument not in output
        assert "unavailable=" not in output, status
        frames = re.findall(r"^\[windows-native\] stack-frame .*", output, re.MULTILINE)
        if mode in {"handled-av", "unhandled-av", "handled-write-av", "handled-execute-av", "handled-short-av"}:
            assert "first-chance-access-violation code=0xC0000005" in output
            assert "dispatch=continue-search" in output and 2 <= len(frames) <= 32
            assert all("reason=first-chance-av" in frame for frame in frames)
            assert any("module=" in frame and " rva=" in frame for frame in frames)
            assert re.search(r" exception-pc=0x[0-9A-F]+ parameters=0x[0-9A-F]+", output)
            if mode == "handled-short-av":
                assert " parameters=0x0" in output and " access=" not in output
            else:
                access = {"handled-write-av": "1", "handled-execute-av": "8"}.get(mode, "0")
                assert " parameters=0x2" in output
                assert f" access=0x{access} address=0x0" in output
        elif mode == "startup-stall":
            assert "startup-stall-sample owned-main-resumed=1 wait-ms=0x32" in output
            assert 2 <= len(frames) <= 32
            assert all("reason=startup-stall" in frame for frame in frames)
            assert "first-chance-access-violation" not in output
        else:
            assert "[windows-native]" not in output
        print("[ok] Windows diagnostic control", mode, status["windows_exit_hex"], flush=True)
    assert hashlib.sha256(binary.read_bytes()).hexdigest() == binary_hash
    (evidence / "proof.json").write_text(json.dumps({
        "passed": True, "completed": True, "binary_sha256": binary_hash, "rows": rows,
        "boundary": "Actual App-owned fault/stall fixtures preserve handled/unhandled/disabled "
        "exit semantics and resume the sampled owner. No Qt application, account, service or user "
        "profile is created. This proves diagnostic capability, not reproduction or resolution "
        "of the hosted video exit or QApplication startup stall.",
    }, indent=2) + "\n", encoding="utf-8", newline="\n")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    args = parser.parse_args()
    verify(args.binary, args.qt_bin, args.evidence_dir)


if __name__ == "__main__":
    main()
