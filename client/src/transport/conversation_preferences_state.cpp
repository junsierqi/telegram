#include "transport/conversation_preferences_state.h"

#include <cmath>
#include <limits>

namespace telegram_like::client::transport {
namespace {
std::optional<long long> integer(const JsonObject& fields, const char* name, double minimum, double maximum) {
    const auto* value = find_member(fields, name);
    const auto* number = value ? std::get_if<double>(&value->storage) : nullptr;
    if (!number || !std::isfinite(*number) || *number < minimum || *number > maximum
            || std::floor(*number) != *number) {
        return std::nullopt;
    }
    return static_cast<long long>(*number);
}
} // namespace

std::optional<backend::ConversationPreferencesState> parse_conversation_preferences_state(const JsonObject& fields) {
    const auto* value = find_member(fields, "preferences_state");
    const auto* state = value ? value->as_object() : nullptr;
    if (!state) {
        return std::nullopt;
    }
    const auto* pinned_value = find_member(*state, "pinned");
    const auto* archived_value = find_member(*state, "archived");
    const auto* pinned = pinned_value ? std::get_if<bool>(&pinned_value->storage) : nullptr;
    const auto* archived = archived_value ? std::get_if<bool>(&archived_value->storage) : nullptr;
    const auto mute = integer(*state, "muted_until_ms", -9007199254740991.0, 9007199254740991.0);
    const auto version = integer(*state, "version", 0, (std::numeric_limits<int>::max)());
    backend::ConversationPreferencesState result;
    result.conversation_id = string_or_empty(*state, "conversation_id");
    result.user_id = string_or_empty(*state, "user_id");
    if (!pinned || !archived || !mute || !version || result.conversation_id.empty() || result.user_id.empty()) {
        return std::nullopt;
    }
    if (const auto* mark = find_member(*state, "unread_mark")) {
        const auto* unread_mark = std::get_if<bool>(&mark->storage);
        if (!unread_mark) {
            return std::nullopt;
        }
        result.unread_mark = *unread_mark;
    }
    result.pinned = *pinned;
    result.archived = *archived;
    result.muted_until_ms = *mute;
    result.version = static_cast<int>(*version);
    return result;
}

bool valid_conversation_preferences_state(const JsonObject& fields) {
    const auto* value = find_member(fields, "preferences_state");
    return !value || std::holds_alternative<std::nullptr_t>(value->storage)
        || parse_conversation_preferences_state(fields).has_value();
}

} // namespace telegram_like::client::transport
