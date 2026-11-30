#pragma once

#include "chat/chat_store.h"

namespace telegram_like::client::app_desktop {

// Desktop callers retain their existing names; data/state have one shared owner.
using DesktopMessage=chat::Message;
using DesktopConversation=chat::Conversation;
using DesktopMessageSearchResult=chat::MessageSearchResult;

// M137: bubble palette passed into render_selected_timeline_html so the
// renderer stays Qt-free (chat_client_core has no Qt link) while the
// caller (app_desktop main.cpp) can inject light/dark theme colors from
// design::active_theme(). Defaults intentionally retain the M125 light
// palette so existing call sites + the store_test smoke compile unchanged.
struct DesktopBubblePalette {
    const char* chat_area_bg     = "#e6ebee";
    const char* own_bubble       = "#3390ec";
    const char* own_bubble_text  = "#ffffff";
    const char* peer_bubble      = "#ffffff";
    const char* peer_bubble_text = "#0f1419";
    const char* primary          = "#3390ec";
    const char* text_muted       = "#7c8a96";
    const char* tick_sent        = "#a8c8ec";
    const char* tick_read        = "#3390ec";
    const char* failed_bubble    = "#ffd7cf";
    const char* own_bubble_top   = "#5eb5f7";
    const char* own_meta_text    = "#e6f1ff";
    const char* own_accent_text  = "#cee9ff";
};

// Desktop-only presentation facade. Mobile uses chat::ChatStore directly.
class DesktopChatStore:public chat::ChatStore {
public:
    [[nodiscard]] std::string render_selected_transcript() const;
    [[nodiscard]] std::string render_selected_timeline_html(const std::string& search_query = {},
                                                            const std::string& focused_message_id = {},
                                                            const DesktopBubblePalette& palette = {}) const;
    [[nodiscard]] std::string render_conversation_summary() const;
};

} // namespace telegram_like::client::app_desktop
