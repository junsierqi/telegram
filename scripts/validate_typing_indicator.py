"""Source-only checks for desktop typing widget integration.

Check the public widget API, native painter delegation, controller/theme
bindings and actual included build modules. Geometry and animation behavior
are accepted through app_desktop_native_typing_test and its independent
original-source raster fixtures, not assumptions about inline painting code.
Service fanout and physical platform acceptance are separate checks.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

if __package__:
    from .client_build_sources import client_cmake_text
else:
    from client_build_sources import client_cmake_text


REPO = Path(__file__).resolve().parent.parent
HEADER = REPO / "client" / "src" / "app_desktop" / "typing_indicator.h"
SRC = REPO / "client" / "src" / "app_desktop" / "typing_indicator.cpp"
MAIN = REPO / "client" / "src" / "app_desktop" / "main.cpp"
CMAKE = REPO / "client" / "src" / "CMakeLists.txt"


def main() -> int:
    for p in (HEADER, SRC, MAIN, CMAKE):
        if not p.exists():
            print(f"[FAIL] missing {p}")
            return 1
    h = HEADER.read_text(encoding="utf-8")
    cpp = SRC.read_text(encoding="utf-8")
    m = MAIN.read_text(encoding="utf-8")
    cmake = client_cmake_text(CMAKE)

    print("[scenario] TypingIndicator class declared with Q_OBJECT + public API")
    assert "class TypingIndicator" in h, "TypingIndicator class missing"
    assert "Q_OBJECT" in h, "TypingIndicator must be a Q_OBJECT"
    for member in ("setActive", "setDotColor", "setLabelColor",
                   "paintEvent", "active"):
        assert re.search(rf"\b{re.escape(member)}\b", h), \
            f"TypingIndicator missing {member}"
    print("[ok ] header declares 5+ public methods")

    print("[scenario] widget delegates native painting with a QTimer and visibility gate")
    assert "QTimer" in cpp, "TypingIndicator implementation must use QTimer"
    assert "QPainter" in cpp, "paintEvent must use QPainter"
    assert '#include "app_desktop/native_typing.h"' in cpp, "widget must use the native painter API"
    assert re.search(r"\bpaint_native_typing_dots\s*\(", cpp), "widget must delegate to the native typing painter"
    assert "app_desktop_native_typing_test" in cmake and "app_desktop/native_typing_test.cpp" in cmake, \
        "authoritative native raster/widget test target must remain registered"
    # Show/hide gating.
    assert "setVisible(active_)" in cpp or "setVisible(false)" in cpp, \
        "indicator must auto-hide when inactive"
    print("[ok ] native painter delegation, QTimer, visibility and authoritative test target present")

    print("[scenario] main.cpp wires TypingIndicator into the chat header")
    assert '#include "app_desktop/typing_indicator.h"' in m, \
        "main.cpp must include typing_indicator.h"
    assert "typing_indicator_" in m, "DesktopWindow must declare typing_indicator_ member"
    assert "new telegram_like::client::app_desktop::TypingIndicator" in m, \
        "TypingIndicator must be constructed in the chat header"
    # Themed via render_store — dot/label color setters fed from active_theme.
    assert "typing_indicator_->setDotColor" in m, \
        "render_store must theme the indicator dot color"
    assert "typing_indicator_->setLabelColor" in m, \
        "render_store must theme the indicator label color"
    # Demo env var hook present.
    assert "TELEGRAM_LIKE_DEMO_TYPING" in m, \
        "env-var demo hook must be wired for visual smoke"
    print("[ok ] member + construction + theming + demo hook all wired")

    print("[scenario] CMake registers typing_indicator sources on app_desktop")
    assert "app_desktop/typing_indicator.cpp" in cmake, \
        "qt_add_executable must list typing_indicator.cpp"
    assert "app_desktop/typing_indicator.h" in cmake, \
        "qt_add_executable must list typing_indicator.h (AUTOMOC scan)"
    print("[ok ] CMake target updated")

    print("\nAll 4/4 source-integration scenarios passed; run the native raster/widget target for rendering acceptance.")
    return 0


if __name__ == "__main__":
    import traceback
    try:
        sys.exit(main())
    except AssertionError as exc:
        print(f"[FAIL] {exc}")
        traceback.print_exc()
        sys.exit(1)
    except Exception as exc:
        print(f"[FAIL] {type(exc).__name__}: {exc}")
        traceback.print_exc()
        sys.exit(1)
