#pragma once

#include "backend/backend_models.h"
#include "transport/json_value.h"

#include <optional>

namespace telegram_like::client::transport {

// Parsing validates the wire shape; the account owner additionally checks identity.
[[nodiscard]] std::optional<backend::ConversationUnreadState> parse_conversation_unread_state(
    const JsonObject& envelope);

} // namespace telegram_like::client::transport
