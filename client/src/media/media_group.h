#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_set>

namespace telegram_like::client::media {

inline constexpr std::size_t media_group_max_items = 10;

[[nodiscard]] inline bool valid_media_group_id(std::string_view identifier) {
    constexpr std::string_view prefix = "media_group_";
    return identifier.empty() || (identifier.starts_with(prefix)
        && identifier.size() == prefix.size() + 32
        && std::all_of(identifier.begin() + prefix.size(), identifier.end(), [](char byte) {
            return (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f');
        }));
}

// A partial history or member deletion may leave a single member. Never infer
// grouping from adjacent photos that have no authoritative identity.
template <typename Range, typename IsPhoto>
[[nodiscard]] bool valid_media_groups(const Range& messages, IsPhoto is_photo) {
    std::unordered_set<std::string> completed;
    std::string previous;
    std::size_t count = 0;
    for (const auto& message : messages) {
        const auto& identifier = message.grouped_id;
        if (!valid_media_group_id(identifier) || (!identifier.empty() && !is_photo(message))) {
            return false;
        }
        if (identifier != previous) {
            if (!previous.empty()) {
                completed.insert(previous);
            }
            if (!identifier.empty() && completed.contains(identifier)) {
                return false;
            }
            previous = identifier;
            count = 0;
        }
        if (!identifier.empty() && ++count > media_group_max_items) {
            return false;
        }
    }
    return true;
}

} // namespace telegram_like::client::media
