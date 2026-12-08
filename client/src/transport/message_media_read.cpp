#include "transport/message_media_read.h"

namespace telegram_like::client::transport {

std::optional<bool> read_media_unread(const JsonObject& fields) {
    const auto* value = find_member(fields, "media_unread");
    const auto* flag = value ? std::get_if<bool>(&value->storage) : nullptr;
    return flag ? std::optional<bool>(*flag) : std::nullopt;
}

std::optional<backend::MessageMediaReadTarget> read_media_read_update(const JsonObject& envelope) {
    const auto* value = find_member(envelope, "payload");
    const auto* fields = value ? value->as_object() : nullptr;
    if (string_or_empty(envelope, "type") != "message_media_read_update" || !fields
            || read_media_unread(*fields) != std::optional<bool>(false)) {
        return std::nullopt;
    }
    backend::MessageMediaReadTarget result {
        string_or_empty(*fields, "conversation_id"), string_or_empty(*fields, "message_id"),
        string_or_empty(*fields, "attachment_id"),
    };
    if (result.conversation_id.empty() || result.conversation_id.size() > 256
            || result.message_id.empty() || result.message_id.size() > 256
            || result.attachment_id.empty() || result.attachment_id.size() > 256) {
        return std::nullopt;
    }
    return result;
}

} // namespace telegram_like::client::transport
