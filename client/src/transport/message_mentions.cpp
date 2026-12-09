#include "transport/message_mentions.h"

#include <cmath>
#include <limits>
#include <set>

namespace telegram_like::client::transport {
namespace {

bool nonnegative_integer(const JsonObject& fields, const char* key, long long& result) {
    const auto* value = find_member(fields, key);
    const auto* number = value ? std::get_if<double>(&value->storage) : nullptr;
    if (!number || !std::isfinite(*number) || *number < 0 || *number > 9007199254740991.0
            || std::floor(*number) != *number) {
        return false;
    }
    result = static_cast<long long>(*number);
    return true;
}

bool version(const JsonObject& fields, int& result) {
    long long number = 0;
    if (!nonnegative_integer(fields, "version", number) || number > std::numeric_limits<int>::max()) {
        return false;
    }
    result = static_cast<int>(number);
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
    if (!object || !identifier(state.conversation_id = string_or_empty(*object, "conversation_id"))
            || !identifier(state.user_id = string_or_empty(*object, "user_id"))
            || !nonnegative_integer(*object, "unread_count", state.unread_count)
            || !nonnegative_integer(*object, "pinned_unread_count", state.pinned_unread_count)
            || state.pinned_unread_count > state.unread_count || !version(*object, state.version)) {
        return false;
    }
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
