#pragma once

#include "media/sticker_document.h"
#include "media/sticker_limits.h"
#include <optional>
#include <string_view>

namespace telegram_like::client::media {

// Portable client values. Absence means unknown/legacy metadata; protocol
// adapters map their own document attributes into this value.
enum class DocumentMediaKind { Regular, Animation, Sticker, File };
struct DocumentMedia {
    DocumentMediaKind kind = DocumentMediaKind::Regular;
    int width = 0, height = 0;
    long long duration_ms = 0;
    std::optional<StickerDocument> sticker;
    bool operator==(const DocumentMedia&) const = default;
};

inline constexpr long long maximum_document_duration_ms = 9007199254740991LL;
inline constexpr long long maximum_decoded_document_pixels = 64LL * 1024 * 1024;

[[nodiscard]] constexpr bool valid_document_media(const DocumentMedia& value) {
    return (value.kind == DocumentMediaKind::Regular ||
            value.kind == DocumentMediaKind::Animation ||
            value.kind == DocumentMediaKind::Sticker || value.kind == DocumentMediaKind::File) &&
           value.width >= 0 && value.height >= 0 && ((value.width == 0) == (value.height == 0)) &&
           static_cast<long long>(value.width) * value.height <= maximum_decoded_document_pixels &&
           value.duration_ms >= 0 && value.duration_ms <= maximum_document_duration_ms &&
           (value.kind == DocumentMediaKind::Sticker
                ? value.sticker && valid_sticker_document(*value.sticker) &&
                      valid_sticker_dimensions(value.width, value.height)
                : !value.sticker);
}
[[nodiscard]] constexpr std::optional<DocumentMedia>
normalized_document_media(std::optional<DocumentMedia> value) {
    return !value || valid_document_media(*value) ? value : std::nullopt;
}
[[nodiscard]] constexpr std::string_view document_media_kind_name(DocumentMediaKind kind) {
    return kind == DocumentMediaKind::Animation ? "animation"
           : kind == DocumentMediaKind::Regular ? "regular"
           : kind == DocumentMediaKind::Sticker ? "sticker"
           : kind == DocumentMediaKind::File ? "file"
                                                : "";
}
[[nodiscard]] inline bool valid_document_media_for_mime(const DocumentMedia& value,
                                                        std::string_view mime) {
    return valid_document_media(value)
        && (value.kind != DocumentMediaKind::Animation || mime == "image/gif" || mime == "video/mp4")
        && (value.kind != DocumentMediaKind::Sticker || sticker_mime(value.sticker->format) == mime);
}
[[nodiscard]] inline bool is_sticker(const std::optional<DocumentMedia>& value,
                                     std::string_view mime) {
    return value && value->kind == DocumentMediaKind::Sticker &&
           valid_document_media_for_mime(*value, mime);
}
[[nodiscard]] constexpr bool is_sent_as_file(const std::optional<DocumentMedia>& value) {
    return value && value->kind == DocumentMediaKind::File && valid_document_media(*value);
}
[[nodiscard]] constexpr std::string_view inline_media_mime(const std::optional<DocumentMedia>& value,
                                                          std::string_view mime) {
    return is_sent_as_file(value) ? std::string_view{} : mime;
}
[[nodiscard]] constexpr bool is_animation(const std::optional<DocumentMedia>& value,
                                          std::string_view mime) {
    return (value && valid_document_media(*value) && value->kind == DocumentMediaKind::Animation
            && (mime == "image/gif" || mime == "video/mp4")) ||
           inline_media_mime(value, mime) == "image/gif";
}
[[nodiscard]] constexpr bool is_gifv(const std::optional<DocumentMedia>& value,
                                     std::string_view mime) {
    return value && valid_document_media(*value) && value->kind == DocumentMediaKind::Animation &&
           mime == "video/mp4";
}

enum class SharedMediaCategory { PhotoVideo, File, Audio, Animation, Sticker };

[[nodiscard]] inline SharedMediaCategory shared_media_category(
    const std::optional<DocumentMedia>& value, std::string_view mime) {
    if (is_sticker(value, mime)) {
        return SharedMediaCategory::Sticker;
    }
    if (is_sent_as_file(value)) {
        return SharedMediaCategory::File;
    }
    if (is_animation(value, mime)) {
        return SharedMediaCategory::Animation;
    }
    if (mime.starts_with("image/") || mime.starts_with("video/")) {
        return SharedMediaCategory::PhotoVideo;
    }
    if (mime.starts_with("audio/")) {
        return SharedMediaCategory::Audio;
    }
    return SharedMediaCategory::File;
}

} // namespace telegram_like::client::media
