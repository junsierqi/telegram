#pragma once

#include "backend/backend_models.h"
#include "transport/json_value.h"

namespace telegram_like::client::transport {

[[nodiscard]] bool valid_message_mention_metadata(const JsonValue& value);

// Absence/null is compatible with legacy providers. Present malformed metadata
// returns false so the enclosing operation can reject it before changing state.
[[nodiscard]] bool read_message_mention_status(
    const JsonObject& fields, std::optional<backend::MessageMentionStatus>& result);
[[nodiscard]] bool read_conversation_mention_state(
    const JsonObject& fields, std::optional<backend::ConversationMentionState>& result);
[[nodiscard]] std::optional<backend::MessageMentionsResult> read_message_mentions_update(
    const JsonObject& envelope, const std::string& session_id, const std::string& user_id);

} // namespace telegram_like::client::transport
