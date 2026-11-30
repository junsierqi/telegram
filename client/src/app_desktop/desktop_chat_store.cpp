#include "app_desktop/desktop_chat_store.h"

#include <algorithm>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <string_view>
#include <unordered_set>

namespace telegram_like::client::app_desktop {
namespace {
std::string html_escape(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (const char ch : value) {
        switch (ch) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\n': out += "<br>"; break;
        case '\r': break;
        default:
            out += static_cast<unsigned char>(ch) < 0x20 ? ' ' : ch;
            break;
        }
    }
    return out;
}

std::string preview_label(const DesktopMessage& message) {
    if (!message.preview_text.empty()) {
        return " preview=\"" + message.preview_text + "\"";
    }
    if (std::string_view(message.mime_type).starts_with("image/")) {
        return " preview=image";
    }
    if (std::string_view(message.mime_type).starts_with("text/")) {
        return " preview=text";
    }
    return {};
}

std::string format_time(long long created_at_ms) {
    if (created_at_ms <= 0) return "legacy";
    const std::time_t seconds = static_cast<std::time_t>(created_at_ms / 1000);
    std::tm tm {};
#if defined(_WIN32)
    localtime_s(&tm, &seconds);
#else
    localtime_r(&seconds, &tm);
#endif
    std::ostringstream out;
    out << std::setfill('0') << std::setw(2) << tm.tm_hour << ":"
        << std::setfill('0') << std::setw(2) << tm.tm_min;
    return out.str();
}

std::string join_strings(const std::vector<std::string>& values, std::string_view sep) {
    std::string out;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i > 0) out += sep;
        out += values[i];
    }
    return out;
}

std::string status_label(const chat::ChatStore& store,
                         const DesktopConversation& conversation,
                         const DesktopMessage& message) {
    const auto snapshot=store.delivery_state(conversation.conversation_id,message.message_id);
    switch(snapshot.state){
    case chat::DeliveryState::Received:return "received";
    case chat::DeliveryState::Pending:return "pending";
    case chat::DeliveryState::Failed:return message.delivery_error.empty()?"failed":"failed: "+message.delivery_error;
    case chat::DeliveryState::Read:{const auto peers=conversation.participant_user_ids.empty()?0:conversation.participant_user_ids.size()-1;if(peers>1&&snapshot.readers.size()<peers)return "read by "+join_strings(snapshot.readers,",");if(peers>1)return "read by all";return "read";}
    case chat::DeliveryState::Sent:return "sent";
    default:return {};
    }
}

} // namespace

std::string DesktopChatStore::render_selected_transcript() const {
    const auto* conversation = selected_conversation();
    if (conversation == nullptr) return {};

    std::ostringstream out;
    out << "# " << conversation->conversation_id;
    if (!conversation->title.empty()) out << " (" << conversation->title << ")";
    out << "\n";

    const std::size_t tail = conversation->messages.size() > 100 ? conversation->messages.size() - 100 : 0;
    for (std::size_t i = tail; i < conversation->messages.size(); ++i) {
        const auto& message = conversation->messages[i];
        const bool outgoing = message.sender_user_id == current_user_id();
        out << (outgoing ? ">>" : "<<") << " [" << format_time(message.created_at_ms) << "] "
            << message.sender_user_id << " | " << status_label(*this, *conversation, message)
            << " | " << message.message_id << "\n";
        out << "   " << (message.deleted ? std::string("<deleted>") : message.text);
        if (message.edited) out << " (edited)";
        if (message.pinned) out << "\n   [pinned]";
        if (!message.reply_to_message_id.empty()) out << "\n   [reply_to=" << message.reply_to_message_id << "]";
        if (!message.forwarded_from_message_id.empty()) {
            out << "\n   [forwarded_from=" << message.forwarded_from_conversation_id
                << "/" << message.forwarded_from_message_id
                << " sender=" << message.forwarded_from_sender_user_id << "]";
        }
        if (!message.reaction_summary.empty()) out << "\n   [reactions=" << message.reaction_summary << "]";
        if (!message.attachment_id.empty()) {
            out << "\n   [attach=" << message.attachment_id;
            if (!message.filename.empty()) out << " file=" << message.filename;
            if (!message.mime_type.empty()) out << " mime=" << message.mime_type;
            if (message.size_bytes > 0) out << " bytes=" << message.size_bytes;
            out << preview_label(message);
            out << "]";
        }
        out << "\n";
    }
    return out.str();
}

