#include "transfers/attachment_download.h"

#include "backend/chat_backend.h"

#include <algorithm>
#include <exception>

namespace telegram_like::client::transfers {
AttachmentDownloadResult download_attachment(backend::ChatBackend& provider, const std::string& attachment_id,
                                             const AttachmentDownloadSink& sink, std::stop_token stop,
                                             AttachmentDownloadProgress progress, std::size_t chunk_size) {
    AttachmentDownloadResult result;
    result.attachment_id = attachment_id;
    const auto cancel = [&] {
        result.cancelled = true;
        result.error_code = "cancelled";
        return result;
    };
    const auto fail = [&](const std::string& code, const std::string& message) {
        result.error_code = code;
        result.error_message = message;
        return result;
    };
    if (attachment_id.empty() || !sink || chunk_size == 0 || chunk_size > backend::attachment_chunk_max_bytes) {
        return fail("invalid_attachment_chunk", "Invalid attachment transfer arguments.");
    }
    backend::AttachmentChunkResult first;
    bool have_metadata = false;
    try {
        for (;;) {
            if (stop.stop_requested()) {
                return cancel();
            }
            auto chunk = provider.fetch_attachment_chunk(attachment_id, result.received_bytes, chunk_size);
            if (stop.stop_requested()) {
                return cancel();
            }
            if (!chunk.ok) {
                return fail(chunk.error_code.empty() ? "attachment_download_failed" : chunk.error_code,
                            chunk.error_message);
            }
            if (chunk.attachment_id != attachment_id || chunk.offset_bytes != result.received_bytes ||
                chunk.size_bytes < result.received_bytes || chunk.size_bytes < 0) {
                return fail("bad_attachment_chunk", "The attachment byte range is inconsistent.");
            }
            const auto expected =
                std::min<long long>(static_cast<long long>(chunk_size), chunk.size_bytes - result.received_bytes);
            if (chunk.content.size() != static_cast<std::size_t>(expected) ||
                chunk.complete != (result.received_bytes + expected == chunk.size_bytes)) {
                return fail("bad_attachment_chunk", "The attachment byte range is incomplete.");
            }
            if (have_metadata &&
                (first.size_bytes != chunk.size_bytes || first.filename != chunk.filename ||
                 first.mime_type != chunk.mime_type || first.conversation_id != chunk.conversation_id ||
                 first.uploader_user_id != chunk.uploader_user_id)) {
                return fail("bad_attachment_chunk", "The attachment metadata changed during transfer.");
            }
            if (!have_metadata) {
                first = chunk;
                first.content.clear();
                have_metadata = true;
                result.filename = chunk.filename;
                result.mime_type = chunk.mime_type;
                result.size_bytes = chunk.size_bytes;
            }
            if (!chunk.content.empty() && !sink(chunk.content)) {
                return stop.stop_requested() ? cancel()
                                             : fail("attachment_sink_failed", "Could not write attachment data.");
            }
            result.received_bytes += expected;
            if (stop.stop_requested()) {
                return cancel();
            }
            if (progress) {
                progress(result.received_bytes, result.size_bytes);
            }
            if (stop.stop_requested()) {
                return cancel();
            }
            if (chunk.complete) {
                result.ok = true;
                return result;
            }
        }
    } catch (const std::exception&) {
        return fail("attachment_download_failed", "The attachment transfer could not complete.");
    }
}
} // namespace telegram_like::client::transfers
