#pragma once

#include <QColor>
#include <QFont>
#include <QImage>
#include <QRect>
#include <QSize>
#include <QString>

namespace telegram_like::client::app_desktop {

struct CaptionPaletteProbe {
    int informative_pixels = 0;
    int media_matches = 0;
    int editor_matches = 0;
    int mismatched_pixels = 0;
    QImage media_reference;
    QImage editor_reference;

    [[nodiscard]] bool exact_media_match() const noexcept {
        return informative_pixels > 0 && mismatched_pixels == 0;
    }
};

[[nodiscard]] CaptionPaletteProbe probe_caption_palette(
    const QImage& frame, const QRect& area, const QFont& font, const QSize& text_size,
    const QString& text, int link_length, const QColor& media_ink, const QColor& editor_ink);

} // namespace telegram_like::client::app_desktop
