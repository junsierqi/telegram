#pragma once

#include "media/attachment_item.h"

#include <optional>

namespace telegram_like::client::backend {
struct AttachmentFetchResult;
}

namespace telegram_like::client::app_desktop {

// Check actual bytes against a known identity. The caller binds ownership and lifetime.
[[nodiscard]] std::optional<media::AttachmentItem> checked_attachment_metadata(
    const backend::AttachmentFetchResult& fetched, const std::string& attachment_id,
    const std::string& filename, const std::string& mime_type, std::int64_t max_bytes);

} // namespace telegram_like::client::app_desktop
