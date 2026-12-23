"""Static validator for desktop composer interaction parity.

Locks P1 composer behavior that is not fully covered by backend smokes:
send-as state, native reply/edit strip without diagnostic rows, emoji/sticker preview and recent
tokens, and preservation of the existing silent/scheduled send paths.
"""
from __future__ import annotations

import sys
import re
from pathlib import Path


REPO = Path(__file__).resolve().parent.parent
MAIN = REPO / "client" / "src" / "app_desktop" / "main.cpp"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    main_cpp = MAIN.read_text(encoding="utf-8")

    print("[scenario] send-as menu owns selectable identity state")
    for token in (
        "send_as_identity_",
        "send_as_label_",
        "set_send_as_identity",
        "update_send_as_button",
        "action->setCheckable(true)",
        "action->setChecked(send_as_identity_ == key)",
        '"Channel identity"',
        '"Group identity"',
    ):
        require(token in main_cpp, f"missing send-as state token: {token}")
    print("[ok ] send-as selection is retained in desktop UI state")

    print("[scenario] native compose preview owns reply/edit state without diagnostic rows")
    for token in (
        "class NativeComposePreview", 'setObjectName("composerReplyBar")', "setFixedHeight(49)",
        '"compose_reply"', '"compose_edit"', '"compose_close"', 'QStringLiteral("Edit message")',
        "refresh_composer_reply_preview", "composer_reply_preview_->setPreview",
        "composer_status_label_->hide()", "sync_composer_conversation", "composer_before_edit_",
    ):
        require(token in main_cpp, f"missing native composer behavior: {token}")
    status = re.search(r"void refresh_composer_status\(\).*?\n    \}", main_cpp, re.DOTALL)
    require(status is not None and "composer_reply_target_id_" not in status.group(0),
            "message IDs must not become a visible composer status")
    require("composer_status_label_->setVisible(!parts.isEmpty())" not in main_cpp,
            "non-native duplicate composer status row returned")
    print("[ok ] native preview and per-peer state replace the former diagnostic line")

    print("[scenario] retained native selector owns recent tokens and composer context")
    widgets_cpp = (MAIN.parent / "desktop_widgets.cpp").read_text(encoding="utf-8")
    for token in (
        "new NativeEmojiPanel(center)",
        "panel->setEmbedded(true)",
        "bind_emoji_selection_context()",
        "native_emoji_popup_->setRecentTokens(recent_composer_tokens_)",
        "panel->selectionContextValid()",
        "recent_composer_tokens_",
        "remember_recent_composer_token",
        "composer_->insert(token)",
        "while (recent_composer_tokens_.size() > 10)",
    ):
        require(token in main_cpp, f"missing emoji/recent token: {token}")
    for token in ('setObjectName("emojiPanelPopup")', "NativeEmojiPanel::setRecentTokens",
                  'cell->property("emojiSection").toInt()', "NativeEmojiPanel::finishSelection",
                  "if(!selectionContextValid())", "if(self&&!embedded_)close()"):
        require(token in widgets_cpp, f"missing native selector/recent lifecycle: {token}")
    require("show_advanced_emoji_panel_menu" not in main_cpp and "[sticker:wave]" not in main_cpp,
            "unsupported prototype menu must not insert fake sticker text")
    print("[ok ] retained selector tracks real selections and rejects stale composer context")

    print("[scenario] send options remain real send paths")
    for token in (
        '"Send without sound"',
        '"Schedule message"',
        "send_message(true)",
        "send_message(silent,time)",
        "show_schedule_message_dialog()",
        "page->contextValid",
    ):
        require(token in main_cpp, f"missing send option token: {token}")
    send_method = re.search(r"^    bool send_message\(.*?^    \}", main_cpp,
                            re.MULTILINE | re.DOTALL)
    require(send_method is not None, "production send_message method missing")
    send_body = send_method.group(0)
    require(re.search(
        r"\bclient->send_message\(\s*conversation\s*,\s*text\s*,\s*silent\s*,"
        r"\s*scheduled_at_ms\s*\)", send_body) is not None,
        "fallback send must preserve conversation/text/silent/scheduled options")
    require(re.search(
        r"\bstart_project_text_send\(\s*conversation\s*,\s*text\s*,\s*\{\s*\{\s*\}\s*,"
        r"\s*silent\s*,\s*scheduled_at_ms\s*,\s*schedule_repeat_period\s*\}",
        send_body) is not None,
        "reliable intent must preserve silent/scheduled/repeat options")
    require(re.search(
        r"\bclient->send_text_once\(\s*conversation\s*,\s*intent->text\s*,"
        r"\s*intent->request_id\s*,\s*intent->options\s*,\s*intent->formatting\s*\)",
        send_body) is not None,
        "reliable send must forward typed intent identity/options/formatting")
    print("[ok ] silent/scheduled sends still route through backend RPC")

    print("\nAll 4/4 desktop composer interaction scenarios passed.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except AssertionError as exc:
        print(f"[FAIL] {exc}")
        raise SystemExit(1)
