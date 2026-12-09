#pragma once

#include "backend/backend_models.h"
#include "transport/json_value.h"

namespace telegram_like::client::transport {

[[nodiscard]] inline std::optional<backend::PinMessageAction> read_pin_action(const JsonObject& payload) {
    const auto* member = find_member(payload, "pin_action");
    const auto* action = member ? member->as_object() : nullptr;
    if (!action || action->size() != 2) {
        return std::nullopt;
    }
    const auto* target = find_member(*action, "message_id");
    const auto* message = target ? target->as_string() : nullptr;
    const auto* value = find_member(*action, "notify_members");
    const auto* notify = value ? std::get_if<bool>(&value->storage) : nullptr;
    if (!message || message->empty() || !notify) {
        return std::nullopt;
    }
    return backend::PinMessageAction{*message, *notify};
}

[[nodiscard]] inline bool has_pin_action(const JsonObject& payload) {
    const auto* value = find_member(payload, "pin_action");
    return value && !std::holds_alternative<std::nullptr_t>(value->storage);
}

// The shared metadata pass also covers exports, whose authored entries do not
// contain a full delivery envelope. Concrete message contexts are checked below.
[[nodiscard]] inline bool valid_pin_action_metadata(const JsonValue& value) {
    if (const auto* object = value.as_object()) {
        if (has_pin_action(*object) && !read_pin_action(*object)) {
            return false;
        }
        for (const auto& entry : *object) {
            if (!valid_pin_action_metadata(entry.second)) {
                return false;
            }
        }
    } else if (const auto* array = value.as_array()) {
        for (const auto& child : *array) {
            if (!valid_pin_action_metadata(child)) {
                return false;
            }
        }
    }
    return true;
}

[[nodiscard]] inline bool valid_pin_action_message(const JsonObject& payload) {
    if (!has_pin_action(payload)) {
        return true;
    }
    const auto action = read_pin_action(payload);
    const auto id = string_or_empty(payload, "message_id");
    const auto* value = find_member(payload, "silent");
    const auto* silent = value ? std::get_if<bool>(&value->storage) : nullptr;
    if (!action || id.empty() || id == action->message_id || !silent || *silent == action->notify_members
            || string_or_empty(payload, "reply_to_message_id") != action->message_id) {
        return false;
    }
    for (const auto* field : {"deleted", "scheduled"}) {
        if (const auto* member = find_member(payload, field)) {
            const auto* flag = std::get_if<bool>(&member->storage);
            if (!flag || *flag) {
                return false;
            }
        }
    }
    if (const auto* call = find_member(payload, "call_action"); call
            && !std::holds_alternative<std::nullptr_t>(call->storage)) {
        return false;
    }
    if (const auto* kind = find_member(payload, "kind"); kind
            && (!kind->is_string() || *kind->as_string() != "message_deliver")) {
        return false;
    }
    return true;
}

} // namespace telegram_like::client::transport
