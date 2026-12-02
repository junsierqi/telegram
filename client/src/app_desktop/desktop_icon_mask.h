#pragma once

#include <QImage>

namespace desktop_assets {

inline QImage grayscale_icon_coverage(const QImage& encoded) {
    // Telegram PNG masks store coverage in grayscale, even with opaque container alpha.
    const auto source = encoded.convertToFormat(QImage::Format_ARGB32);
    QImage result(source.size(), QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y != source.height(); ++y) {
        const auto input = reinterpret_cast<const QRgb*>(source.constScanLine(y));
        auto output = reinterpret_cast<QRgb*>(result.scanLine(y));
        for (int x = 0; x != source.width(); ++x) {
            const auto alpha = (qGray(input[x]) * qAlpha(input[x]) + 127) / 255;
            output[x] = qRgba(alpha, alpha, alpha, alpha);
        }
    }
    return result;
}

} // namespace desktop_assets
