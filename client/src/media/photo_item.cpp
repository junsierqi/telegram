#include "media/photo_item.h"

namespace telegram_like::client::media {

AttachmentItem photo_attachment_item(const PhotoItem& item) {
    return {item.id, item.attachment_id, item.filename, item.mime_type, item.size_bytes, item.sha256};
}

bool valid_photo_item(const PhotoItem& item) {
    return valid_attachment_item(photo_attachment_item(item), photo_max_bytes)
        && item.mime_type == "image/png" && item.size_bytes >= 45
        && item.width > 0 && item.height > 0 && item.width <= photo_max_side && item.height <= photo_max_side
        && item.width <= 20 * item.height && item.height <= 20 * item.width;
}

} // namespace telegram_like::client::media
