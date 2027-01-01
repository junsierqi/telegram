#include "app_desktop/tests/caption_palette_probe.h"

#include <QPainter>
#include <QTextEdit>
#include <QWidget>

namespace telegram_like::client::app_desktop {
namespace {

class CaptionBackdrop final : public QWidget {
public:
    CaptionBackdrop(const QImage& frame, const QRect& area) : frame_(frame), area_(area) {
        resize(area.size());
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        for (int y = 0; y != height(); ++y) {
            painter.fillRect(0, y, width(), 1, frame_.pixelColor(area_.left() - 1, area_.top() + y));
        }
    }

private:
    const QImage& frame_;
    QRect area_;
};

QImage render_reference(const QImage& frame, const QRect& area, const QFont& font,
                       const QSize& text_size, const QString& text, int link_length,
                       const QColor& ink) {
    CaptionBackdrop backdrop(frame, area);
    QTextEdit editor(&backdrop);
    editor.setReadOnly(true);
    editor.setFrameShape(QFrame::NoFrame);
    editor.setContentsMargins(0, 0, 0, 0);
    editor.document()->setDocumentMargin(0);
    editor.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    editor.setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    editor.setStyleSheet("QTextEdit {background:transparent;border:none;padding:0;font-size:13px;color:white;} "
                        "QTextEdit QWidget {background:transparent;}");
    editor.setFont(font);
    // Keep the whole line: fallback emoji metrics can change the Latin glyph baseline.
    editor.setPlainText(text);
    QTextEdit::ExtraSelection selection;
    selection.cursor = editor.textCursor();
    selection.cursor.setPosition(0);
    selection.cursor.setPosition(link_length, QTextCursor::KeepAnchor);
    selection.format.setForeground(ink);
    editor.setExtraSelections({selection});
    editor.setGeometry(QRect(QPoint(0, 0), text_size));
    backdrop.ensurePolished();
    editor.ensurePolished();
    // A hidden-widget grab paints synchronously without changing focus or processing callbacks.
    return backdrop.grab().toImage();
}

} // namespace

CaptionPaletteProbe probe_caption_palette(
    const QImage& frame, const QRect& area, const QFont& font, const QSize& text_size,
    const QString& text, int link_length, const QColor& media_ink, const QColor& editor_ink) {
    CaptionPaletteProbe result;
    if (area.isEmpty() || area.left() < 1 || !frame.rect().contains(area)
        || text_size.isEmpty() || link_length < 1 || link_length > text.size()
        || media_ink == editor_ink || !qFuzzyCompare(frame.devicePixelRatio(), 1.)) {
        return result;
    }
    result.media_reference = render_reference(frame, area, font, text_size, text, link_length, media_ink);
    result.editor_reference = render_reference(frame, area, font, text_size, text, link_length, editor_ink);
    if (result.media_reference.size() != area.size() || result.editor_reference.size() != area.size()) {
        return result;
    }
    for (int y = 0; y != area.height(); ++y) {
        for (int x = 0; x != area.width(); ++x) {
            const auto actual = frame.pixelColor(area.left() + x, area.top() + y);
            const auto media = result.media_reference.pixelColor(x, y);
            const auto editor = result.editor_reference.pixelColor(x, y);
            result.mismatched_pixels += actual != media;
            if (media != editor) {
                ++result.informative_pixels;
                result.media_matches += actual == media;
                result.editor_matches += actual == editor;
            }
        }
    }
    return result;
}

} // namespace telegram_like::client::app_desktop
