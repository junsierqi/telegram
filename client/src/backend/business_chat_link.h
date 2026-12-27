#pragma once

#include <algorithm>
#include <string>
#include <string_view>

namespace telegram_like::client::backend {

[[nodiscard]] inline std::string business_chat_link_id(std::string_view url) {
    constexpr std::string_view prefix = "telegram-like://business/";
    if (!url.starts_with(prefix)) {
        return {};
    }
    const auto id = url.substr(prefix.size());
    if (id.size() != 32 || !std::all_of(id.begin(), id.end(), [](char value) {
            return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
        })) {
        return {};
    }
    return std::string(id);
}

} // namespace telegram_like::client::backend
