#include "app_desktop/media/native_file_card.h"

#include "app_desktop/desktop_assets.h"

#include <QFontMetrics>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>

namespace telegram_like::client::app_desktop {

QString native_media_file_size(qint64 bytes) {
    if (bytes >= 1024 * 1024) {
        const auto tenths = (bytes / (1024 * 1024)) * 10 + (bytes % (1024 * 1024)) * 10 / (1024 * 1024);
        return QString::number(tenths / 10) + QLocale().decimalPoint() + QString::number(tenths % 10) + " MB";
    }
    if (bytes >= 1024) {
        const auto tenths = (bytes / 1024) * 10 + (bytes % 1024) * 10 / 1024;
        return QString::number(tenths / 10) + QLocale().decimalPoint() + QString::number(tenths % 10) + " KB";
    }
    return QString::number(std::max<qint64>(0, bytes)) + " B";
}

QString native_document_elided_name(const QString& name, int width, const QFont& font) {
    const QFontMetrics metrics(font);
    if (width <= 0) {
        return {};
    }
    return metrics.horizontalAdvance(name) <= width ? name : metrics.elidedText(name, Qt::ElideMiddle, width);
}

void paint_native_file_icon(QPainter& painter, const QRect& circle, bool available,
                            bool downloading, qint64 received, qint64 total) {
    painter.save();
    const auto content = circle.adjusted(6, 6, -6, -6);
    if (downloading) {
        desktop_assets::application_grayscale_icon(":/downloads/icons/file_cancel", Qt::white).paint(&painter, content);
        if (total >= 0) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(Qt::white, 1.6, Qt::SolidLine, Qt::RoundCap));
            const auto fraction = total > 0 ? double(received) / double(total) : 1.0;
            painter.drawArc(circle.adjusted(3, 3, -3, -3), 90 * 16,
                            -int(360 * 16 * std::clamp(fraction, 0.0, 1.0)));
        }
    } else if (available) {
        desktop_assets::application_grayscale_icon(":/application/documents/history_file_document", Qt::white)
            .paint(&painter, content);
    } else {
        desktop_assets::native_icon("download", 32, Qt::white).paint(&painter, content);
    }
    painter.restore();
}

void paint_native_audio_play_icon(QPainter& painter, const QRect& circle, bool playing) {
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    if (playing) {
        painter.drawRoundedRect(QRectF(circle.left() + 15, circle.top() + 13, 5, 18), 1, 1);
        painter.drawRoundedRect(QRectF(circle.left() + 24, circle.top() + 13, 5, 18), 1, 1);
    } else {
        QPainterPath play;
        play.moveTo(circle.left() + 17, circle.top() + 12);
        play.lineTo(circle.left() + 31, circle.top() + 22);
        play.lineTo(circle.left() + 17, circle.top() + 32);
        play.closeSubpath();
        painter.drawPath(play);
    }
    painter.restore();
}

void paint_native_voice_waveform(QPainter& painter, const QRect& area, qreal progress, const QColor& accent) {
    painter.save();
    painter.setPen(Qt::NoPen);
    const int bars = std::max(0, area.width()) / 3;
    for (int bar = 0; bar < bars; ++bar) {
        auto color = accent;
        if (bar >= bars * std::clamp(progress, qreal(0), qreal(1))) {
            color.setAlpha(90);
        }
        painter.setBrush(color);
        painter.drawRoundedRect(QRectF(area.left() + bar * 3, area.top(), 2, 3), 1, 1);
    }
    painter.restore();
}

} // namespace telegram_like::client::app_desktop
