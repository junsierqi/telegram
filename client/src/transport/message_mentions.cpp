#include "transport/message_mentions.h"

#include <limits>
#include <set>

namespace telegram_like::client::transport {
namespace {

bool version(const JsonObject& fields, int& result) {
    const auto number = read_nonnegative_integer(fields, "version", (std::numeric_limits<int>::max)());
    if (!number) {
        return false;
    }
    result = static_cast<int>(*number);
    return true;
}

bool boolean(const JsonObject& fields, const char* key, bool& result) {
    const auto* value = find_member(fields, key);
    const auto* flag = value ? std::get_if<bool>(&value->storage) : nullptr;
    if (!flag) {
        return false;
    }
    result = *flag;
    return true;
}

bool identifier(const std::string& value) {
    return !value.empty() && value.size() <= 256;
}

} // namespace

bool valid_message_mention_metadata(const JsonValue& value) {
    if (const auto* object = value.as_object()) {
        std::optional<backend::MessageMentionStatus> status;
        std::optional<backend::ConversationMentionState> state;
        if (!read_message_mention_status(*object, status)
                || !read_conversation_mention_state(*object, state)) {
            return false;
        }
        for (const auto& [key, child] : *object) {
            if (!valid_message_mention_metadata(child)) {
                return false;
            }
        }
    } else if (const auto* array = value.as_array()) {
        for (const auto& child : *array) {
            if (!valid_message_mention_metadata(child)) {
                return false;
            }
        }
    }
    return true;
}

bool read_message_mention_status(
        const JsonObject& fields, std::optional<backend::MessageMentionStatus>& result) {
    result.reset();
    const auto* value = find_member(fields, "mention_status");
    if (!value || std::holds_alternative<std::nullptr_t>(value->storage)) {
        return true;
    }
    const auto* object = value->as_object();
    backend::MessageMentionStatus status;
    if (!object || !identifier(status.user_id = string_or_empty(*object, "user_id"))
            || !boolean(*object, "mentioned", status.mentioned)
            || !boolean(*object, "unread", status.unread)
            || !boolean(*object, "pinned", status.pinned) || !version(*object, status.version)
            || (status.unread && !status.mentioned)) {
        return false;
    }
    result = std::move(status);
    return true;
}

bool read_conversation_mention_state(
        const JsonObject& fields, std::optional<backend::ConversationMentionState>& result) {
    result.reset();
    const auto* value = find_member(fields, "mention_state");
    if (!value || std::holds_alternative<std::nullptr_t>(value->storage)) {
        return true;
    }
    const auto* object = value->as_object();
    backend::ConversationMentionState state;
    const auto unread = object ? read_nonnegative_integer(*object, "unread_count") : std::nullopt;
    const auto pinned = object ? read_nonnegative_integer(*object, "pinned_unread_count") : std::nullopt;
    if (!object || !identifier(state.conversation_id = string_or_empty(*object, "conversation_id"))
            || !identifier(state.user_id = string_or_empty(*object, "user_id"))
            || !unread || !pinned || *pinned > *unread || !version(*object, state.version)) {
        return false;
    }
    state.unread_count = *unread;
    state.pinned_unread_count = *pinned;
    result = std::move(state);
    return true;
}

std::optional<backend::MessageMentionsResult> read_message_mentions_update(
        const JsonObject& envelope, const std::string& session_id, const std::string& user_id) {
    const auto type = string_or_empty(envelope, "type");
    if ((type != "conversation_mentions_updated" && type != "message_mentions_read_response")
            || !identifier(session_id) || !identifier(user_id)
            || string_or_empty(envelope, "session_id") != session_id) {
        return std::nullopt;
    }
    const auto* value = find_member(envelope, "payload");
    const auto* object = value ? value->as_object() : nullptr;
    std::optional<backend::ConversationMentionState> state;
    if (!object || !read_conversation_mention_state(*object, state) || !state
            || state->user_id != user_id
            || string_or_empty(*object, "conversation_id") != state->conversation_id) {
        return std::nullopt;
    }
    const auto* rows_value = find_member(*object, "messages");
    const auto* rows = rows_value ? rows_value->as_array() : nullptr;
    if (!rows || rows->size() > 100) {
        return std::nullopt;
    }
    backend::MessageMentionsResult result;
    result.state = *state;
    std::set<std::string> seen;
    for (const auto& row : *rows) {
        const auto* fields = row.as_object();
        std::optional<backend::MessageMentionStatus> status;
        const auto id = fields ? string_or_empty(*fields, "message_id") : std::string();
        if (!fields || !identifier(id) || !seen.insert(id).second
                || !read_message_mention_status(*fields, status) || !status
                || status->user_id != user_id || status->version != state->version) {
            return std::nullopt;
        }
        result.messages.push_back({id, *status});
    }
    result.ok = true;
    return result;
}

} // namespace telegram_like::client::transport
