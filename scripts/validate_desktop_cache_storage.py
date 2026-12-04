"""Exercise actual desktop cache actions under an isolated filesystem/settings root."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CASES = ("plaintext", "protected-save", "protected-import", "protected-clear")
SOURCES = (
    "client/src/app_desktop/main.cpp", "client/cmake/DesktopApplication.cmake",
    "client/src/storage/chat_cache.cpp", "client/src/storage/chat_cache.h",
    "client/src/app_desktop/tests/cache_storage_smoke.cpp",
    "client/src/app_desktop/tests/cache_storage_smoke.h",
    "client/src/app_desktop/desktop_local_passcode.cpp",
    "client/src/app_desktop/desktop_local_passcode.h",
    "client/src/chat/chat_store.cpp", "client/src/chat/chat_store.h",
    "scripts/validate_desktop_cache_storage.py",
)


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify(binary: Path, qt_bin: Path, evidence: Path, scenario: str,
           theme: str, expected_qt: str) -> None:
    sources = {name: digest(ROOT / name) for name in SOURCES}
    binary_hash = digest(binary)
    assert all((ROOT / name).stat().st_mtime_ns <= binary.stat().st_mtime_ns
               for name in SOURCES if name.endswith((".cpp", ".h"))), "Rebuild cache inputs"
    evidence.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.update(QT_QPA_PLATFORM="offscreen", QT_SCALE_FACTOR="1",
               TELEGRAM_CACHE_STORAGE_CASE=scenario)
    env["PATH"] = str(qt_bin) + os.pathsep + env.get("PATH", "")
    env["QT_PLUGIN_PATH"] = str(qt_bin.parent / "plugins")
    env["QT_QPA_PLATFORM_PLUGIN_PATH"] = str(qt_bin.parent / "plugins/platforms")
    with tempfile.TemporaryDirectory(prefix="desktop-cache-") as temporary:
        owned = Path(temporary).resolve()
        preferences = owned / "Telegram-like"
        preferences.mkdir()
        (preferences / "app_desktop_cache_test.ini").write_text(
            "[appearance]\ntheme_name=" + ("Tinted" if theme == "dark" else "Classic") + "\n",
            encoding="utf-8")
        command = [str(binary), "--cache-storage-smoke", "--smoke-save-dir", str(owned)]
        result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                                text=True, encoding="utf-8", errors="replace", timeout=90)
        log = result.stdout + result.stderr
        (evidence / "native.log").write_text(log, encoding="utf-8")
        versions = re.findall(r"\[qt-version\] compile=(\S+) runtime=(\S+)", log)
        assert result.returncode == 0, log[-6000:]
        assert versions == [(expected_qt, expected_qt)], versions
        marker = ("[ok] actual isolated DesktopWindow" if scenario == "plaintext" else
                  "[ok] actual isolated protected cache " + scenario)
        assert marker in log, "Missing native case completion marker"
        assert sources == {name: digest(ROOT / name) for name in SOURCES}
        assert binary_hash == digest(binary)
        (evidence / "verification.json").write_text(json.dumps({
            "validation_type": "real-product-path", "case": scenario, "theme": theme,
            "source_sha256": sources, "binary_sha256": binary_hash,
            "compiled_qt": versions[0][0], "runtime_qt": versions[0][1],
            "native_frontend_filesystem": True, "seeded_model_fixture": True,
            "network_connected": False, "service_integration_accepted": False,
            "whole_application_ui_accepted": False,
        }, indent=2) + "\n", encoding="utf-8")
    print("[ok] actual desktop cache", scenario, theme)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--qt-bin", type=Path, required=True)
    parser.add_argument("--evidence-dir", type=Path, required=True)
    parser.add_argument("--expected-qt-version", default="6.11.3")
    parser.add_argument("--case", choices=(*CASES, "all"), default="all")
    parser.add_argument("--theme", choices=("light", "dark"), default="light")
    args = parser.parse_args()
    if sys.platform != "win32":
        parser.error("Protected desktop cache acceptance currently requires Windows")
    for scenario in CASES if args.case == "all" else (args.case,):
        verify(args.binary.resolve(), args.qt_bin.resolve(), args.evidence_dir / scenario,
               scenario, args.theme, args.expected_qt_version)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
