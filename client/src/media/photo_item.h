#pragma once

#include "media/attachment_item.h"

#include <cstdint>
#include <string>

namespace telegram_like::client::media {

inline constexpr std::int64_t photo_max_bytes = 8 * 1024 * 1024;
inline constexpr int photo_max_side = 4096;

// Canonical normalized still-photo metadata; content remains service-owned.
struct PhotoItem {
    std::string id;
    std::string attachment_id;
    std::string filename;
    std::string mime_type;
    std::int64_t size_bytes = 0;
    std::string sha256;
    int width = 0;
    int height = 0;
    bool operator==(const PhotoItem&) const = default;
};

[[nodiscard]] AttachmentItem photo_attachment_item(const PhotoItem& item);
[[nodiscard]] bool valid_photo_item(const PhotoItem& item);

} // namespace telegram_like::client::media
