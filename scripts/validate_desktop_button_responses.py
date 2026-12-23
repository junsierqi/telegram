"""Validate visible Telegram Desktop shell buttons have concrete responses."""
from __future__ import annotations

from pathlib import Path
import re


REPO = Path(__file__).resolve().parent.parent
MAIN = REPO / "client" / "src" / "app_desktop" / "main.cpp"
DOC = REPO / "docs" / "architecture" / "current-state.md"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    main_cpp = MAIN.read_text(encoding="utf-8")
    doc = DOC.read_text(encoding="utf-8")

    print("[scenario] drawer rows have explicit actions")
    for token in (
        'wallet_row = new NativeDrawerRow({},content)',
        'QObject::connect(wallet_row,&QPushButton::clicked',
        'open_settings_page_by_name(QStringLiteral("Account"))',
        "open_account_features_surface(QStringLiteral(\"Wallet\"))",
        "open_account_features_surface(QStringLiteral(\"Premium\"))",
        "open_account_features_surface(QStringLiteral(\"Stories\"))",
        "premium_row->setVisible(false)",
        "stories_row->setVisible(false)",
        "open_saved_messages_peer",
        "show_account_export_summary",
    ):
        require(token in main_cpp, f"missing drawer button response token: {token}")
    require(re.search(r'setObjectName\([^;\n]*"drawerArchiveContextMenu"', main_cpp),
            "the drawer archive menu must have a distinct object name")
    scale_recovery = main_cpp.partition("bool restart_with_default_scale(")[2].partition("\n    }")[0]
    require(re.search(r"return\s+apply_interface_scale_settings\(\s*\{\s*true\s*,\s*100\s*\}\s*,\s*true\s*\)",
                      scale_recovery),
            "the drawer must restore the default scale")
    scale_apply = main_cpp.partition("bool apply_interface_scale_settings(")[2].partition("\n    }")[0]
    for token in (
        'mode_key = "appearance/default_interface_scale"',
        'scale_key = "appearance/interface_scale"',
        "selection.automatic ? 100 : std::clamp(selection.percent, 100, 400)",
        "settings.setValue(mode_key, selection.automatic)",
        "settings.setValue(scale_key, percent)",
        "settings.sync()",
    ):
        require(token in scale_apply, f"missing shared scale persistence token: {token}")
    print("[ok ] drawer account/storage/scale buttons no longer stop at inert rows")

    print("[scenario] drawer layout follows tdesktop interaction details")
    for token in (
        "footer->setMinimumHeight(std::max(76, docked.height() - 810))",
        "content_layout->addWidget(footer)",
        "class NightModeToggle final",
        "void paintEvent(QPaintEvent*) override",
        "handle_desktop_tool_mouse_response",
    ):
        require(token in main_cpp, f"missing drawer layout token: {token}")
    print("[ok ] drawer footer/toggle/click surface match the tdesktop-inspired model")

    print("[scenario] tool-like rows use press-inside mouse semantics")
    for token in (
        "pressed_desktop_tool_action_",
        "QEvent::MouseButtonPress",
        "QEvent::MouseButtonRelease",
        "QEvent::Leave",
        "desktop_tool_contains_mouse",
        '"desktopToolHover"',
        '"desktopToolPressed"',
        'QWidget#settingsGeneralRow[desktopToolPressed="true"]',
        "settingsThemeCardAction",
        "settingsAccentColorAction",
        "new NativeSettingsRow(text,trailing,line_icon(iconKey,24,native_settings_body_ink()))",
        "if(action) QObject::connect(row,&QPushButton::clicked,row,std::move(action));",
    ):
        require(token in main_cpp, f"missing shared mouse response token: {token}")
    print("[ok ] drawer/settings tool rows clear state on leave and activate on release inside")

    print("[scenario] modal tool buttons have explicit actions")
    for token in (
        'edit,&QToolButton::clicked',
        "show_edit_profile_dialog(name)",
        'sort, &QToolButton::clicked',
        "list->sortItems",
        'more, &QToolButton::clicked',
        '"createDialogMoreMenu"',
        "show_contacts_dialog();",
    ):
        require(token in main_cpp, f"missing modal button response token: {token}")
    print("[ok ] profile edit, contacts sort and create-more controls are actionable")

    print("[scenario] proxy and help buttons do concrete local work")
    for token in (
        '"proxySettingsMoreMenu"',
        'open_settings_page_by_name(QStringLiteral("Connection"))',
        "Proxy link copied",
        "QApplication::clipboard()->setText(link)",
    ):
        require(token in main_cpp, f"missing proxy/help response token: {token}")
    faq = main_cpp.split('auto* faq = new NativeSettingsRow("Telegram FAQ");', 1)[1].split('layout->addWidget(faq)', 1)[0]
    require('QObject::connect(faq, &QPushButton::clicked' in faq
            and 'QDesktopServices::openUrl' in faq
            and 'https://telegram.org/faq#general-questions' in faq,
            "General FAQ must open the source FAQ target on activation")
    require('clipboard()' not in faq, "General FAQ must not silently replace the clipboard")
    print("[ok ] proxy menu/share and native FAQ URL action are wired")

    print("[scenario] settings general controls are not display-only")
    for token in (
        '"appearance/show_tray_icon"',
        '"appearance/monochrome_icon"',
        '"appearance/show_taskbar_icon"',
        '"appearance/system_window_frame"',
        '"appearance/default_interface_scale"',
        '"settingsThemeCardAction"',
        '"appearance/theme_name"',
        '"settingsAccentColorAction"',
        '"appearance/accent/"',
        'dt::set_theme_accent(variant,color)',
        'schedule_theme_scheme(variant)',
        'void show_custom_accent_dialog()',
    ):
        require(token in main_cpp, f"missing settings control response token: {token}")
    print("[ok ] settings checkboxes, scale toggle, theme cards and color swatches respond")

    print("[scenario] right-panel danger and gift actions are routed")
    for token in (
        'confirm_and_leave_conversation(right_info_peer_id(),true);',
        "client->leave_conversation(conversation, true)",
        'label == QStringLiteral("Gift")',
        "send_gift_to_peer(*peer);",
        "void send_gift_to_selected_chat()",
        "right_info_peer_id()",
    ):
        require(token in main_cpp, f"missing right-panel button response token: {token}")
    require(re.search(r"connect\(\s*leave_btn\s*,\s*&QPushButton::clicked\s*,[^;]*confirm_and_leave_conversation\(right_info_peer_id\(\),true\)", main_cpp),
            "right-panel Leave must use its browsed peer")
    require(re.search(r"connect\(\s*report_btn\s*,\s*&QPushButton::clicked\s*,[^;]*show_native_report_dialog\(", main_cpp),
            "right-panel Report must enter the native report flow")
    require(re.search(r'add\(\s*"Report"\s*,\s*"header_report"\s*,[^;]*show_native_report_dialog\(', main_cpp),
            "header Report must enter the same native report flow")
    require("void show_native_report_comment(" in main_cpp, "native report comment controller missing")
    report = main_cpp.split("void show_native_report_comment(", 1)[1].split("\n    void ", 1)[0]
    require(re.search(r"\b\w+\s*->\s*report_conversation\s*\(", report),
            "native report submit must use the existing backend contract")
    print("[ok ] leave/report/gift controls route to existing desktop behavior")

    print("[scenario] architecture document covers button response audit")
    require("Visible drawer/modal/right-panel buttons" in doc,
            "current-state must describe visible button response coverage")
    print("[ok ] docs describe the button response surface")

    print("\nAll 8/8 desktop button response scenarios passed.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except AssertionError as exc:
        print(f"[FAIL] {exc}")
        raise SystemExit(1)
