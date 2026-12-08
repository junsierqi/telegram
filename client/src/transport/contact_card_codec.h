#pragma once

#include "backend/backend_models.h"
#include "transport/json_value.h"

namespace telegram_like::client::transport {

inline std::optional<backend::ContactCard> read_contact_card(const JsonObject& object) {
    const auto* value = find_member(object, "contact_card");
    const auto* card = value ? value->as_object() : nullptr;
    if (!card) {
        return std::nullopt;
    }
    const auto* details = find_member(*card, "vcard");
    if (details && (!details->is_string() || details->as_string()->size() > 32 * 1024)) {
        return std::nullopt;
    }
    return backend::ContactCard{
        string_or_empty(*card, "user_id"),
        string_or_empty(*card, "display_name"),
        string_or_empty(*card, "username"),
        details ? *details->as_string() : std::string{},
    };
}

inline std::optional<backend::ContactCard> read_envelope_contact_card(std::string_view envelope) {
    JsonValue root;
    if (!JsonParser(envelope).parse(root) || !root.is_object()) return std::nullopt;
    const auto* payload = find_member(*root.as_object(), "payload");
    return payload && payload->is_object() ? read_contact_card(*payload->as_object()) : std::nullopt;
}

}  // namespace telegram_like::client::transport
