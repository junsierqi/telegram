#include "app_desktop/security/local_passcode_view.h"

#include "app_desktop/design_tokens.h"

#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <utility>

namespace telegram_like::client::app_desktop {
LocalPasscodeView::LocalPasscodeView(LocalPasscodeControls controls, QWidget* parent)
    : QWidget(parent), unlock_(controls.unlock), reset_(controls.reset) {
    Q_ASSERT(controls.title && unlock_ && reset_);
    setObjectName("localPasscodeLockPage");
    setAutoFillBackground(true);
    auto colors = palette();
    colors.setColor(QPalette::Window, QColor(design::active_theme().surface));
    setPalette(colors);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->addStretch();
    controls.title->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    layout->addWidget(controls.title);
    input_ = new QLineEdit();
    input_->setObjectName("localUnlockPasscode");
    input_->setEchoMode(QLineEdit::Password);
    input_->setPlaceholderText("Passcode");
    input_->setAccessibleName("Passcode");
    input_->setMaxLength(256);
    input_->setFixedWidth(256);
    layout->addWidget(input_, 0, Qt::AlignHCenter);
    error_ = new QLabel();
    error_->setObjectName("localUnlockError");
    error_->setAlignment(Qt::AlignCenter);
    layout->addWidget(error_);
    unlock_->setObjectName("localUnlockSubmit");
    unlock_->setFixedHeight(34);
    layout->addWidget(unlock_, 0, Qt::AlignHCenter);
    reset_->setObjectName("resetLocalPasscode");
    reset_->setFixedHeight(34);
    layout->addWidget(reset_, 0, Qt::AlignHCenter);
    layout->addStretch();
    const auto submit = [this] {
        if (!unlock_->isEnabled() || input_->text().isEmpty() || !submitted) {
            return;
        }
        auto password = input_->text();
        input_->clear();
        submitted(std::move(password));
    };
    connect(unlock_, &QPushButton::clicked, this, submit);
    connect(input_, &QLineEdit::returnPressed, this, submit);
    connect(reset_, &QPushButton::clicked, this, [this] {
        if (reset_requested) {
            reset_requested();
        }
    });
}

void LocalPasscodeView::set_busy(bool busy) {
    unlock_->setEnabled(!busy);
    reset_->setEnabled(!busy);
    input_->setEnabled(!busy);
    if (busy) {
        error_->clear();
    }
}

void LocalPasscodeView::show_error(const QString& text) { error_->setText(text); }

void LocalPasscodeView::focus_input() { input_->setFocus(); }
} // namespace telegram_like::client::app_desktop
