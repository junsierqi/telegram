#pragma once

#include <cstdint>
#include <string>

namespace telegram_like::client::media {

// Referenced owner media metadata. The enclosing message determines its kind.
struct AttachmentItem {
    std::string id;
    std::string attachment_id;
    std::string filename;
    std::string mime_type;
    std::int64_t size_bytes = 0;
    std::string sha256;
    bool operator==(const AttachmentItem&) const = default;
};

struct VoiceItem {
    AttachmentItem attachment;
    std::int64_t duration_ms = 0;
    bool operator==(const VoiceItem&) const = default;
};

inline constexpr std::int64_t video_note_max_bytes = 8 * 1024 * 1024;

struct VideoNoteItem {
    AttachmentItem attachment;
    std::int64_t width = 0;
    std::int64_t height = 0;
    std::int64_t duration_ms = 0;
    bool operator==(const VideoNoteItem&) const = default;
};

[[nodiscard]] bool valid_attachment_item(const AttachmentItem& item, std::int64_t max_bytes);
[[nodiscard]] bool valid_voice_item(const VoiceItem& item, std::int64_t max_bytes);
[[nodiscard]] bool valid_video_note_item(const VideoNoteItem& item, std::int64_t max_bytes);

} // namespace telegram_like::client::media
