#include "app_desktop/profile/profile_story_media.h"

#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_widgets.h"

#include <QBuffer>
#include <QImageReader>
#include <QPainter>

namespace telegram_like::client::app_desktop {

QImage story_placeholder(bool video) {
    QImage image(120, 175, QImage::Format_RGB32);
    image.fill(native_theme_color("windowBgOver", QColor("#eeeeee")));
    if (video) {
        QPainter painter(&image);
        const auto icon = desktop_assets::native_mask_image("story_grid_video_play", 1,
            native_theme_color("windowSubTextFg", Qt::gray));
        painter.drawImage((image.width() - icon.width()) / 2, (image.height() - icon.height()) / 2, icon);
    }
    return image;
}

QImage decode_thumbnail(const std::string& contents) {
    if (contents.empty() || contents.size() > 8 * 1024 * 1024) {
        return {};
    }
    auto bytes = QByteArray::fromStdString(contents);
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, "PNG");
    const auto size = reader.size();
    if (!size.isValid() || size.width() > 8192 || size.height() > 8192) {
        return {};
    }
    reader.setScaledSize(size.scaled(240, 350, Qt::KeepAspectRatio));
    return reader.read();
}

} // namespace telegram_like::client::app_desktop
