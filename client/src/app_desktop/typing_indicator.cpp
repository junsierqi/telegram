#include "app_desktop/typing_indicator.h"
#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/native_typing.h"

#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QTimer>
#include <algorithm>

namespace telegram_like::client::app_desktop {

TypingIndicator::TypingIndicator(QWidget* parent)
    : QWidget(parent),
      timer_(new QTimer(this)),
      dot_color_(QStringLiteral("#168acd")),
      label_color_(QStringLiteral("#168acd")) {
    QFont textFont(QStringLiteral("Open Sans")); textFont.setPixelSize(13); setFont(textFont);
    setObjectName("typingIndicator");
    setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Fixed);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    timer_->setInterval(16);
    timer_->setObjectName("typingAnimationTimer"); native_animation_bind_timer(timer_,this,[this] { return active_ && isVisible() && !window()->isMinimized(); },NativeAnimationCategory::Interface,[this] { update(); });
    QObject::connect(timer_, &QTimer::timeout, this, &TypingIndicator::onTick);
    setAttribute(Qt::WA_TranslucentBackground);
    setVisible(false);
}

void TypingIndicator::setActive(const QString& peer_name, bool active) {
    peer_name_ = peer_name;
    setTypingText(active ? native_typing_label(false,{peer_name}) : QString());
}

void TypingIndicator::setTypingText(const QString& text, qint64 started_at) {
    const bool changed = text_ != text;
    const bool wasActive = active_;
    text_ = text;
    active_ = !text.isEmpty();
    if (started_at >= 0) started_at_ = started_at;
    else if (active_ && !wasActive) started_at_ = native_typing_now();
    setVisible(active_);
    if (active_ && isVisible() && !window()->isMinimized()
        && native_animation_allowed(NativeAnimationCategory::Interface)) {
        if (!timer_->isActive()) timer_->start();
    } else timer_->stop();
    if (changed) { setAccessibleName(text_); updateGeometry(); }
    update();
}

int TypingIndicator::animationFrame() const {
    return active_ ? native_typing_frame_time(native_typing_now(),started_at_,
        !native_animation_allowed(NativeAnimationCategory::Interface)) : 0;
}

void TypingIndicator::setDotColor(const QColor& color) {
    if (dot_color_ != color) {
        dot_color_ = color;
        update();
    }
}

void TypingIndicator::setLabelColor(const QColor& color) {
    if (label_color_ != color) {
        label_color_ = color;
        update();
    }
}

void TypingIndicator::onTick() {
    update();
}

QSize TypingIndicator::sizeHint() const {
    const QFontMetrics metrics(font());
    return QSize(active_ ? kNativeTypingWidth+metrics.horizontalAdvance(text_) : 0,metrics.height());
}

QSize TypingIndicator::minimumSizeHint() const {
    return QSize(0,QFontMetrics(font()).height());
}

void TypingIndicator::paintEvent(QPaintEvent*) {
    if (!active_) return;
    QPainter p(this);
    p.setClipRect(rect());
    p.setFont(font());
    const auto metrics = p.fontMetrics();
    paint_native_typing_dots(p,QPoint(0,metrics.ascent()),animationFrame(),dot_color_);
    p.setPen(label_color_);
    p.drawText(QPoint(kNativeTypingWidth,metrics.ascent()),
        metrics.elidedText(text_,Qt::ElideRight,std::max(0,width()-kNativeTypingWidth)));
}

}  // namespace telegram_like::client::app_desktop
