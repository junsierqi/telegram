"""Shared configured QtCore presence check for native desktop validation."""

from pathlib import Path
import sys


def require_qt_core(qt_bin: Path) -> None:
    assert qt_bin.is_dir(), f"Configured Qt bin directory is missing: {qt_bin}"
    if sys.platform == "win32":
        candidates = (qt_bin / "Qt6Core.dll",)
    elif sys.platform == "linux":
        candidates = (qt_bin.parent / "lib/libQt6Core.so.6",)
    elif sys.platform == "darwin":
        candidates = (
            qt_bin.parent / "lib/QtCore.framework/QtCore",
            qt_bin.parent / "lib/libQt6Core.6.dylib",
        )
    else:
        raise AssertionError(f"Unsupported desktop platform: {sys.platform}")
    assert any(path.is_file() for path in candidates), (
        f"Configured QtCore runtime is missing for {sys.platform}: {qt_bin.parent}"
    )
