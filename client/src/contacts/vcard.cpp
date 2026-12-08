#include "contacts/vcard.h"

#include <array>
#include <optional>
#include <utility>

namespace telegram_like::client::contacts {
namespace {

std::string uppercase(std::string_view value) {
    std::string result(value);
    for (auto& character : result) {
        if (character >= 'a' && character <= 'z') {
            character -= 'a' - 'A';
        }
    }
    return result;
}

std::string_view trim(std::string_view value) {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t' || value.front() == '\r')) {
        value.remove_prefix(1);
    }
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t' || value.back() == '\r')) {
        value.remove_suffix(1);
    }
    return value;
}

bool valid_text(std::string_view value) {
    for (std::size_t offset = 0; offset < value.size();) {
        const auto first = static_cast<unsigned char>(value[offset++]);
        if (first < 0x80) {
            if ((first < 0x20 && first != '\r' && first != '\n' && first != '\t') || first == 0x7f) {
                return false;
            }
            continue;
        }
        const int length = first >= 0xc2 && first <= 0xdf ? 2
            : first >= 0xe0 && first <= 0xef ? 3 : first >= 0xf0 && first <= 0xf4 ? 4 : 0;
        if (!length || offset + length - 1 > value.size()) {
            return false;
        }
        unsigned int scalar = first & (0x7f >> length);
        for (int index = 1; index < length; ++index) {
            const auto next = static_cast<unsigned char>(value[offset++]);
            if ((next & 0xc0) != 0x80) {
                return false;
            }
            scalar = (scalar << 6) | (next & 0x3f);
        }
        if ((length == 3 && scalar < 0x800) || (length == 4 && scalar < 0x10000)
            || (scalar >= 0xd800 && scalar <= 0xdfff) || scalar > 0x10ffff) {
            return false;
        }
    }
    return true;
}

std::vector<std::string> tokens(std::string_view header) {
    std::vector<std::string> result;
    std::size_t start = 0;
    for (std::size_t index = 0; index <= header.size(); ++index) {
        if (index == header.size() || header[index] == ';' || header[index] == ',') {
            auto token = trim(header.substr(start, index - start));
            std::string normalized;
            for (const auto character : token) {
                if (character != '"') {
                    normalized.push_back(character);
                }
            }
            result.push_back(uppercase(normalized));
            start = index + 1;
        }
    }
    return result;
}

bool has_token(const std::vector<std::string>& attributes, std::string_view value) {
    for (const auto& token : attributes) {
        if (token == value || token == "TYPE=" + std::string(value)) {
            return true;
        }
    }
    return false;
}

bool quoted_printable(std::string_view line) {
    const auto colon = line.find(':');
    const auto attributes = tokens(line.substr(0, colon));
    for (const auto& attribute : attributes) {
        if (attribute == "ENCODING=QUOTED-PRINTABLE") {
            return true;
        }
    }
    return false;
}

int hex_value(char value) {
    if (value >= '0' && value <= '9') {
        return value - '0';
    }
    if (value >= 'A' && value <= 'F') {
        return value - 'A' + 10;
    }
    if (value >= 'a' && value <= 'f') {
        return value - 'a' + 10;
    }
    return -1;
}

std::string decode(std::string_view value, bool encoded, bool structured) {
    std::string bytes;
    for (std::size_t index = 0; index < value.size(); ++index) {
        if (encoded && value[index] == '=' && index + 2 < value.size()) {
            const auto high = hex_value(value[index + 1]);
            const auto low = hex_value(value[index + 2]);
            if (high >= 0 && low >= 0) {
                bytes.push_back(static_cast<char>((high << 4) | low));
                index += 2;
                continue;
            }
        }
        bytes.push_back(value[index]);
    }
    if (!valid_text(bytes)) {
        return {};
    }
    std::string result;
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        const auto character = bytes[index];
        if (character == '\\' && index + 1 < bytes.size()) {
            const auto escaped = bytes[index + 1];
            if (escaped == 'n' || escaped == 'N') {
                result.push_back('\n');
                ++index;
                continue;
            }
            if (escaped == '\\' || escaped == ';' || escaped == ',') {
                result.push_back(escaped);
                ++index;
                continue;
            }
        }
        if (structured && character == ';') {
            if (!result.empty() && result.back() != ' ') {
                result.push_back(' ');
            }
        } else {
            result.push_back(character);
        }
    }
    return std::string(trim(result));
}

