#pragma once

#include <optional>
#include <string>

namespace telegram_like::client::backend {
// Production intervals in seconds, matching the desktop schedule picker.
[[nodiscard]] constexpr bool valid_schedule_repeat_period(int value) noexcept {
    switch (value) {
    case 0:
    case 86400:
    case 604800:
    case 1209600:
    case 2592000:
    case 7862400:
    case 15724800:
    case 31536000:
        return true;
    default:
        return false;
    }
}

// Portable send intent. The provider authorizes peer/reply/media and time;
// these values neither grant permissions nor assert delivery.
struct MessageSendOptions {
    std::string reply_to_message_id;
    bool silent = false;
    long long scheduled_at_ms = 0;
    int schedule_repeat_period = 0;
    // Text policy. Media keeps the default and uses its separate optional policy.
    bool clear_draft = true;
    // Absence retains legacy media preservation; either Boolean is explicit.
    std::optional<bool> media_clear_draft;

    [[nodiscard]] bool is_default() const noexcept {
        return reply_to_message_id.empty() && !silent && scheduled_at_ms == 0
            && schedule_repeat_period == 0 && clear_draft && !media_clear_draft.has_value();
    }
    bool operator==(const MessageSendOptions&) const = default;
};

[[nodiscard]] inline bool valid_message_send_options(const MessageSendOptions& value) noexcept {
    return value.scheduled_at_ms >= 0 && valid_schedule_repeat_period(value.schedule_repeat_period) &&
           (value.schedule_repeat_period == 0 || value.scheduled_at_ms > 0);
}
} // namespace telegram_like::client::backend
