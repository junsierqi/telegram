#pragma once

#include <QByteArray>
#include <QImage>

namespace telegram_like::client::app_desktop {

[[nodiscard]] QByteArray encode_native_photo_png(const QImage& photo);

} // namespace telegram_like::client::app_desktop
