#include "app_desktop/native_photo_group.h"
#include "app_desktop/native_media_layout.h"
#include "media/media_group.h"

#include <QPainter>
#include <algorithm>

namespace telegram_like::client::app_desktop {

NativePhotoGroupLayout native_photo_group_layout(const QVector<QSize>& sizes, int width) {
    NativePhotoGroupLayout result;
    if (sizes.size() < 2 || sizes.size() > int(media::media_group_max_items)) {
        return result;
    }
    std::vector<QSize> prepared;
    for (const auto& size : sizes) {
        prepared.push_back(size.isEmpty() ? QSize(4, 3) : size);
    }
    const int maximum = std::clamp(width, 1, 430);
    const auto tiles = native_media_group_layout(prepared, maximum, std::min(100, maximum), 2);
    QRect bounds;
    for (const auto& tile : tiles) {
        result.tiles.push_back(tile);
        bounds = bounds.united(tile);
    }
    result.size = bounds.size();
    return result;
}

int native_photo_group_caption(const QVector<QString>& captions) {
    int result = -1;
    for (int index = 0; index < captions.size(); ++index) {
        if (!captions[index].isEmpty()) {
            if (result >= 0) {
                return -1;
            }
            result = index;
        }
    }
    return result;
}

int native_photo_group_hit(const QVector<QRect>& tiles, QPoint point) {
    for (int index = 0; index < tiles.size(); ++index) {
        if (tiles[index].contains(point)) {
            return index;
        }
    }
    return -1;
}

void paint_native_photo_group(QPainter& painter, const QVector<QRect>& tiles,
        const QVector<QImage>& frames, const QVector<bool>& selected, QColor overlay) {
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    for (int index = 0; index < tiles.size(); ++index) {
        const auto& tile = tiles[index];
        const auto frame = frames.value(index);
        if (frame.isNull()) {
            painter.fillRect(tile, QColor(130, 140, 150));
        } else {
            auto source = QRectF(frame.rect());
            const qreal ratio = qreal(tile.width()) / std::max(1, tile.height());
            if (source.width() / source.height() > ratio) {
                const qreal width = source.height() * ratio;
                source.adjust((source.width() - width) / 2, 0, -(source.width() - width) / 2, 0);
            } else {
                const qreal height = source.width() / ratio;
                source.adjust(0, (source.height() - height) / 2, 0, -(source.height() - height) / 2);
            }
            painter.drawImage(QRectF(tile), frame, source);
        }
        if (selected.value(index)) {
            painter.fillRect(tile, overlay);
        }
    }
    painter.restore();
}

} // namespace telegram_like::client::app_desktop
