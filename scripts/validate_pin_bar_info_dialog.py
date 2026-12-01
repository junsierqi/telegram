"""Check pinned-message and shared chat-profile wiring in the desktop source."""
from __future__ import annotations

import re
import sys
from pathlib import Path


REPO = Path(__file__).resolve().parent.parent
MAIN = REPO / "client" / "src" / "app_desktop" / "main.cpp"


def main() -> int:
    if not MAIN.exists():
        print(f"[FAIL] missing {MAIN}")
        return 1
    m = MAIN.read_text(encoding="utf-8")

    print("[scenario] M144 — pin_bar_ widget declared + constructed + visible-by-need")
    assert "QPushButton* pin_bar_" in m, "pin_bar_ member missing"
    assert "QString pin_bar_target_id_" in m, "pin_bar_target_id_ member missing"
    assert 'pin_bar_->setObjectName("pinBar")' in m, "pin_bar_ must have objectName 'pinBar'"
    assert "pin_bar_->setVisible(false)" in m, "pin_bar_ must start hidden"
    assert "Qt::PointingHandCursor" in m, "pin_bar_ should use the hand cursor"
    # Inserted into the center layout BEFORE the bubble list.
    pin_idx = m.find("center_layout->addWidget(pin_bar_)")
    bubble_idx = m.find("center_layout->addWidget(messages_, 1)")
    assert 0 <= pin_idx < bubble_idx, "pin_bar_ must be inserted above messages_ in center_layout"
    print("[ok ] pin_bar_ declared, hidden, inserted above bubble view")

    print("[scenario] M144 — render_store fills the bar from the first pinned message")
    rs_match = re.search(r"void\s+render_store\s*\(\s*\)\s*\{(?P<body>.*?)\n\s{4}\}", m, re.DOTALL)
    assert rs_match, "render_store body not found"
    rs = rs_match.group("body")
    assert "pin_bar_" in rs, "render_store must touch pin_bar_"
    assert "selected_conversation()" in rs, "render_store must read the selected conversation"
    assert ".pinned" in rs and ".deleted" in rs, "render_store must filter pinned + non-deleted"
    assert 'pin_bar_->setVisible(pin_bar_->property("dismissedMessage").toString()!=pin_key)' in rs, \
        "render_store must show the pinned message until that chat and message are dismissed"
    assert "pin_bar_->setVisible(false)" in rs, "render_store must hide the bar when nothing pinned"
    assert "pin_bar_target_id_" in rs, "render_store must record the target message id"
    pin_bar = m.split("class NativePinnedBar final", 1)[1].split("\n};", 1)[0]
    assert "design::active_theme()" in pin_bar and "theme.surface" in pin_bar and "theme.text_primary" in pin_bar, \
        "the pinned bar painter must use the active theme for its background and text"
    print("[ok ] render_store keeps pin_bar_ in sync with the conversation snapshot")

    print("[scenario] M144 — click jumps to the pinned message via setSearchHighlight")
    click_match = re.search(
        r"QObject::connect\s*\(\s*pin_bar_\s*,[^}]+messages_->setSearchHighlight",
        m, re.DOTALL,
    )
    assert click_match, "pin_bar_ click must call messages_->setSearchHighlight"
    print("[ok ] pin_bar_ click routes through setSearchHighlight")

    print("[scenario] M145 — chat_info_btn_ in header + show_chat_info_dialog wired")
    assert "QToolButton* chat_info_btn_" in m, "chat_info_btn_ member missing"
    assert 'chat_info_btn_->setObjectName("chatInfoBtn")' in m, "chat_info_btn_ object name"
    assert "QToolButton* details_toggle_btn_" in m, "details_toggle_btn_ member missing"
    assert 'details_toggle_btn_->setToolTip(QStringLiteral("Show or hide info panel"))' in m, \
        "split-panel info toggle tooltip missing"
    assert 'chat_info_btn_->setToolTip(QStringLiteral("More"))' in m, \
        "overflow menu tooltip missing"
    assert 'if(!self && !options.info_visible) add(channel ? "View channel info" : group ? "View group info" : "View profile"' in m, \
        "overflow menu must use the selected peer's profile entry when the panel is hidden"
    assert '[this] { show_chat_info_dialog(); }' in m, "overflow menu must open the shared profile"
    assert "QObject::connect(details_toggle_btn_, &QToolButton::clicked" in m, \
        "details toggle must be clickable"
    print("[ok ] header overflow + split-panel info controls wired")

    print("[scenario] Chat info reuses the right panel for the selected peer")
    body_match = re.search(
        r"void\s+show_chat_info_dialog\s*\(\s*\)\s*\{(?P<body>.*?)\n\s{4}\}",
        m, re.DOTALL,
    )
    assert body_match, "show_chat_info_dialog body not found"
    body = body_match.group("body")
    assert "selected_conversation()" in body, "chat info must be scoped to the selected peer"
    assert "set_details_panel_visible(true);" in body and "set_right_info_mode(RightInfoMode::Profile);" in body, \
        "chat info must open the profile section of the existing panel"
    assert "update_details_profile_panel();" in body, "chat info must refresh the selected peer's profile data"
    print("[ok ] chat info opens and refreshes the shared profile panel")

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
