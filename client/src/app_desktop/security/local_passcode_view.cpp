#include "app_desktop/security/local_passcode_view.h"

#include "app_desktop/design_tokens.h"
#include "app_desktop/desktop_widgets.h"

#include <QFontMetrics>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QResizeEvent>

#include <utility>

namespace telegram_like::client::app_desktop {
LocalPasscodeView::LocalPasscodeView(LocalPasscodeControls controls, QWidget* parent)
    : QWidget(parent), title_(controls.title), input_error_(std::move(controls.input_error)),
      input_(controls.input ? controls.input : new QLineEdit()), unlock_(controls.unlock), reset_(controls.reset) {
    Q_ASSERT(title_ && unlock_ && reset_);
    setObjectName("localPasscodeLockPage");
    title_->setParent(this);
    input_->setParent(this);
    unlock_->setParent(this);
    reset_->setParent(this);
    title_->setObjectName("localPasscodeTitle");
    title_->setText("Enter your local passcode");
    title_->setAlignment(Qt::AlignCenter);
    input_->setObjectName("localUnlockPasscode");
    input_->setEchoMode(QLineEdit::Password);
    if (!controls.input) {
        input_->setPlaceholderText("Your passcode");
    }
    input_->setAccessibleName("Your passcode");
    input_->setMaxLength(256);
    input_->setFixedSize(225, 61);
    error_ = new QLabel(this);
    error_->setObjectName("localUnlockError");
    error_->setAlignment(Qt::AlignCenter);
    error_->setTextFormat(Qt::PlainText);
    unlock_->setObjectName("localUnlockSubmit");
    unlock_->setText("Submit");
    unlock_->setFixedSize(225, 42);
    unlock_->setAutoDefault(false);
    reset_->setObjectName("resetLocalPasscode");
    reset_->setText("Log out");
    reset_->setAutoDefault(false);
    refresh_theme();
    QWidget::setTabOrder(input_, unlock_);
    QWidget::setTabOrder(unlock_, reset_);
    connect(input_, &QLineEdit::textChanged, this, [this] { error_->clear(); });
    const auto submit = [this] {
        if (!unlock_->isEnabled() || input_->text().isEmpty() || !submitted) {
            return;
        }
        submitted(input_->text());
    };
    connect(unlock_, &QPushButton::clicked, this, submit);
    connect(input_, &QLineEdit::returnPressed, this, submit);
    connect(reset_, &QPushButton::clicked, this, [this] {
        if (reset_requested) {
            reset_requested();
        }
    });
    title_->show();
    input_->show();
    error_->show();
    unlock_->show();
    reset_->show();
}

void LocalPasscodeView::refresh_theme() {
    const auto& theme = design::active_theme();
    const auto background = native_theme_color("windowBg", QColor(theme.surface));
    const auto foreground = native_theme_color("windowFg", QColor(theme.text_primary));
    const auto active = native_theme_color("activeButtonBg", QColor(theme.primary));
    const auto hover = native_theme_color("activeButtonBgOver", QColor(theme.primary_hover));
    const auto button_text = native_theme_color("activeButtonFg", Qt::white);
    setStyleSheet(QString("QWidget#localPasscodeLockPage {background:%1;}").arg(background.name()));
    title_->setStyleSheet(
        QString("background:transparent;color:%1;font-family:'Open Sans';font-size:19px;font-weight:400;")
            .arg(foreground.name()));
    error_->setStyleSheet(QString("background:transparent;color:%1;font-family:'Open Sans';font-size:13px;")
                              .arg(native_theme_color("boxTextFgError", QColor("#df3f40")).name()));
    unlock_->setStyleSheet(
        QString("QPushButton {background:%1;color:%2;border:none;border-radius:6px;padding:0;"
                "font-family:'Open Sans';font-size:14px;font-weight:600;min-height:42px;max-height:42px;}"
                "QPushButton:hover {background:%3;} QPushButton:disabled {color:%4;}")
            .arg(active.name(), button_text.name(), hover.name(),
                 native_theme_color("activeButtonSecondaryFg", button_text).name()));
    reset_->setStyleSheet(
        "background:transparent;border:none;padding:0;min-height:0;font-family:'Open Sans';font-size:13px;");
    reset_->ensurePolished();
    const QFontMetrics metrics(reset_->font());
    reset_->setFixedSize(metrics.horizontalAdvance(reset_->text()), metrics.height());
    position_controls();
    update();
}

void LocalPasscodeView::position_controls() {
    const int left = (width() - input_->width()) / 2;
    const int top = height() / 3;
    input_->move(left, top);
    title_->setGeometry(0, top - 80, width(), 80);
    error_->setGeometry(0, top + input_->height(), width(), 40);
    unlock_->move(left, top + input_->height() + 40);
    reset_->move(left + (input_->width() - reset_->width()) / 2,
                 unlock_->y() + unlock_->height() + QFontMetrics(reset_->font()).ascent());
}

void LocalPasscodeView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    position_controls();
}

void LocalPasscodeView::set_busy(bool busy) {
    unlock_->setEnabled(!busy);
    reset_->setEnabled(!busy);
    input_->setEnabled(!busy);
    if (busy) {
        error_->clear();
    } else {
        focus_input();
    }
}

void LocalPasscodeView::show_error(const QString& text) {
    error_->setText(text);
    if (input_error_) {
        input_error_(text);
    }
    input_->selectAll();
    input_->setFocus();
}

void LocalPasscodeView::focus_input() { input_->setFocus(); }
} // namespace telegram_like::client::app_desktop
