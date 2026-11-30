#pragma once

#include "backend/backend_models.h"
#include "transport/json_value.h"

#include <cmath>
#include <limits>
#include <ostream>
#include <utility>

namespace telegram_like::client::transport {

inline backend::TextFormatting read_text_formatting(const JsonObject& parent) {
    backend::TextFormatting result;
    const auto* value = find_member(parent, "formatting");
    const auto* format = value ? value->as_object() : nullptr;
    if (!format) return result;
    const auto integer = [](const JsonObject& object, std::string_view key) {
        const auto* value = find_member(object, key);
        const auto* number = value ? std::get_if<double>(&value->storage) : nullptr;
        return number && *number >= 0 && *number <= (std::numeric_limits<int>::max)() && std::floor(*number) == *number
            ? static_cast<int>(*number) : -1;
    };
    if (const auto* spans = find_member(*format, "spans"); spans && spans->is_array() && spans->as_array()->size() <= 256) {
        for (const auto& span : *spans->as_array()) {
            if (const auto* entry = span.as_object()) {
                backend::TextSpan parsed{integer(*entry, "offset"), integer(*entry, "length"), string_or_empty(*entry, "tags")};
                if (parsed.offset >= 0 && parsed.length > 0 && !parsed.tags.empty()) result.spans.push_back(std::move(parsed));
            }
        }
    }
    if (const auto* blocks = find_member(*format, "blocks"); blocks && blocks->is_array() && blocks->as_array()->size() <= 256) {
        for (const auto& block : *blocks->as_array()) {
            if (const auto* entry = block.as_object()) {
                backend::TextBlock parsed{integer(*entry, "position"), integer(*entry, "length"),
                                          string_or_empty(*entry, "tag"), integer(*entry, "quote_id")};
                if (parsed.position >= 0 && parsed.length >= 0 && parsed.quote_id >= 0 && !parsed.tag.empty()) {
                    result.blocks.push_back(std::move(parsed));
                }
            }
        }
    }
    return result;
}

inline backend::TextFormatting read_envelope_text_formatting(std::string_view envelope) {
    JsonValue root;
    if (!JsonParser(envelope).parse(root) || !root.is_object()) return {};
    const auto* payload = find_member(*root.as_object(), "payload");
    return payload && payload->is_object() ? read_text_formatting(*payload->as_object()) : backend::TextFormatting{};
}

template<typename WriteString>
void write_text_formatting(std::ostream& out, const backend::TextFormatting& format, WriteString writeString) {
    out << "{\"spans\":[";
    for (std::size_t i = 0; i < format.spans.size(); ++i) {
        const auto& item = format.spans[i];
        if (i) out << ',';
        out << "{\"offset\":" << item.offset << ",\"length\":" << item.length << ",\"tags\":";
        writeString(out, item.tags);
        out << '}';
    }
    out << "],\"blocks\":[";
    for (std::size_t i = 0; i < format.blocks.size(); ++i) {
        const auto& item = format.blocks[i];
        if (i) out << ',';
        out << "{\"position\":" << item.position << ",\"length\":" << item.length << ",\"tag\":";
        writeString(out, item.tag);
        out << ",\"quote_id\":" << item.quote_id << '}';
    }
    out << "]}";
}

}  // namespace telegram_like::client::transport
