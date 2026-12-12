#include "app_desktop/media/native_photo_content.h"

#include "backend/backend_models.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QImageReader>

namespace telegram_like::client::app_desktop {

QImage decode_owned_photo(const media::PhotoItem& photo, const backend::AttachmentFetchResult& fetched, QSize bound) {
    if (!media::valid_photo_item(photo) || !fetched.ok || fetched.attachment_id != photo.attachment_id
        || fetched.filename != photo.filename || fetched.mime_type != photo.mime_type
        || fetched.size_bytes != photo.size_bytes
        || fetched.content.size() != static_cast<std::size_t>(photo.size_bytes)) {
        return {};
    }
    auto bytes = QByteArray::fromStdString(fetched.content);
    if (QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString() != photo.sha256) {
        return {};
    }
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::ReadOnly)) {
        return {};
    }
    QImageReader reader(&buffer, "PNG");
    const QSize original(photo.width, photo.height);
    if (reader.size() != original) {
        return {};
    }
    if (!bound.isEmpty()) {
        reader.setScaledSize(original.scaled(bound, Qt::KeepAspectRatio));
    }
    auto image = reader.read();
    const auto expected = bound.isEmpty() ? original : original.scaled(bound, Qt::KeepAspectRatio);
    return image.size() == expected ? image : QImage();
}

} // namespace telegram_like::client::app_desktop
