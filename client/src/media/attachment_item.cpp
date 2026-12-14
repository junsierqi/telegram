#include "media/attachment_item.h"

#include <algorithm>
#include <string_view>

namespace telegram_like::client::media {

bool valid_attachment_item(const AttachmentItem& item, std::int64_t max_bytes) {
    const auto slash = item.mime_type.find('/');
    const bool mime = slash != std::string::npos && slash > 0 && slash + 1 < item.mime_type.size()
        && item.mime_type.find('/', slash + 1) == std::string::npos
        && std::all_of(item.mime_type.begin(), item.mime_type.end(), [](unsigned char value) {
            return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z')
                || (value >= '0' && value <= '9')
                || std::string_view("!#$%&'*+.^_`|~-/").find(value) != std::string_view::npos;
        });
    return !item.id.empty() && item.id.size() <= 512 && item.id.find('\0') == std::string::npos
        && item.attachment_id == item.id && !item.filename.empty() && item.filename.size() <= 1024
        && item.filename.find('\0') == std::string::npos && item.filename.find_first_of("/\\") == std::string::npos
        && mime && item.mime_type.size() <= 255 && item.size_bytes > 0 && item.size_bytes <= max_bytes
        && item.sha256.size() == 64
        && std::all_of(item.sha256.begin(), item.sha256.end(), [](unsigned char value) {
            return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
        });
}

bool valid_voice_item(const VoiceItem& item, std::int64_t max_bytes) {
    return valid_attachment_item(item.attachment, max_bytes)
        && item.attachment.mime_type == "audio/wav" && item.duration_ms > 0 && item.duration_ms <= 300000;
}

bool valid_video_note_item(const VideoNoteItem& item, std::int64_t max_bytes) {
    return valid_attachment_item(item.attachment, std::min(max_bytes, video_note_max_bytes))
        && item.attachment.mime_type == "video/mp4" && item.width > 0 && item.width <= 1024
        && item.width == item.height && item.duration_ms > 0 && item.duration_ms <= 60000;
}

} // namespace telegram_like::client::media
