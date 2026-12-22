#pragma once

#include "media/sticker_document.h"
#include "media/sticker_limits.h"
#include <optional>
#include <string_view>

namespace telegram_like::client::media {

// Portable client values. Absence means unknown/legacy metadata; protocol
// adapters map their own document attributes into this value.
enum class DocumentMediaKind { Regular, Animation, Sticker, File, Voice, Music, VideoNote };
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
            value.kind == DocumentMediaKind::Sticker || value.kind == DocumentMediaKind::File ||
            value.kind == DocumentMediaKind::Voice || value.kind == DocumentMediaKind::Music ||
            value.kind == DocumentMediaKind::VideoNote) &&
           value.width >= 0 && value.height >= 0 && ((value.width == 0) == (value.height == 0)) &&
           static_cast<long long>(value.width) * value.height <= maximum_decoded_document_pixels &&
           value.duration_ms >= 0 && value.duration_ms <= maximum_document_duration_ms &&
           ((value.kind != DocumentMediaKind::Voice && value.kind != DocumentMediaKind::Music) || value.width == 0) &&
           (value.kind != DocumentMediaKind::VideoNote || value.width == value.height) &&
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
           : kind == DocumentMediaKind::Voice ? "voice"
           : kind == DocumentMediaKind::Music ? "music"
           : kind == DocumentMediaKind::VideoNote ? "video_note"
                                                : "";
}
[[nodiscard]] inline bool valid_document_media_for_mime(const DocumentMedia& value,
                                                        std::string_view mime) {
    return valid_document_media(value)
        && (value.kind != DocumentMediaKind::Animation || mime == "image/gif" || mime == "video/mp4")
        && ((value.kind != DocumentMediaKind::Voice && value.kind != DocumentMediaKind::Music)
            || mime.starts_with("audio/"))
        && (value.kind != DocumentMediaKind::VideoNote || mime == "video/mp4")
        && (value.kind != DocumentMediaKind::Sticker || sticker_mime(value.sticker->format) == mime);
}
[[nodiscard]] inline bool is_sticker(const std::optional<DocumentMedia>& value,
                                     std::string_view mime) {
    return value && value->kind == DocumentMediaKind::Sticker &&
           valid_document_media_for_mime(*value, mime);
}
[[nodiscard]] inline bool is_regular_album_video(const std::optional<DocumentMedia>& value,
                                                 std::string_view mime) {
    return mime == "video/mp4" && value && value->kind == DocumentMediaKind::Regular
        && valid_document_media_for_mime(*value, mime)
        && value->width > 0 && value->height > 0 && value->duration_ms > 0;
}

[[nodiscard]] inline bool is_album_member(const std::optional<DocumentMedia>& value,
                                          std::string_view mime) {
    return (mime == "image/png" && !value) || is_regular_album_video(value, mime);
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

[[nodiscard]] constexpr bool legacy_recording_filename(std::string_view filename, std::string_view prefix) {
    if (filename.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        const char character = filename[i] >= 'A' && filename[i] <= 'Z' ? filename[i] + ('a' - 'A') : filename[i];
        if (character != prefix[i]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool is_voice_message(const std::optional<DocumentMedia>& value,
    std::string_view mime, std::string_view filename = {}) {
    return value ? value->kind == DocumentMediaKind::Voice && valid_document_media_for_mime(*value, mime)
                 : mime.starts_with("audio/") && legacy_recording_filename(filename, "voice-message.");
}

[[nodiscard]] inline bool is_video_note(const std::optional<DocumentMedia>& value,
    std::string_view mime, std::string_view filename = {}) {
    return value ? value->kind == DocumentMediaKind::VideoNote && valid_document_media_for_mime(*value, mime)
                 : mime.starts_with("video/") && legacy_recording_filename(filename, "video-message.");
}

[[nodiscard]] inline bool is_music(const std::optional<DocumentMedia>& value,
    std::string_view mime, std::string_view filename = {}) {
    return value ? (value->kind == DocumentMediaKind::Music || value->kind == DocumentMediaKind::Regular)
                      && valid_document_media_for_mime(*value, mime) && mime.starts_with("audio/")
                 : mime.starts_with("audio/") && !is_voice_message(value, mime, filename);
}

enum class SharedMediaCategory { PhotoVideo, File, Audio, Animation, Sticker, Voice, Music, VideoNote };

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
    if (is_voice_message(value, mime)) {
        return SharedMediaCategory::Voice;
    }
    if (is_video_note(value, mime)) {
        return SharedMediaCategory::VideoNote;
    }
    if (value && value->kind == DocumentMediaKind::Music && valid_document_media_for_mime(*value, mime)) {
        return SharedMediaCategory::Music;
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
