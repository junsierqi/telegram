#pragma once

#include <algorithm>
#include <string>
#include <string_view>

namespace telegram_like::client::backend {

[[nodiscard]] inline bool valid_invitation_token(std::string_view token) {
    return token.size() == 36 && token.starts_with("iv1_")
        && std::all_of(token.begin() + 4, token.end(), [](unsigned char value) {
            return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z')
                || (value >= '0' && value <= '9') || value == '_' || value == '-';
        });
}

[[nodiscard]] inline std::string invitation_token_from_link(std::string_view url) {
    constexpr std::string_view prefix = "telegram-like://join/";
    if (!url.starts_with(prefix) || !valid_invitation_token(url.substr(prefix.size()))) {
        return {};
    }
    return std::string(url.substr(prefix.size()));
}

} // namespace telegram_like::client::backend
