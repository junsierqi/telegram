#include "downloads/staged_attachment_download.h"

#include "backend/chat_backend.h"

#include <QCryptographicHash>
#include <exception>

namespace telegram_like::client::downloads {
StagedAttachmentDownload stage_attachment_download(backend::ChatBackend& provider, const std::string& attachment_id,
                                                   QString directory, QString filename, QString selected_path,
                                                   QThread* receiver, std::stop_token stop,
                                                   transfers::AttachmentDownloadProgress progress,
                                                   std::optional<media::AttachmentItem> expected) {
    StagedAttachmentDownload result;
    try {
        result.transfer.attachment_id = attachment_id;
        if (expected && (expected->attachment_id != attachment_id
                || !media::valid_attachment_item(*expected, backend::attachment_upload_max_bytes))) {
            result.transfer.error_code = "bad_attachment_payload";
            result.transfer.error_message = "The original attachment metadata is invalid.";
            return result;
        }
        if (stop.stop_requested()) {
            result.transfer.cancelled = true;
            result.transfer.error_code = "cancelled";
            return result;
        }
        auto output =
            std::make_shared<StagedDownload>(std::move(directory), std::move(filename), std::move(selected_path));
        if (!output->error().isEmpty()) {
            result.transfer.error_code = "attachment_sink_failed";
            result.transfer.error_message = output->error().toStdString();
            return result;
        }
        QCryptographicHash hash(QCryptographicHash::Sha256);
        const auto sink = [&](std::string_view bytes) {
            const QByteArrayView view(bytes.data(), qsizetype(bytes.size()));
            if (stop.stop_requested() || !output->write(view)) {
                return false;
            }
            if (expected) {
                hash.addData(view);
            }
            return true;
        };
        result.transfer = transfers::download_attachment(provider, attachment_id, sink, stop, progress);
        const auto& code = result.transfer.error_code;
        // Existing providers/services and library assets have full-fetch-only support.
        // Never hide a malformed, denied or partially consumed range with a retry.
        const bool legacy =
            code == "unsupported_provider" || code == "unsupported_message_type" || code == "unknown_attachment";
        if (!result.transfer.ok && !result.transfer.cancelled && legacy && !stop.stop_requested() &&
            result.transfer.received_bytes == 0 && result.transfer.filename.empty()) {
            result.legacy_full_fetch = true;
            const auto fetched = provider.fetch_attachment(attachment_id);
            if (stop.stop_requested()) {
                result.transfer.cancelled = true;
                result.transfer.error_code = "cancelled";
            } else if (!valid_attachment_payload(QString::fromStdString(attachment_id), fetched)) {
                result.transfer.error_code = fetched.error_code.empty() ? "bad_attachment_payload" : fetched.error_code;
                result.transfer.error_message = fetched.error_message;
            } else if (!sink(fetched.content)) {
                result.transfer.error_code = "attachment_sink_failed";
            } else {
                result.transfer = {};
                result.transfer.ok = true;
                result.transfer.attachment_id = attachment_id;
                result.transfer.filename = fetched.filename;
                result.transfer.mime_type = fetched.mime_type;
                result.transfer.size_bytes = fetched.size_bytes;
                result.transfer.received_bytes = fetched.size_bytes;
                if (progress) {
                    progress(fetched.size_bytes, fetched.size_bytes);
                }
            }
        }
        if (stop.stop_requested()) {
            result.transfer.ok = false;
            result.transfer.cancelled = true;
            result.transfer.error_code = "cancelled";
        }
        if (result.transfer.ok && expected
            && (result.transfer.filename != expected->filename || result.transfer.mime_type != expected->mime_type
                || result.transfer.size_bytes != expected->size_bytes
                || result.transfer.received_bytes != expected->size_bytes
                || hash.result().toHex().toStdString() != expected->sha256)) {
            result.transfer.ok = false;
            result.transfer.error_code = "bad_attachment_payload";
            result.transfer.error_message = "The downloaded file does not match its original metadata.";
        }
        if (result.transfer.ok) {
            if (output->handoff(receiver)) {
                result.output = std::move(output);
            } else {
                result.transfer.ok = false;
                result.transfer.error_code = "attachment_sink_failed";
                result.transfer.error_message = output->error().toStdString();
            }
        }
        return result;
    } catch (const std::exception&) {
        result.transfer.ok = false;
        result.transfer.error_code = "attachment_download_failed";
        result.transfer.error_message = "The attachment output could not be prepared.";
        return result;
    }
}
} // namespace telegram_like::client::downloads
