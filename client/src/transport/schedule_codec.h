#pragma once

#include "backend/message_send_options.h"
#include "transport/json_value.h"

#include <cmath>
#include <limits>
#include <optional>

namespace telegram_like::client::transport {
// Missing metadata is the legacy one-off default. A malformed value is an error.
[[nodiscard]] inline std::optional<int> read_schedule_repeat_period(const JsonObject& object) {
    const auto* value = find_member(object, "schedule_repeat_period");
    if (!value) {
        return 0;
    }
    const auto* number = std::get_if<double>(&value->storage);
    if (!number || !std::isfinite(*number) || *number < 0 || *number > (std::numeric_limits<int>::max)() ||
        std::trunc(*number) != *number) {
        return std::nullopt;
    }
    const auto period = static_cast<int>(*number);
    return backend::valid_schedule_repeat_period(period) ? std::optional<int>(period) : std::nullopt;
}
// Validate once before projecting typed fields, including nested sync/cache rows.
[[nodiscard]] inline bool valid_schedule_repeat_metadata(const JsonValue& value) {
    if (const auto* object = value.as_object()) {
        if (!read_schedule_repeat_period(*object)) {
            return false;
        }
        for (const auto& entry : *object) {
            if (!valid_schedule_repeat_metadata(entry.second)) {
                return false;
            }
        }
    } else if (const auto* array = value.as_array()) {
        for (const auto& child : *array) {
            if (!valid_schedule_repeat_metadata(child)) {
                return false;
            }
        }
    }
    return true;
}
} // namespace telegram_like::client::transport
