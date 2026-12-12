#include "app_desktop/media/native_photo_content.h"

#include "app_desktop/media/native_attachment_content.h"
#include "backend/backend_models.h"

#include <QBuffer>
#include <QImageReader>

namespace telegram_like::client::app_desktop {

QImage decode_owned_photo(const media::PhotoItem& photo, const backend::AttachmentFetchResult& fetched, QSize bound) {
    if (!media::valid_photo_item(photo)) {
        return {};
    }
    const auto metadata = checked_attachment_metadata(fetched, photo.attachment_id, photo.filename,
        photo.mime_type, media::photo_max_bytes);
    if (!metadata || *metadata != media::photo_attachment_item(photo)) {
        return {};
    }
    auto bytes = QByteArray::fromStdString(fetched.content);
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
