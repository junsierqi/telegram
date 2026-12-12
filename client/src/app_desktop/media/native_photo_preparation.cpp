#include "app_desktop/media/native_photo_preparation.h"

#include <QBuffer>
#include <QIODevice>

namespace telegram_like::client::app_desktop {

QByteArray encode_native_photo_png(const QImage& photo) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (photo.isNull() || !buffer.open(QIODevice::WriteOnly) || !photo.save(&buffer, "PNG")) {
        bytes.clear();
    }
    return bytes;
}

} // namespace telegram_like::client::app_desktop
