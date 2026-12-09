#include "app_desktop/folders/native_folder_tab.h"

#include "app_desktop/design_tokens.h"
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QStyleOptionButton>
#include <QVariant>
#include <algorithm>

namespace telegram_like::client::app_desktop {
namespace {

// Fixed744 chat_filters_tabs_slider.cpp and dialogs.style unread badge metrics.
constexpr auto badge_height = 19;
constexpr auto badge_padding = 5;
constexpr auto badge_skip = 5;
constexpr auto title_padding = 12;

} // namespace

NativeFolderTab::NativeFolderTab(const QString& title, QWidget* parent) : QPushButton(title, parent) {
    // Folder titles are literal user data, including ampersands, not accelerators.
    setShortcut({});
    setAccessibleName(title);
    setProperty("nativeUnreadCount", QVariant::fromValue<qulonglong>(0));
    setProperty("nativeUnreadMuted", false);
    setMinimumHeight(28);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void NativeFolderTab::set_unread(desktop_assets::UnreadBadgeState state) {
    state.muted = state.count > 0 && state.muted;
    const auto name = state.count == 0 ? text() :
        QStringLiteral("%1, %2 unread %3").arg(text()).arg(state.count).arg(
            state.count == 1 ? QStringLiteral("chat") : QStringLiteral("chats"));
    if (accessibleName() != name) {
        setAccessibleName(name);
    }
    if (unread_.count == state.count && unread_.muted == state.muted) {
        return;
    }
    unread_ = state;
    setProperty("nativeUnreadCount", QVariant::fromValue<qulonglong>(state.count));
    setProperty("nativeUnreadMuted", state.muted);
    updateGeometry();
    update();
}

desktop_assets::UnreadBadgeState NativeFolderTab::unread_state() const noexcept {
    return unread_;
}

QString NativeFolderTab::badge_text() const {
    return unread_.count == 0 ? QString() :
        unread_.count > 999 ? QStringLiteral("99+") : QString::number(unread_.count);
}

QFont NativeFolderTab::badge_font() const {
    QFont result("Open Sans");
    result.setPixelSize(12);
    result.setBold(true);
    return result;
}

int NativeFolderTab::badge_width() const {
    return unread_.count == 0 ? 0 :
        std::max(badge_height, QFontMetrics(badge_font()).horizontalAdvance(badge_text()) + 2 * badge_padding);
}

QRect NativeFolderTab::badge_rect() const {
    if (unread_.count == 0) {
        return {};
    }
    const auto span = badge_width();
    const QRect logical(width() - title_padding - span, (height() - badge_height) / 2, span, badge_height);
    return QStyle::visualRect(layoutDirection(), rect(), logical);
}

QSize NativeFolderTab::sizeHint() const {
    const int extra = unread_.count ? badge_skip + badge_width() : 0;
    return {fontMetrics().horizontalAdvance(text()) + 2 * title_padding + extra,
            std::max({28, fontMetrics().height() + 8, badge_height + 8})};
}

void NativeFolderTab::paintEvent(QPaintEvent*) {
    QStyleOptionButton option;
    initStyleOption(&option);
    option.text.clear();
    QPainter painter(this);
    style()->drawControl(QStyle::CE_PushButton, &option, &painter, this);
    auto title = rect().adjusted(title_padding, 0, -title_padding, 0);
    const auto badge = badge_rect();
    const bool rtl = layoutDirection() == Qt::RightToLeft;
    if (!badge.isEmpty()) {
        if (rtl) {
            title.setLeft(badge.right() + 1 + badge_skip);
        } else {
            title.setRight(badge.left() - 1 - badge_skip);
        }
    }
    painter.setFont(font());
    // Existing folder tabs use a filled selection, so retain readable active ink.
    const bool active = objectName() == QLatin1String("sidebarFolderTabActive");
    painter.setPen(active ? design::native_dialog_color(design::NativeDialogColor::UnreadForeground) :
                           option.palette.color(QPalette::ButtonText));
    painter.drawText(title, Qt::AlignVCenter | (rtl ? Qt::AlignRight : Qt::AlignLeft) | Qt::TextSingleLine,
                     fontMetrics().elidedText(text(), Qt::ElideRight, std::max(0, title.width())));
    if (!badge.isEmpty()) {
        using Role = design::NativeDialogColor;
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(design::native_dialog_color(
            unread_.muted ? Role::UnreadMutedBackground : Role::UnreadBackground));
        painter.drawRoundedRect(badge, badge_height / 2., badge_height / 2.);
        painter.setFont(badge_font());
        painter.setPen(design::native_dialog_color(Role::UnreadForeground));
        painter.drawText(badge, Qt::AlignCenter, badge_text());
    }
}

void NativeFolderTab::changeEvent(QEvent* event) {
    QPushButton::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange ||
        event->type() == QEvent::PaletteChange || event->type() == QEvent::LayoutDirectionChange) {
        updateGeometry();
        update();
    }
}

} // namespace telegram_like::client::app_desktop
