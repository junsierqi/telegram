#include "transport/conversation_unread_state.h"

#include <limits>

namespace telegram_like::client::transport {
std::optional<backend::ConversationUnreadState> parse_conversation_unread_state(const JsonObject& envelope) {
    const auto* value = find_member(envelope, "unread_state");
    const auto* fields = value ? value->as_object() : nullptr;
    if (!fields) {
        return std::nullopt;
    }
    const auto count = read_nonnegative_integer(*fields, "unread_count");
    const auto version = read_nonnegative_integer(*fields, "version", (std::numeric_limits<int>::max)());
    const auto* marker = find_member(*fields, "last_read_message_id");
    backend::ConversationUnreadState result;
    result.conversation_id = string_or_empty(*fields, "conversation_id");
    result.user_id = string_or_empty(*fields, "user_id");
    if (!count || !version || result.conversation_id.empty() || result.user_id.empty()
            || !marker || !marker->is_string()) {
        return std::nullopt;
    }
    result.unread_count = *count;
    result.version = static_cast<int>(*version);
    result.last_read_message_id = *marker->as_string();
    return result;
}

} // namespace telegram_like::client::transport
