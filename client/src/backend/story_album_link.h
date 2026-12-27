#pragma once

#include <algorithm>
#include <string>
#include <string_view>

namespace telegram_like::client::backend {

[[nodiscard]] inline std::string story_album_id_from_public_link(std::string_view url) {
    constexpr std::string_view prefix = "telegram-like://user/";
    if (!url.starts_with(prefix)) {
        return {};
    }
    const auto separator = url.find("/a/", prefix.size());
    if (separator == std::string_view::npos) {
        return {};
    }
    const auto username = url.substr(prefix.size(), separator - prefix.size());
    const auto id = url.substr(separator + 3);
    const auto lower = [](char value) { return value >= 'a' && value <= 'z'; };
    const auto digit = [](char value) { return value >= '0' && value <= '9'; };
    if (username.size() < 3 || username.size() > 32
        || !(lower(username.front()) || digit(username.front()) || username.front() == '_')
        || !std::all_of(username.begin(), username.end(), [&](char value) {
            return lower(value) || digit(value) || value == '_' || value == '.' || value == '-';
        }) || id.size() != 38 || !id.starts_with("album_")
        || !std::all_of(id.begin() + 6, id.end(), [&](char value) {
            return digit(value) || (value >= 'a' && value <= 'f');
        })) {
        return {};
    }
    return std::string(id);
}

} // namespace telegram_like::client::backend
