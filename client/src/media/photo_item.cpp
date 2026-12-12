#include "media/photo_item.h"

#include <algorithm>

namespace telegram_like::client::media {

bool valid_photo_item(const PhotoItem& item) {
    return !item.id.empty() && item.id.size() <= 512 && item.id.find('\0') == std::string::npos
        && item.attachment_id == item.id && !item.filename.empty() && item.filename.size() <= 1024
        && item.filename.find('\0') == std::string::npos && item.filename.find_first_of("/\\") == std::string::npos
        && item.mime_type == "image/png" && item.size_bytes >= 45 && item.size_bytes <= photo_max_bytes
        && item.width > 0 && item.height > 0 && item.width <= photo_max_side && item.height <= photo_max_side
        && item.width <= 20 * item.height && item.height <= 20 * item.width && item.sha256.size() == 64
        && std::all_of(item.sha256.begin(), item.sha256.end(), [](unsigned char value) {
            return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
        });
}

} // namespace telegram_like::client::media
