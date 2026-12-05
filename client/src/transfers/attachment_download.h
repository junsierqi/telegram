#pragma once

#include "backend/backend_models.h"

#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

namespace telegram_like::client::backend {
class ChatBackend;
}

namespace telegram_like::client::transfers {
// The sink consumes each view synchronously. It owns temporary output and must
// publish only after a successful result and its own account/cancel commit guard.
using AttachmentDownloadSink = std::function<bool(std::string_view)>;
using AttachmentDownloadProgress = std::function<void(long long received_bytes, long long total_bytes)>;

struct AttachmentDownloadResult {
    bool ok{false};
    bool cancelled{false};
    std::string attachment_id;
    std::string filename;
    std::string mime_type;
    long long size_bytes{0};
    long long received_bytes{0};
    std::string error_code;
    std::string error_message;
};

[[nodiscard]] AttachmentDownloadResult
download_attachment(backend::ChatBackend& provider, const std::string& attachment_id,
                    const AttachmentDownloadSink& sink, std::stop_token stop = {},
                    AttachmentDownloadProgress progress = {},
                    std::size_t chunk_size = backend::attachment_chunk_max_bytes);
} // namespace telegram_like::client::transfers