VcardFieldType phone_type(const std::vector<std::string>& attributes) {
    if (has_token(attributes, "PREF") || has_token(attributes, "PREF=1")) {
        return VcardFieldType::PhoneMain;
    }
    if (has_token(attributes, "HOME")) {
        return VcardFieldType::PhoneHome;
    }
    if (has_token(attributes, "WORK")) {
        return VcardFieldType::PhoneWork;
    }
    if (has_token(attributes, "CELL") || has_token(attributes, "MOBILE")) {
        return VcardFieldType::PhoneMobile;
    }
    if (has_token(attributes, "OTHER")) {
        return VcardFieldType::PhoneOther;
    }
    return VcardFieldType::Phone;
}

}  // namespace

std::vector<VcardField> parse_vcard(std::string_view document) {
    if (document.empty() || document.size() > MAX_VCARD_BYTES || !valid_text(document)) {
        return {};
    }
    if (document.starts_with("\xef\xbb\xbf")) {
        document.remove_prefix(3);
    }
    std::vector<std::string> lines;
    while (!document.empty()) {
        const auto end = document.find('\n');
        auto line = document.substr(0, end);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (!lines.empty() && !lines.back().empty() && lines.back().back() == '='
            && quoted_printable(lines.back())) {
            lines.back().pop_back();
            if (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
                line.remove_prefix(1);
            }
            lines.back().append(line);
        } else if (!lines.empty() && !line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            lines.back().append(line.substr(1));
        } else if (!trim(line).empty()) {
            lines.emplace_back(line);
        }
        if (end == std::string_view::npos) {
            break;
        }
        document.remove_prefix(end + 1);
    }
    if (lines.size() < 3 || uppercase(trim(lines.front())) != "BEGIN:VCARD"
        || uppercase(trim(lines.back())) != "END:VCARD") {
        return {};
    }
    std::array<std::optional<std::string>, 13> values;
    bool version_seen = false;
    bool formatted_name_seen = false;
    for (std::size_t index = 1; index + 1 < lines.size(); ++index) {
        const auto& line = lines[index];
        const auto colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        const auto attributes = tokens(std::string_view(line).substr(0, colon));
        auto property = attributes.front();
        if (const auto group = property.rfind('.'); group != std::string::npos) {
            property.erase(0, group + 1);
        }
        const auto value = std::string_view(line).substr(colon + 1);
        if (property == "BEGIN" || property == "END") {
            return {};
        }
        if (property == "VERSION") {
            if (version_seen || (value != "2.1" && value != "3.0" && value != "4.0")) {
                return {};
            }
            version_seen = true;
            continue;
        }
        std::optional<VcardFieldType> type;
        if (property == "TEL") {
            type = phone_type(attributes);
        } else if (property == "EMAIL") {
            type = VcardFieldType::Email;
        } else if (property == "ADR") {
            type = VcardFieldType::Address;
        } else if (property == "URL") {
            type = VcardFieldType::Url;
        } else if (property == "NOTE") {
            type = VcardFieldType::Note;
        } else if (property == "BDAY") {
            type = VcardFieldType::Birthday;
        } else if (property == "ORG") {
            type = VcardFieldType::Organization;
        } else if (property == "FN" || (property == "N" && !formatted_name_seen)) {
            type = VcardFieldType::Name;
        }
        if (!type) {
            continue;
        }
        auto decoded = decode(value, quoted_printable(line), property == "N" || property == "ADR" || property == "ORG");
        if (!decoded.empty()) {
            values[static_cast<std::size_t>(*type)] = std::move(decoded);
            if (property == "FN") {
                formatted_name_seen = true;
            }
        }
    }
    if (!version_seen) {
        return {};
    }
    std::vector<VcardField> result;
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (values[index]) {
            result.push_back({static_cast<VcardFieldType>(index), std::move(*values[index])});
        }
    }
    return result;
}

}  // namespace telegram_like::client::contacts
