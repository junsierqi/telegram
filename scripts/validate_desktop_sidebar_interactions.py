"""Static validator for desktop sidebar and drawer interactions.

Locks the P1 left-column behavior that sits above the existing protocol
validators: folder count visibility, row quick actions, mark-as-read, drawer
account expansion, archive count and animated night-mode toggle.
"""
from __future__ import annotations

import sys
from pathlib import Path
import re


REPO = Path(__file__).resolve().parent.parent
MAIN = REPO / "client" / "src" / "app_desktop" / "main.cpp"
STORE_H = REPO / "client" / "src" / "chat" / "chat_store.h"
STORE_CPP = REPO / "client" / "src" / "chat" / "chat_store.cpp"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    main_cpp = MAIN.read_text(encoding="utf-8")
    store_h = STORE_H.read_text(encoding="utf-8")
    store_cpp = STORE_CPP.read_text(encoding="utf-8")

    print("[scenario] folder tabs show live counts")
    for token in (
        "SidebarFolderCounts",
        "sidebar_folder_counts",
        "refresh_sidebar_folder_counts",
        "set_sidebar_folder_tab_text",
        'QStringLiteral("All")',
        'QStringLiteral("Archived")',
    ):
        require(token in main_cpp, f"missing folder count token: {token}")
    print("[ok ] folder tabs expose count state")

    print("[scenario] conversation row quick menu has tdesktop-style actions")
    for token in (
        'setObjectName("conversationQuickMenu")',
        'setObjectName("conversationFolderMenu")',
        '"Add to folder"',
        '"Mark as read"',
        "run_mark_conversation_read",
        "client->mark_read_with_state(conversation_id, message_id)",
    ):
        require(token in main_cpp, f"missing row quick-action token: {token}")
    print("[ok ] row source declares real folder membership and typed mark-as-read; native acceptance is separate")

    print("[scenario] local store can clear unread from mark-as-read")
    require("mark_conversation_read" in store_h, "store header missing mark_conversation_read")
    for token in (
        "conversation.unread_count = 0",
        "apply_read_marker(conversation_id, account_data().current_user_id, message_id)",
    ):
        require(token in store_cpp, f"store implementation missing {token}")
    print("[ok ] store clears unread and updates the local read marker")

    print("[scenario] saved messages opens a self peer like tdesktop")
    require("ensure_local_conversation" in store_h, "store header missing ensure_local_conversation")
    require("void ChatStore::ensure_local_conversation" in store_cpp,
            "store implementation missing ensure_local_conversation")
    for token in (
        "void open_saved_messages_peer()",
        'std::string("Saved Messages")',
        "store_.set_selected_conversation(conversation_id)",
        "set_details_panel_visible(false)",
    ):
        require(token in main_cpp, f"missing saved messages token: {token}")
    print("[ok ] Saved Messages creates/selects the current user's local peer")

    print("[scenario] drawer account/archive/night details are wired")
    for token in (
        'setObjectName("drawerAccountSwitchRow")',
        "drawer_accounts_expanded_",
        "accounts->setVisible(drawer_accounts_expanded_)",
        "folder_counts.archived",
        'setObjectName("drawerNightAnimatedToggle")',
        "class NightModeToggle final",
        "&QPushButton::toggled",
        "schedule_theme_apply(dark)",
        "void schedule_theme_scheme(",
        "dt::set_active_theme(variant)",
        "dt::set_active_theme(pending_variant_)",
        "QSettings prefs",
        'open_account_features_surface(QStringLiteral("Premium"))',
        'open_account_features_surface(QStringLiteral("Stories"))',
    ):
        require(token in main_cpp, f"missing drawer interaction token: {token}")
    require(re.search(r'setObjectName\([^;\n]*"drawerArchiveContextMenu"\s*:\s*"archiveListContextMenu"', main_cpp),
            "archive placement must have context menus in the drawer and chat list")
    require("night->setVisible(false)" not in main_cpp,
            "drawer night toggle must not use the old hidden checkbox bridge")
    print("[ok ] drawer exposes account switch, archive count and animated night toggle")

    print("\nAll 5/5 desktop sidebar interaction scenarios passed.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except AssertionError as exc:
        print(f"[FAIL] {exc}")
        raise SystemExit(1)
