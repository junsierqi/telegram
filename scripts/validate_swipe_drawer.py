"""Check the mobile reply gesture and the desktop's in-window profile panel."""
from __future__ import annotations

import re
import sys
from pathlib import Path


REPO = Path(__file__).resolve().parent.parent
QML = REPO / "client" / "src" / "app_mobile" / "qml" / "ChatPage.qml"
MAIN = REPO / "client" / "src" / "app_desktop" / "main.cpp"


def main() -> int:
    for p in (QML, MAIN):
        if not p.exists():
            print(f"[FAIL] missing {p}")
            return 1
    qml = QML.read_text(encoding="utf-8")
    m = MAIN.read_text(encoding="utf-8")

    print("[scenario] M149 — swipeOffset state + reply hint + bubble translation")
    assert re.search(r"property\s+real\s+swipeOffset", qml), \
        "delegate must declare `property real swipeOffset`"
    assert "Behavior on swipeOffset" in qml, \
        "swipeOffset must have a Behavior animation for the spring-back"
    assert "\\u21A9" in qml, "delegate must contain the ↩ reply hint glyph escape"
    # Bubble shifts via leftMargin or x using swipeOffset.
    assert "row.swipeOffset" in qml, \
        "bubble must consume row.swipeOffset for live drag translation"
    print("[ok ] state + hint label + bubble translation wired")

    print("[scenario] M149 — drag detector commits horizontal only when motion is sideways")
    # Locate the inner MouseArea inside the bubble.
    for hook in ("onPressed", "onPositionChanged", "onReleased"):
        assert hook in qml, f"MouseArea is missing {hook} hook"
    # The position-change handler must check dx vs dy ratio.
    assert "dx > dy" in qml or "dx > dy * 1.5" in qml, \
        "horizontal commit must compare dx against dy to keep vertical scroll responsive"
    # Threshold for triggering reply.
    assert re.search(r"swipeOffset\s*>\s*50", qml), \
        "reply trigger must require swipeOffset > 50 px"
    # And the reply trigger must populate page.replyToId.
    trigger_block = re.search(
        r"if\s*\(\s*draggingHorizontal\s*&&\s*row\.swipeOffset\s*>\s*50\s*\)\s*\{(?P<b>.*?)\}",
        qml, re.DOTALL,
    )
    assert trigger_block, "swipe-commit branch not found"
    tb = trigger_block.group("b")
    assert "page.replyToId" in tb, "swipe must set page.replyToId"
    assert "page.replyToText" in tb, "swipe must set page.replyToText"
    assert "composer.forceActiveFocus" in tb, \
        "swipe must focus the composer after committing"
    print("[ok ] swipe threshold + reply state + composer focus all wired")

    print("[scenario] M149 — pressAndHold suppressed mid-swipe")
    pah = re.search(r"onPressAndHold\s*:\s*\{(?P<b>.*?)\}", qml, re.DOTALL)
    assert pah, "pressAndHold handler missing"
    pb = pah.group("b")
    assert "draggingHorizontal" in pb, \
        "pressAndHold must early-return when draggingHorizontal is true"
    print("[ok ] long-press menu deferred when a horizontal drag is in progress")

    print("[scenario] desktop chat info opens inside the same window")
    body = re.search(
        r"void\s+show_chat_info_dialog\s*\(\s*\)\s*\{(?P<b>.*?)\n\s{4}\}",
        m, re.DOTALL,
    )
    assert body, "show_chat_info_dialog body not found"
    bd = body.group("b")
    assert "set_details_panel_visible(true)" in bd and "set_right_info_mode(RightInfoMode::Profile)" in bd
    assert "splitter->addWidget(details_panel_)" in m, "profile panel must belong to the main splitter"
    assert "new QDialog" not in bd and "Qt::Tool" not in bd, "chat info created a separate window"
    print("[ok ] chat info reuses the profile column")

    print("[scenario] the profile column uses shared show and hide behavior")
    toggle = m.split("void set_details_panel_visible(bool visible)", 1)[1]
    toggle = toggle.split("void adjust_window_for_details_panel(", 1)[0]
    assert "details_panel_->setVisible(visible)" in toggle and "reset_info_navigation()" in toggle
    assert "adjust_window_for_details_panel(visible ? column_width : -column_width)" in toggle
    print("[ok ] profile navigation and layout follow column visibility")

    print("\nAll 5/5 scenarios passed.")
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
