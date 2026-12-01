#pragma once

#include <string>
#include <string_view>

namespace telegram_like::client::media {

// Normalized client values, not protocol attributes or an authorization token.
// Official and own-service adapters resolve type/defaults before constructing.
enum class StickerFormat { Webp, Tgs, Webm };
enum class StickerSetKind { Regular, Masks, CustomEmoji };
struct StickerDocument {
    StickerFormat format = StickerFormat::Webp;
    StickerSetKind set_kind = StickerSetKind::Regular;
    std::string alt;
    std::string set_id; // Opaque provider-scoped identity; empty means no set.
    bool premium = false;
    bool text_color = false;
    bool operator==(const StickerDocument&) const = default;
};
[[nodiscard]] constexpr std::string_view sticker_format_name(StickerFormat format) {
    switch (format) {
    case StickerFormat::Webp:
        return "webp";
    case StickerFormat::Tgs:
        return "tgs";
    case StickerFormat::Webm:
        return "webm";
    }
    return {};
}
[[nodiscard]] constexpr std::string_view sticker_set_kind_name(StickerSetKind kind) {
    switch (kind) {
    case StickerSetKind::Regular:
        return "regular";
    case StickerSetKind::Masks:
        return "masks";
    case StickerSetKind::CustomEmoji:
        return "custom_emoji";
    }
    return {};
}
[[nodiscard]] inline bool valid_sticker_document(const StickerDocument& value) {
    return !sticker_format_name(value.format).empty() &&
           !sticker_set_kind_name(value.set_kind).empty() &&
           (!value.text_color || value.set_kind == StickerSetKind::CustomEmoji);
}
[[nodiscard]] constexpr std::string_view sticker_mime(StickerFormat format) {
    switch (format) {
    case StickerFormat::Webp:
        return "image/webp";
    case StickerFormat::Tgs:
        return "application/x-tgsticker";
    case StickerFormat::Webm:
        return "video/webm";
    }
    return {};
}
} // namespace telegram_like::client::media
