#include "transport/document_media_codec.h"

#include <cmath>
#include <limits>

namespace telegram_like::client::transport {
namespace {
bool integer(const JsonObject& object, std::string_view key, long long maximum, long long& result) {
    const auto* member = find_member(object, key);
    if (!member) {
        result = 0;
        return true;
    }
    const auto* number = std::get_if<double>(&member->storage);
    if (!number || !std::isfinite(*number) || *number < 0 ||
        *number > static_cast<double>(maximum) || std::floor(*number) != *number) {
        return false;
    }
    result = static_cast<long long>(*number);
    return true;
}
bool text(const JsonObject& object, std::string_view key, std::string& result) {
    const auto* member = find_member(object, key);
    if (!member) {
        result.clear();
        return true;
    }
    const auto* string = member->as_string();
    if (!string) {
        return false;
    }
    result = *string;
    return true;
}
bool flag(const JsonObject& object, std::string_view key, bool& result) {
    const auto* member = find_member(object, key);
    if (!member) {
        result = false;
        return true;
    }
    const auto* boolean = std::get_if<bool>(&member->storage);
    if (!boolean) {
        return false;
    }
    result = *boolean;
    return true;
}
std::optional<media::StickerDocument> read_sticker(const JsonObject& object) {
    media::StickerDocument result;
    const auto format = string_or_empty(object, "format"),
               kind = string_or_empty(object, "set_kind");
    if (format == "webp") {
        result.format = media::StickerFormat::Webp;
    } else if (format == "tgs") {
        result.format = media::StickerFormat::Tgs;
    } else if (format == "webm") {
        result.format = media::StickerFormat::Webm;
    } else {
        return {};
    }
    if (kind == "regular") {
        result.set_kind = media::StickerSetKind::Regular;
    } else if (kind == "masks") {
        result.set_kind = media::StickerSetKind::Masks;
    } else if (kind == "custom_emoji") {
        result.set_kind = media::StickerSetKind::CustomEmoji;
    } else {
        return {};
    }
    if (!text(object, "alt", result.alt) || !text(object, "set_id", result.set_id) ||
        !flag(object, "premium", result.premium) ||
        !flag(object, "text_color", result.text_color) || !media::valid_sticker_document(result)) {
        return {};
    }
    return result;
}
std::string quoted(std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "\"";
    for (const unsigned char ch : value) {
        if (ch == '"' || ch == '\\') {
            result += '\\';
            result += char(ch);
        } else if (ch < 0x20) {
            result += "\\u00";
            result += hex[ch >> 4];
            result += hex[ch & 15];
        } else {
            result += char(ch);
        }
    }
    result += '"';
    return result;
}
} // namespace

std::optional<media::DocumentMedia> read_document_media(const JsonObject& payload) {
    const auto* value = find_member(payload, "document_media");
    const auto* object = value ? value->as_object() : nullptr;
    if (!object) {
        return std::nullopt;
    }
    const auto kind = string_or_empty(*object, "kind");
    media::DocumentMedia result;
    if (kind == "animation") {
        result.kind = media::DocumentMediaKind::Animation;
    } else if (kind == "sticker") {
        result.kind = media::DocumentMediaKind::Sticker;
    } else if (kind == "file") {
        result.kind = media::DocumentMediaKind::File;
    } else if (kind == "voice") {
        result.kind = media::DocumentMediaKind::Voice;
    } else if (kind == "music") {
        result.kind = media::DocumentMediaKind::Music;
    } else if (kind == "video_note") {
        result.kind = media::DocumentMediaKind::VideoNote;
    } else if (kind != "regular") {
        return std::nullopt;
    }
    const auto* sticker = find_member(*object, "sticker");
    if (result.kind == media::DocumentMediaKind::Sticker) {
        const auto* fields = sticker ? sticker->as_object() : nullptr;
        if (!fields) {
            return {};
        }
        result.sticker = read_sticker(*fields);
        if (!result.sticker) {
            return {};
        }
    } else if (sticker) {
        return {}; // Contradictory explicit taxonomy is unknown.
    }
    long long width = 0, height = 0, duration = 0;
    if (!integer(*object, "width", std::numeric_limits<int>::max(), width) ||
        !integer(*object, "height", std::numeric_limits<int>::max(), height) ||
        !integer(*object, "duration_ms", media::maximum_document_duration_ms, duration)) {
        return std::nullopt;
    }
    result.width = static_cast<int>(width);
    result.height = static_cast<int>(height);
    result.duration_ms = duration;
    return media::normalized_document_media(result);
}
std::optional<media::DocumentMedia> read_envelope_document_media(std::string_view envelope) {
    JsonValue root;
    JsonParser parser(envelope);
    if (!parser.parse(root)) {
        return std::nullopt;
    }
    const auto* object = root.as_object();
    if (!object) {
        return std::nullopt;
    }
    const auto* payload = find_member(*object, "payload");
    const auto* fields = payload ? payload->as_object() : nullptr;
    return fields ? read_document_media(*fields) : std::nullopt;
}
std::string document_media_json(const media::DocumentMedia& value) {
    if (!media::valid_document_media(value)) {
        return {};
    }
    auto result = "{\"kind\":\"" + std::string(media::document_media_kind_name(value.kind)) +
                  "\",\"width\":" + std::to_string(value.width) +
                  ",\"height\":" + std::to_string(value.height) +
                  ",\"duration_ms\":" + std::to_string(value.duration_ms);
    if (value.sticker) {
        const auto& sticker = *value.sticker;
        result += ",\"sticker\":{\"format\":" + quoted(media::sticker_format_name(sticker.format)) +
                  ",\"set_kind\":" + quoted(media::sticker_set_kind_name(sticker.set_kind)) +
                  ",\"alt\":" + quoted(sticker.alt) + ",\"set_id\":" + quoted(sticker.set_id) +
                  ",\"premium\":" + (sticker.premium ? "true" : "false") +
                  ",\"text_color\":" + (sticker.text_color ? "true" : "false") + "}";
    }
    return result + "}";
}

} // namespace telegram_like::client::transport
