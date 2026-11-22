#pragma once

// Native send-action presentation. Membership, expiry and actor ownership are
// maintained by the controller; this widget only paints the current action.

#include <QString>
#include <QWidget>

class QTimer;

namespace telegram_like::client::app_desktop {

class TypingIndicator : public QWidget {
    Q_OBJECT
public:
    explicit TypingIndicator(QWidget* parent = nullptr);

    // Convenience for a known display name; empty metadata uses "typing".
    void setActive(const QString& peer_name, bool active);
    void setTypingText(const QString& text, qint64 started_at = -1);
    [[nodiscard]] bool active() const { return active_; }
    [[nodiscard]] QString peerName() const { return peer_name_; }
    [[nodiscard]] QString text() const { return text_; }
    [[nodiscard]] qint64 startedAt() const { return started_at_; }
    [[nodiscard]] int animationFrame() const;

    // Color overrides driven by the theme; called from render_store()
    // on every repaint pass so dark/light flips immediately.
    void setDotColor(const QColor& color);
    void setLabelColor(const QColor& color);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void onTick();

    bool active_ {false};
    QString peer_name_;
    QString text_;
    qint64 started_at_ = 0;
    QTimer* timer_ {nullptr};
    QColor dot_color_;
    QColor label_color_;
};

}  // namespace telegram_like::client::app_desktop
