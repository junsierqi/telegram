"""Static validator for RC-004 desktop popup/menu states.

Checks the four popup surfaces that still matter for desktop parity:

- top overflow menu
- attachment menu
- emoji/sticker panel
- message context menu
"""
from __future__ import annotations

import re
import sys
from pathlib import Path


REPO = Path(__file__).resolve().parent.parent
MAIN = REPO / "client" / "src" / "app_desktop" / "main.cpp"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    m = MAIN.read_text(encoding="utf-8")

    print("[scenario] top overflow menu")
    require("chat_info_btn_" in m and 'setObjectName("chatInfoBtn")' in m,
            "chat overflow button missing")
    require('menu->setObjectName("topOverflowMenu")' in m, "top overflow menu objectName missing")
    require('populate_header_peer_menu' in m and 'show_header_peer_menu' in m, "header must use the peer-specific native factory")
    for label in ('View profile','View group info','View channel info','Mute notifications','Export chat history','Clear history','Leave channel','Delete chat'):
        require('"'+label+'"' in m, "missing native peer menu branch: "+label)
    require('nativeExpandedSeparator' in m and 'header->width()-6' in m, "header popup lost expanded separator or native anchor")
    require('setActiveProvider([this] { return header_peer_menu_' in m, "header button must remain active while its popup is open")
    require('session_generation_==generation && store_.selected_conversation_id()==id' in m, "peer menu must reject stale session/selection")
    print("[ok ] top overflow menu is wired")

    print("[scenario] send options menu")
    require('menu->setObjectName("sendOptionsMenu")' in m, "send options menu objectName missing")
    require('"Send without sound"' in m and '"Schedule message"' in m,
            "send options menu must expose tdesktop-style send choices")
    require("customContextMenuRequested" in m, "send button must expose its options from right click")
    print("[ok ] send button exposes Telegram-style send options")

    print("[scenario] send-as identity menu")
    require('menu.setObjectName("sendAsMenu")' in m, "send-as menu objectName missing")
    require('"Personal account"' in m and '"Channel identity"' in m and '"Group identity"' in m,
            "send-as menu must expose identity choices")
    print("[ok ] send-as menu exposes identity choices")

    print("[scenario] attachment menu")
    require("QObject::connect(attach_, &QPushButton::clicked" in m,
            "attachment button click handler missing")
    require('menu.setObjectName("attachmentMenu")' in m, "attachment menu objectName missing")
    for token in ('menu.addAction(line_icon("photo"', '"Photo or Video"',
                  'menu.addAction(line_icon("files"', '"File"', '"Save Received File"'):
        require(token in m, f"attachment menu missing {token}")
    print("[ok ] attachment menu covers media, file and save")

    print("[scenario] native floating/docked emoji, sticker and GIF selector")
    widgets = (MAIN.parent / "desktop_widgets.cpp").read_text(encoding="utf-8")
    for token in ("show_emoji_sticker_panel()", "new NativeEmojiPanel(center)",
                  "can_dock_emoji_selector()", "sync_emoji_dock()",
                  "detach_emoji_selector", "panel->setDocked(true)",
                  "native_emoji_actor_valid_", "panel->selectionContextValid()",
                  "composer_->insert(token)", "Qt::PreventContextMenu"):
        require(token in m, f"native selector controller missing {token}")
    for token in ('setObjectName("emojiPanelPopup")', 'tabs_->addTab(tr("Emoji"))',
                  'tabs_->addTab(tr("Stickers"))', 'tabs_->addTab(tr("GIFs"))',
                  "NativeEmojiPanel::setDocked", "NativeEmojiPanel::hideAnimated",
                  "NativeEmojiPanel::presentationContextValid"):
        require(token in widgets, f"native selector surface/lifecycle missing {token}")
    require("show_advanced_emoji_panel_menu" not in m and "[sticker:wave]" not in m
            and "emojiGridButton" not in m,
            "unsupported prototype right menu/fake sticker text returned")
    print("[ok ] native selector preserves owner/context and source dock/click behavior")

    print("[scenario] message context menu")
    body = re.search(r"messageContextMenuRequested(?P<body>.*?)menu\.exec\(globalPos\);", m, re.DOTALL)
    require(body is not None, "message context menu body missing")
    require(re.search(r"populate_message_context_menu\(\s*&menu\s*,\s*message_id\s*(?:,|\))", body.group("body")) is not None,
            "message context event must use shared controller")
    context=m.split('    void populate_message_context_menu(',1)[1].split('    QAction* add_peer_menu_action',1)[0]
    require('menu->setObjectName("messageContextMenu")' in context,
            "message context controller objectName missing")
    require('const bool own=can_modify_message(str(messageId));' in context
            and ('if(own && !message->contact_card && !message->poll && !message->checklist'
                 ' && !message->call_action && !message->pin_action) add("Edit"') in context
            and 'if(canDelete) add("Delete"' in context,
            "native local-delete presentation or own-message Edit boundary missing")
    for label in ("Reply", "Forward", "Pin", "Unpin", "Edit", "Delete", "Copy Text", "Save As...", "Copy Image"):
        require(f'"{label}"' in context, f"message context controller missing {label}")
    require('pinned ? "unpin" : "pin"' in context and 'add_peer_menu_action(menu,text,icon' in context,
            "message menu lost conditional original pin/unpin masks")
    require('add_quick_reaction_selector(menu,messageId)' in context,
            "message controller lost current reaction selector")
    require('Copy Attachment ID' not in context and 'copy_attachment_image(attachment)' in context,
            "media action must copy image data instead of internal identifier")
    require('session_generation_!=generation' in context and 'store_.selected_conversation_id()!=peerId' in context,
            "open menu actions must retain their actor/peer")
    print("[ok ] message context menu covers all message actions")

    print("\nAll 6/6 desktop popup-state scenarios passed.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except AssertionError as exc:
        print(f"[FAIL] {exc}")
        raise SystemExit(1)
