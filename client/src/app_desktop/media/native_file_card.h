#pragma once

#include <QFont>
#include <QRect>
#include <QString>

class QPainter;

namespace telegram_like::client::app_desktop {

QString native_media_file_size(qint64 bytes);
QString native_document_elided_name(const QString& name, int width, const QFont& font);
void paint_native_file_icon(QPainter& painter, const QRect& circle, bool available,
                            bool downloading = false, qint64 received = 0, qint64 total = -1);

} // namespace telegram_like::client::app_desktop
