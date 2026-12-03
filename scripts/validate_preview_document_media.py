"""Check the actual isolated desktop preview provider's typed media contract."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def verify(binary: Path, qt_bin: Path | None, evidence: Path, expected_qt: str | None) -> None:
    names = (
        "client/src/app_desktop/main.cpp",
        "client/src/app_desktop/preview_backend.cpp",
        "client/src/app_desktop/tests/preview_document_media_test.cpp",
        "client/src/app_desktop/tests/preview_document_media_test.h",
        "client/cmake/DesktopApplication.cmake",
    )
    sources = {name: ROOT / name for name in names}
    assert all(
        path.stat().st_mtime_ns <= binary.stat().st_mtime_ns for path in sources.values()
    ), "Rebuild preview media inputs"
    before = {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in sources.items()}
    binary_hash = hashlib.sha256(binary.read_bytes()).hexdigest()
    evidence.mkdir(parents=True, exist_ok=True)
    environment = os.environ.copy()
    environment["QT_QPA_PLATFORM"] = "offscreen"
    environment["QT_SCALE_FACTOR"] = "1"
    if qt_bin is not None:
        environment["PATH"] = str(qt_bin) + os.pathsep + environment.get("PATH", "")
        environment["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
        environment["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    with tempfile.TemporaryDirectory(prefix="preview-document-media-") as temporary:
        command = [str(binary.resolve()), "--ui-preview-document-media-smoke", "--cache-file", "",
                   "--smoke-save-dir", temporary]
        try:
            child = subprocess.run(command, cwd=ROOT, env=environment, text=True, encoding="utf-8",
                                   errors="replace", stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
            output = child.stdout
        except subprocess.TimeoutExpired as failure:
            output = failure.stdout or b""
            if isinstance(output, bytes):
                output = output.decode("utf-8", errors="replace")
            (evidence / "workflow-output.log").write_bytes(output.encode())
            raise AssertionError("Preview document media workflow timed out") from None
    (evidence / "workflow-output.log").write_bytes(output.encode())
    assert before == {
        name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in sources.items()
    }
    assert binary_hash == hashlib.sha256(binary.read_bytes()).hexdigest()
    versions = re.search(r"\[qt-version\] compile=(\S+) runtime=(\S+)", output)
    assert versions and versions[1] == versions[2], "Qt compile/runtime mismatch"
    if expected_qt is not None:
        assert versions[1] == expected_qt
    (evidence / "verification.json").write_bytes(json.dumps({
        "validation_type": "fixture-only actual isolated PreviewBackend through desktop executable",
        "returncode": child.returncode, "binary_sha256": binary_hash, "source_sha256": before,
        "compiled_qt": versions[1], "runtime_qt": versions[2],
        "live_service_accepted": False, "whole_page_pixel_parity_accepted": False,
    }, indent=2).encode())
    if child.returncode:
        print(output)
    assert child.returncode == 0, "Actual preview media contract failed"
    marker = "[ok] isolated preview typed media ACK/sync/forward/content/progress and invalid-before-write"
    assert marker in output
    print("[ok] actual isolated preview typed media contract")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path)
    parser.add_argument("--expected-qt-version")
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    if not args.binary.is_file():
        parser.error("--binary must name a built desktop executable")
    with tempfile.TemporaryDirectory(prefix="preview-media-evidence-") as temporary:
        verify(args.binary, args.qt_bin, args.evidence_dir or Path(temporary), args.expected_qt_version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
