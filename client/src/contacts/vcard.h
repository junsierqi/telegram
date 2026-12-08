#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace telegram_like::client::contacts {

inline constexpr std::size_t MAX_VCARD_BYTES = 32 * 1024;

enum class VcardFieldType {
    Phone,
    PhoneMain,
    PhoneHome,
    PhoneMobile,
    PhoneWork,
    PhoneOther,
    Email,
    Address,
    Url,
    Note,
    Birthday,
    Organization,
    Name,
};

struct VcardField {
    VcardFieldType type;
    std::string value;
};

// Display-only projection. Unknown properties never resolve accounts or resources.
// Invalid, oversized or unsupported documents produce no display fields.
std::vector<VcardField> parse_vcard(std::string_view document);

}  // namespace telegram_like::client::contacts
