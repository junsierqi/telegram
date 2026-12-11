#pragma once

#include <string_view>

namespace telegram_like::client::backend {

// An operation key identifies one immutable send intent, never an authorization.
[[nodiscard]] inline bool valid_send_request_id(std::string_view value) noexcept {
    const auto alphanumeric = [](unsigned char character) {
        return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
               (character >= '0' && character <= '9');
    };
    if (value.empty() || value.size() > 128 || !alphanumeric(value.front())) {
        return false;
    }
    for (const unsigned char character : value) {
        if (!alphanumeric(character) && character != '_' && character != '-' && character != '.') {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool valid_text_send_request_id(std::string_view value) noexcept {
    return valid_send_request_id(value);
}

} // namespace telegram_like::client::backend
