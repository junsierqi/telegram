#include "app_desktop/archive/native_archive_header.h"

#include "app_desktop/design_tokens.h"

#include <QFontMetrics>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>
#include <QToolButton>

#include <algorithm>

namespace telegram_like::client::app_desktop {
NativeArchiveHeader::NativeArchiveHeader(NativeArchiveHeaderControls controls, bool separate, QWidget* parent)
    : QWidget(parent), controls_(controls), separate_(separate) {
    Q_ASSERT(controls_.back && controls_.menu && controls_.cancel);
    setObjectName("archiveHeader");
    setAccessibleName("Archived Chats");
    setFixedHeight(54);
    for (auto* button : {controls_.back, controls_.menu, controls_.cancel}) {
        button->setParent(this);
    }
    controls_.back->setObjectName("archiveBack");
    controls_.back->setAccessibleName("Back");
    controls_.menu->setObjectName("archiveMenu");
    controls_.menu->setAccessibleName("Archive menu");
    controls_.cancel->setObjectName("archiveSearchCancel");
    controls_.cancel->setAccessibleName("Cancel search");
    QObject::connect(controls_.back, &QToolButton::clicked, this, [this] {
        if (back_requested) {
            back_requested();
        }
    });
    QObject::connect(controls_.menu, &QToolButton::clicked, this, [this] {
        if (menu_requested) {
            menu_requested();
        }
    });
    QObject::connect(controls_.cancel, &QToolButton::clicked, this, [this] { cancel_search(); });
    update_controls();
}

void NativeArchiveHeader::set_search_field(QLineEdit* field) {
    if (search_field_ == field) {
        return;
    }
    if (search_field_) {
        search_field_->removeEventFilter(this);
        search_field_->setClearButtonEnabled(original_clear_button_);
    }
    search_field_ = field;
    if (field) {
        original_clear_button_ = field->isClearButtonEnabled();
        field->setClearButtonEnabled(false);
        field->setParent(this);
        field->installEventFilter(this);
    }
    update_controls();
}

void NativeArchiveHeader::set_searching(bool searching) {
    if (searching_ == searching) {
        if (searching && search_field_) {
            search_field_->setFocus();
        }
        return;
    }
    searching_ = searching;
    update_controls();
    if (searching && search_field_) {
        search_field_->setFocus();
    }
    if (mode_changed) {
        mode_changed();
    }
}

void NativeArchiveHeader::cancel_search() {
    if (search_field_ && !search_field_->text().isEmpty()) {
        search_field_->clear();
    } else {
        set_searching(false);
    }
}

void NativeArchiveHeader::set_unread(desktop_assets::UnreadBadgeState unread) {
    unread_ = unread;
    update();
}

void NativeArchiveHeader::update_controls() {
    controls_.back->setVisible(!separate_);
    controls_.back->setGeometry(0, 0, 52, 54);
    controls_.menu->setVisible(!searching_);
    controls_.menu->setGeometry(std::max(0, width() - 44), 0, 44, 54);
    controls_.cancel->setVisible(searching_);
    const int left = separate_ ? 17 : 55;
    if (search_field_) {
        search_field_->setVisible(searching_);
        search_field_->setGeometry(left, 9, std::max(0, width() - left - 11), 35);
    }
    controls_.cancel->setGeometry(std::max(left, width() - 45), 9, 34, 35);
    controls_.cancel->raise();
    update();
}

void NativeArchiveHeader::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    update_controls();
}

void NativeArchiveHeader::paintEvent(QPaintEvent*) {
    using Role = design::NativeDialogColor;
    QPainter painter(this);
    painter.fillRect(rect(), design::native_dialog_color(Role::Background));
    if (searching_) {
        return;
    }
    QFont font("Open Sans");
    font.setPixelSize(14);
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    painter.setPen(design::native_dialog_color(Role::Name));
    const int left =
        separate_ ? 17 + QFontMetrics(font).horizontalAdvance(" ") : 52 + QFontMetrics(font).horizontalAdvance(" ");
    const QRect title(left, 0, std::max(0, width() - left - 42), height());
    painter.drawText(title, Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(font).elidedText("Archived Chats", Qt::ElideRight, title.width()));
    if (!separate_ && unread_.count) {
        font.setPixelSize(10);
        painter.setFont(font);
        const auto text =
            unread_.count > 999 ? QString("%1K").arg(unread_.count / 1000) : QString::number(unread_.count);
        const int width = std::max(16, QFontMetrics(font).horizontalAdvance(text) + 8);
        const QRect badge(52 - width, 7, width, 16);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(
            design::native_dialog_color(unread_.muted ? Role::UnreadMutedBackground : Role::UnreadBackground));
        painter.drawRoundedRect(badge, 8, 8);
        painter.setPen(design::native_dialog_color(Role::UnreadForeground));
        painter.drawText(badge, Qt::AlignCenter, text);
    }
}

bool NativeArchiveHeader::eventFilter(QObject* watched, QEvent* event) {
    if (watched == search_field_ && searching_ &&
        (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->modifiers() == Qt::NoModifier && key->key() == Qt::Key_Escape) {
            if (event->type() == QEvent::KeyPress) {
                cancel_search();
            }
            event->accept();
            return true;
        }
        if (event->type() == QEvent::KeyPress && key->modifiers() == Qt::NoModifier &&
            (key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) && selection_requested) {
            selection_requested(key->key() == Qt::Key_Down ? 1 : -1);
            event->accept();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
} // namespace telegram_like::client::app_desktop
