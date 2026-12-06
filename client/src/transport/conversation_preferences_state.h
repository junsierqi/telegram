#pragma once

#include "backend/backend_models.h"
#include "transport/json_value.h"

#include <optional>

namespace telegram_like::client::transport {

std::optional<backend::ConversationPreferencesState> parse_conversation_preferences_state(const JsonObject& fields);
bool valid_conversation_preferences_state(const JsonObject& fields);

} // namespace telegram_like::client::transport
