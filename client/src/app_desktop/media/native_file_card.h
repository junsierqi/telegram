#pragma once

#include <QFont>
#include <QColor>
#include <QRect>
#include <QString>

class QPainter;

namespace telegram_like::client::app_desktop {

QString native_media_file_size(qint64 bytes);
QString native_document_elided_name(const QString& name, int width, const QFont& font);
void paint_native_file_icon(QPainter& painter, const QRect& circle, bool available,
                            bool downloading = false, qint64 received = 0, qint64 total = -1);
void paint_native_audio_play_icon(QPainter& painter, const QRect& circle, bool playing);
void paint_native_voice_waveform(QPainter& painter, const QRect& area, qreal progress, const QColor& accent);

} // namespace telegram_like::client::app_desktop