std::string DesktopChatStore::render_selected_timeline_html(const std::string& search_query,
                                                            const std::string& focused_message_id,
                                                            const DesktopBubblePalette& palette) const {
    const auto* conversation = selected_conversation();
    if (conversation == nullptr) return {};

    // M137: bubble visual contract polished to match Telegram desktop —
    // own messages right, peer left; own bubbles render in brand blue with
    // white text; bottom-right of every own bubble carries a tick (✓ sent,
    // ✓✓ read, ⌛ pending, ✕ failed). Colors flow in via DesktopBubblePalette
    // so chat_client_core stays Qt-free and the same renderer covers both
    // light and dark themes.
    std::ostringstream out;
    out << "<html><head><style>"
        << "body{background:" << palette.chat_area_bg
        <<        ";font-family:'Segoe UI','Helvetica Neue',sans-serif;margin:0;padding:14px 18px;color:"
        <<        palette.peer_bubble_text << ";}"
        << ".title{font-weight:600;margin:0 0 14px 0;color:" << palette.primary << ";font-size:14px;}"
        << ".row{clear:both;margin:6px 0;overflow:auto;}"
        << ".bubble{max-width:72%;padding:8px 12px;border-radius:14px;box-shadow:0 1px 2px rgba(0,0,0,.08);}"
        << ".out .bubble{float:right;background:" << palette.own_bubble
        <<                ";color:" << palette.own_bubble_text
        <<                ";border-bottom-right-radius:4px;}"
        << ".in .bubble{float:left;background:" << palette.peer_bubble
        <<                ";color:" << palette.peer_bubble_text
        <<                ";border-bottom-left-radius:4px;}"
        << ".meta{font-size:11px;color:" << palette.text_muted << ";margin-bottom:3px;}"
        << ".out .meta{color:rgba(255,255,255,.78);}"
        << ".meta a{color:" << palette.primary << ";text-decoration:none;}"
        << ".out .meta a{color:rgba(255,255,255,.92);}"
        << ".text{font-size:14px;line-height:1.4;}"
        << ".tick{font-size:11px;float:right;margin-left:8px;letter-spacing:-1px;}"
        << ".tick.sent{color:" << palette.tick_sent << ";}"
        << ".tick.read{color:" << palette.tick_read << ";}"
        << ".out .tick.sent,.out .tick.read{color:rgba(255,255,255,.92);}"
        << ".attach{font-size:12px;margin-top:6px;color:#3a6e5d;background:rgba(255,255,255,.55);padding:4px 6px;border-radius:8px;}"
        << ".out .attach{color:rgba(255,255,255,.92);background:rgba(255,255,255,.18);}"
        << ".failed .bubble{background:" << palette.failed_bubble << ";color:#0f1419;}"
        << ".pending .meta{color:#b88a16;}"
        << ".match .bubble{border:2px solid #f6c344;}"
        << ".focused .bubble{border:3px solid " << palette.primary << ";}"
        << "</style></head><body>";
    out << "<div class='title'>" << html_escape(conversation->conversation_id);
    if (!conversation->title.empty()) out << " - " << html_escape(conversation->title);
    out << "</div>";

    std::unordered_set<std::string> matches;
    if(!search_query.empty())for(const auto& result:search_selected_messages(search_query))matches.insert(result.message_id);
    const std::size_t tail = conversation->messages.size() > 100 ? conversation->messages.size() - 100 : 0;
    for (std::size_t i = tail; i < conversation->messages.size(); ++i) {
        const auto& message = conversation->messages[i];
        const bool outgoing = message.sender_user_id == current_user_id();
        const auto status = status_label(*this, *conversation, message);
        // tick characters mirror Telegram desktop:
        //   - own + pending → ⌛
        //   - own + failed  → ✕
        //   - own + sent    → ✓ (single)
        //   - own + read    → ✓✓ (double)
        //   - incoming      → no tick (caller renders 'received' as plain status)
        const char* tick_char = "";
        const char* tick_class = "";
        if (outgoing) {
            if (message.delivery_state == "pending")      { tick_char = "&#x231b;"; tick_class = "sent"; }      // hourglass
            else if (message.delivery_state == "failed")  { tick_char = "&#x2715;"; tick_class = "sent"; }      // multiplication X
            else if (status.rfind("read", 0) == 0)        { tick_char = "&#x2713;&#x2713;"; tick_class = "read"; } // ✓✓
            else                                          { tick_char = "&#x2713;"; tick_class = "sent"; }      // ✓
        }
        out << "<div class='row " << (outgoing ? "out" : "in");
        if (message.delivery_state == "pending") out << " pending";
        if (message.delivery_state == "failed") out << " failed";
        if (!search_query.empty() && matches.contains(message.message_id)) out << " match";
        if (!focused_message_id.empty() && message.message_id == focused_message_id) out << " focused";
        out << "'><div class='bubble'>";
        out << "<div class='meta'>" << html_escape(format_time(message.created_at_ms))
            << " &middot; " << html_escape(message.sender_user_id)
            << " &middot; " << html_escape(status)
            << " &middot; <a href='msg://" << html_escape(message.message_id) << "'>"
            << html_escape(message.message_id) << "</a></div>";
        out << "<div class='text'>" << html_escape(message.deleted ? std::string("<deleted>") : message.text);
        if (message.edited) out << " <span class='meta'>(edited)</span>";
        if (outgoing) {
            out << "<span class='tick " << tick_class << "'>" << tick_char << "</span>";
        }
        out << "</div>";
        if (message.pinned || !message.reply_to_message_id.empty()
            || !message.forwarded_from_message_id.empty() || !message.reaction_summary.empty()) {
            out << "<div class='attach'>";
            if (message.pinned) out << "pinned ";
            if (!message.reply_to_message_id.empty()) out << "reply_to=" << html_escape(message.reply_to_message_id) << " ";
            if (!message.forwarded_from_message_id.empty()) {
                out << "forwarded_from=" << html_escape(message.forwarded_from_conversation_id)
                    << "/" << html_escape(message.forwarded_from_message_id) << " ";
            }
            if (!message.reaction_summary.empty()) out << "reactions=" << html_escape(message.reaction_summary);
            out << "</div>";
        }
        if (!message.attachment_id.empty()) {
            out << "<div class='attach'>attach=" << html_escape(message.attachment_id);
            if (!message.filename.empty()) out << " file=" << html_escape(message.filename);
            if (!message.mime_type.empty()) out << " mime=" << html_escape(message.mime_type);
            if (message.size_bytes > 0) out << " bytes=" << message.size_bytes;
            out << html_escape(preview_label(message)) << "</div>";
        }
        out << "</div></div>";
    }
    out << "</body></html>";
    return out.str();
}

std::string DesktopChatStore::render_conversation_summary() const {
    std::ostringstream out;
    for (const auto& conversation : conversation_view()) {
        out << conversation.conversation_id;
        if (!conversation.title.empty()) out << " (" << conversation.title << ")";
        if (conversation.unread_count > 0) out << " unread=" << conversation.unread_count;
        if (!conversation.last_message_id.empty()) out << " cursor=" << conversation.last_message_id;
        if (conversation.sync_version > 0) out << " version=" << conversation.sync_version;
        out << "\n";
    }
    return out.str();
}

} // namespace telegram_like::client::app_desktop
