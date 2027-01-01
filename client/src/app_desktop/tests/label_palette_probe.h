#pragma once

#include <QColor>
#include <QImage>
#include <QRect>

class QLabel;

namespace telegram_like::client::app_desktop {

struct LabelPaletteProbe {
    bool uniform_background = false;
    int informative_pixels = 0;
    int correct_matches = 0;
    int wrong_matches = 0;
    int mismatched_pixels = 0;
    int wrong_mismatched_pixels = 0;
    QImage correct_reference;
    QImage wrong_reference;

    [[nodiscard]] bool exact_match() const noexcept {
        return uniform_background && informative_pixels > 0 && mismatched_pixels == 0;
    }

    [[nodiscard]] bool exact_wrong_match() const noexcept {
        return uniform_background && informative_pixels > 0 && wrong_mismatched_pixels == 0;
    }
};

[[nodiscard]] LabelPaletteProbe probe_label_palette(
    const QImage& frame, const QRect& area, const QLabel& label,
    const QColor& correct_ink, const QColor& wrong_ink);

} // namespace telegram_like::client::app_desktop
