#pragma once

#include "calls/call_message.h"
#include "transport/json_value.h"

#include <cmath>

namespace telegram_like::client::transport {

[[nodiscard]] inline std::optional<calls::CallMessage> read_call_message(const JsonObject& payload) {
    const auto* member = find_member(payload, "call_action");
    const auto* action = member ? member->as_object() : nullptr;
    if (!action) {
        return std::nullopt;
    }
    const auto* duration = find_member(*action, "duration_ms");
    const auto* number = duration ? std::get_if<double>(&duration->storage) : nullptr;
    if (!number || !std::isfinite(*number) || *number < 0 ||
        *number > static_cast<double>(calls::max_call_duration_ms) || std::floor(*number) != *number) {
        return std::nullopt;
    }
    return calls::normalized_call_message(calls::CallMessage{
        string_or_empty(*action, "call_id"),
        string_or_empty(*action, "kind"),
        string_or_empty(*action, "outcome"),
        static_cast<long long>(*number),
    });
}

[[nodiscard]] inline std::string call_message_json(const calls::CallMessage& value) {
    if (!calls::valid_call_message(value)) {
        return {};
    }
    // All strings are restricted to safe identifiers or fixed vocabulary above.
    return "{\"call_id\":\"" + value.call_id + "\",\"kind\":\"" + value.kind + "\",\"outcome\":\"" + value.outcome +
           "\",\"duration_ms\":" + std::to_string(value.duration_ms) + "}";
}

} // namespace telegram_like::client::transport
