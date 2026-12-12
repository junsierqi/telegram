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

[[nodiscard]] bool valid_attachment_item(const AttachmentItem& item, std::int64_t max_bytes);

} // namespace telegram_like::client::media
