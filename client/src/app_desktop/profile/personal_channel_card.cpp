#include "app_desktop/profile/personal_channel_card.h"

#include "app_desktop/design_tokens.h"
#include "app_desktop/desktop_widgets.h"

#include <QDateTime>
#include <QEvent>
#include <QFontMetricsF>
#include <QLocale>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionFocusRect>

#include <algorithm>
#include <cmath>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {

QString channel_date(long long timestamp_ms) {
    if (timestamp_ms <= 0) {
        return {};
    }
    const auto date = QDateTime::fromMSecsSinceEpoch(timestamp_ms);
    const auto now = QDateTime::currentDateTime();
    const QLocale locale;
    if (date.date() == now.date() || std::abs(date.secsTo(now)) < 20 * 3600) {
        return locale.toString(date.time(), QLocale::ShortFormat);
    }
    if (std::abs(date.date().daysTo(now.date())) < 7) {
        return locale.dayName(date.date().dayOfWeek(), QLocale::ShortFormat);
    }
    return locale.toString(date.date(), QLocale::ShortFormat);
}

} // namespace

PersonalChannelCard::PersonalChannelCard(QWidget* parent) : QAbstractButton(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void PersonalChannelCard::set_channel(backend::PersonalChannel channel, QPixmap fallback) {
    channel_ = std::move(channel);
    avatar_ = std::move(fallback);
    avatar_loaded_ = false;
    setFixedHeight(sizeHint().height());
    const auto title = QString::fromStdString(channel_.title);
    setAccessibleName("Personal channel, " + title);
    setAccessibleDescription(QString::fromStdString(channel_.latest_message_text));
    setToolTip(title);
    setEnabled(!channel_.conversation_id.empty());
    updateGeometry();
    update();
}

void PersonalChannelCard::set_avatar_photo(QPixmap photo) {
    if (!photo.isNull()) {
        avatar_ = std::move(photo);
        avatar_loaded_ = true;
        update();
    }
}

void PersonalChannelCard::clear_channel() {
    channel_ = {};
    avatar_ = {};
    avatar_loaded_ = false;
    hide();
}

QSize PersonalChannelCard::sizeHint() const {
    // 7.4.4 infoPersonalChannelUserpic and infoProfilePersonalChannelPadding.
    return {364, channel_.latest_message_id.empty() ? 56 : 42 + 9 + 7};
}

bool PersonalChannelCard::event(QEvent* event) {
    if (event->type() == QEvent::Enter || event->type() == QEvent::Leave
        || event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut) {
        update();
    }
    return QAbstractButton::event(event);
}

void PersonalChannelCard::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto& colors = design::native_settings_colors();
    if (underMouse() || isDown()) {
        painter.fillRect(rect(), QColor(design::active_theme().hover));
    }
    const bool post = !channel_.latest_message_id.empty();
    const int left = 79;
    const int right = 20;
    if (!avatar_.isNull()) {
        painter.drawPixmap(post ? QRect(23, 9, 42, 42) : QRect(25, 12, 40, 40), avatar_);
    }
    QFont title_font("Open Sans");
    title_font.setPixelSize(13);
    title_font.setWeight(post ? QFont::DemiBold : QFont::Normal);
    QFont body_font("Open Sans");
    body_font.setPixelSize(13);
    const auto date = post ? channel_date(channel_.latest_message_at_ms) : QString();
    const QFontMetricsF body_metrics(body_font);
    const auto date_width = date.isEmpty() ? 0.0 : body_metrics.horizontalAdvance(date);
    const auto title_width = (std::max)(0, width() - left - right - (date.isEmpty() ? 0 : int(date_width) + 20));
    painter.setFont(title_font);
    painter.setPen(native_theme_color(post ? "windowBoldFg" : "windowActiveTextFg",
        QColor(post ? colors.body : colors.active_text)));
    painter.drawText(QPointF(left, 9 + QFontMetricsF(title_font).ascent()),
        QFontMetricsF(title_font).elidedText(QString::fromStdString(channel_.title), Qt::ElideRight, title_width));
    painter.setFont(body_font);
    painter.setPen(native_theme_color("dialogsDateFg", QColor(colors.peer_meta)));
    if (!date.isEmpty()) {
        painter.drawText(QPointF(width() - right - date_width, 9 + body_metrics.ascent()), date);
    }
    const auto preview = post ? QString::fromStdString(channel_.latest_message_text).simplified()
        : QStringLiteral("Personal channel");
    painter.setPen(native_theme_color(post ? "dialogsTextFg" : "windowSubTextFg", QColor(colors.muted_icon)));
    painter.drawText(QPointF(left, 29 + body_metrics.ascent()),
        body_metrics.elidedText(preview, Qt::ElideRight, (std::max)(0, width() - left - right)));
    if (hasFocus()) {
        QStyleOptionFocusRect option;
        option.initFrom(this);
        option.rect = rect().adjusted(2, 2, -2, -2);
        style()->drawPrimitive(QStyle::PE_FrameFocusRect, &option, &painter, this);
    }
}

} // namespace telegram_like::client::app_desktop
