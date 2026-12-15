#pragma once

#include <QColor>
#include <QImage>
#include <QRect>
#include <QString>
#include <QVector>

class QPainter;

namespace telegram_like::client::app_desktop {

struct NativePhotoGroupLayout {
    QVector<QRect> tiles;
    QSize size;
};

NativePhotoGroupLayout native_photo_group_layout(const QVector<QSize>& sizes, int width);
int native_photo_group_caption(const QVector<QString>& captions);
int native_photo_group_hit(const QVector<QRect>& tiles, QPoint point);
void paint_native_photo_group(QPainter& painter, const QVector<QRect>& tiles,
    const QVector<QImage>& frames, const QVector<bool>& selected, QColor overlay);

} // namespace telegram_like::client::app_desktop
