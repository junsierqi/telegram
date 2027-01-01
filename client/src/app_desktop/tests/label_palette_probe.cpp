#include "app_desktop/tests/label_palette_probe.h"

#include <QLabel>

namespace telegram_like::client::app_desktop {
namespace {

QImage render_label(const QLabel& source, const QColor& ink, const QColor& background) {
    QLabel reference(source.text());
    reference.setTextFormat(Qt::PlainText);
    reference.setFont(source.font());
    reference.setAlignment(source.alignment());
    reference.setWordWrap(source.wordWrap());
    reference.setMargin(source.margin());
    reference.setIndent(source.indent());
    reference.setContentsMargins(source.contentsMargins());
    reference.setFixedSize(source.size());
    reference.setStyleSheet(QString("color:%1;background:%2;padding:0;margin:0;")
        .arg(ink.name(), background.name()));
    reference.ensurePolished();
    return reference.grab().toImage();
}

} // namespace

LabelPaletteProbe probe_label_palette(
        const QImage& frame, const QRect& area, const QLabel& label,
        const QColor& correct_ink, const QColor& wrong_ink) {
    LabelPaletteProbe result;
    if (area.isEmpty() || area.left() < 1 || !frame.rect().contains(area)
            || correct_ink == wrong_ink || label.textFormat() != Qt::PlainText) {
        return result;
    }
    const auto background = frame.pixelColor(area.left() - 1, area.top());
    for (int y = area.top(); y <= area.bottom(); ++y) {
        if (frame.pixelColor(area.left() - 1, y) != background) {
            return result;
        }
    }
    result.correct_reference = render_label(label, correct_ink, background);
    result.wrong_reference = render_label(label, wrong_ink, background);
    if (result.correct_reference.size() != area.size()
            || result.wrong_reference.size() != area.size()
            || result.correct_reference.devicePixelRatio() != frame.devicePixelRatio()
            || result.wrong_reference.devicePixelRatio() != frame.devicePixelRatio()) {
        return result;
    }
    result.uniform_background = true;
    for (int y = 0; y != area.height(); ++y) {
        for (int x = 0; x != area.width(); ++x) {
            const auto actual = frame.pixelColor(area.left() + x, area.top() + y);
            const auto correct = result.correct_reference.pixelColor(x, y);
            const auto wrong = result.wrong_reference.pixelColor(x, y);
            result.mismatched_pixels += actual != correct;
            result.wrong_mismatched_pixels += actual != wrong;
            if (correct != wrong) {
                ++result.informative_pixels;
                result.correct_matches += actual == correct;
                result.wrong_matches += actual == wrong;
            }
        }
    }
    return result;
}

} // namespace telegram_like::client::app_desktop
