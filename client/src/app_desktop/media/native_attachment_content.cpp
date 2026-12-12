#include "app_desktop/media/native_attachment_content.h"

#include "backend/backend_models.h"

#include <QByteArrayView>
#include <QCryptographicHash>

namespace telegram_like::client::app_desktop {

std::optional<media::AttachmentItem> checked_attachment_metadata(
    const backend::AttachmentFetchResult& fetched, const std::string& attachment_id,
    const std::string& filename, const std::string& mime_type, std::int64_t max_bytes) {
    if (!fetched.ok || fetched.attachment_id != attachment_id || fetched.filename != filename
        || fetched.mime_type != mime_type || fetched.size_bytes <= 0 || fetched.size_bytes > max_bytes
        || fetched.content.size() != static_cast<std::size_t>(fetched.size_bytes)) {
        return {};
    }
    const auto bytes = QByteArrayView(fetched.content.data(), static_cast<qsizetype>(fetched.content.size()));
    media::AttachmentItem result{attachment_id, attachment_id, filename, mime_type, fetched.size_bytes,
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString()};
    return media::valid_attachment_item(result, max_bytes) ? std::optional(result) : std::nullopt;
}

} // namespace telegram_like::client::app_desktop
