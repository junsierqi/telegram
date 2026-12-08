#pragma once

#include "backend/backend_models.h"
#include "transport/json_value.h"

#include <optional>

namespace telegram_like::client::transport {

// Unknown/legacy optional flags never become fabricated unread media.
[[nodiscard]] std::optional<bool> read_media_unread(const JsonObject& fields);
// The transport/UI caller binds the envelope to its current account/session.
// Only a typed false receipt with complete message/body identity is accepted.
[[nodiscard]] std::optional<backend::MessageMediaReadTarget> read_media_read_update(
    const JsonObject& envelope);

} // namespace telegram_like::client::transport
