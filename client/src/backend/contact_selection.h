#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace telegram_like::client::backend {
inline constexpr std::size_t max_contact_selection = 10000;
inline constexpr std::size_t max_contact_id_length = 128;

namespace detail {
inline bool read_contact_scalar(std::string_view text, std::size_t& offset, std::uint32_t& scalar) noexcept {
    const auto lead = static_cast<unsigned char>(text[offset]);
    std::size_t width = 0;
    std::uint32_t minimum = 0;
    if (lead < 0x80) {
        width = 1;
        scalar = lead;
    } else if (lead >= 0xc2 && lead <= 0xdf) {
        width = 2;
        scalar = lead & 0x1f;
        minimum = 0x80;
    } else if (lead >= 0xe0 && lead <= 0xef) {
        width = 3;
        scalar = lead & 0x0f;
        minimum = 0x800;
    } else if (lead >= 0xf0 && lead <= 0xf4) {
        width = 4;
        scalar = lead & 0x07;
        minimum = 0x10000;
    } else {
        return false;
    }
    if (width > text.size() - offset) {
        return false;
    }
    for (std::size_t index = 1; index < width; ++index) {
        const auto next = static_cast<unsigned char>(text[offset + index]);
        if ((next & 0xc0) != 0x80) {
            return false;
        }
        scalar = (scalar << 6) | (next & 0x3f);
    }
    if (scalar < minimum || scalar > 0x10ffff || (scalar >= 0xd800 && scalar <= 0xdfff)) {
        return false;
    }
    offset += width;
    return true;
}

inline bool contact_id_space(std::uint32_t scalar) noexcept {
    return scalar == 0x20 || scalar == 0xa0 || scalar == 0x1680 || (scalar >= 0x2000 && scalar <= 0x200a) ||
           scalar == 0x2028 || scalar == 0x2029 || scalar == 0x202f || scalar == 0x205f || scalar == 0x3000;
}
} // namespace detail

[[nodiscard]] inline bool valid_contact_user_id(std::string_view value) noexcept {
    if (value.empty()) {
        return false;
    }
    std::size_t offset = 0;
    std::size_t count = 0;
    std::uint32_t scalar = 0;
    while (offset < value.size()) {
        if (!detail::read_contact_scalar(value, offset, scalar) || ++count > max_contact_id_length || scalar < 32 ||
            (scalar >= 127 && scalar <= 159) || (count == 1 && detail::contact_id_space(scalar))) {
            return false;
        }
    }
    return !detail::contact_id_space(scalar);
}

[[nodiscard]] inline std::optional<std::vector<std::string>>
normalized_contact_selection(const std::vector<std::string>& user_ids) {
    if (user_ids.empty() || user_ids.size() > max_contact_selection) {
        return std::nullopt;
    }
    std::vector<std::string> result;
    std::unordered_set<std::string> seen;
    result.reserve(user_ids.size());
    seen.reserve(user_ids.size());
    for (const auto& id : user_ids) {
        if (!valid_contact_user_id(id)) {
            return std::nullopt;
        }
        if (seen.insert(id).second) {
            result.push_back(id);
        }
    }
    return result;
}
} // namespace telegram_like::client::backend
