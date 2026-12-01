#include "app_desktop/settings/native_file_open_confirmations_pane.h"

#include "app_desktop/desktop_widgets.h"

#include <QAbstractButton>
#include <QFont>
#include <QLabel>
#include <QPlainTextEdit>
#include <QVBoxLayout>

#include <stdexcept>

namespace telegram_like::client::app_desktop {

struct NativeFileOpenConfirmationsPane::Impl {
    Impl(NativeFileOpenConfirmationsPane* owner, downloads::FileOpenPreferences preferences,
         QWidget* ip_row, QAbstractButton* ip_toggle) : ip(ip_toggle) {
        if (!ip_row || !ip_toggle) {
            throw std::invalid_argument("File-open settings require a switch row.");
        }

        auto* layout = new QVBoxLayout(owner);
        layout->setContentsMargins(0, 8, 0, 8);
        layout->setSpacing(0);
        auto* input = new QWidget(owner);
        auto* input_layout = new QVBoxLayout(input);
        input_layout->setContentsMargins(24, 0, 24, 12);
        extensions = new QPlainTextEdit(input);
        extensions->setObjectName("fileOpenExtensions");
        extensions->setPlaceholderText(QObject::tr("Extensions whitelist"));
        extensions->setFrameShape(QFrame::NoFrame);
        extensions->setFixedHeight(78);
        extensions->setInputMethodHints(Qt::ImhLatinOnly | Qt::ImhNoAutoUppercase | Qt::ImhNoPredictiveText);
        extensions->setPlainText(preferences.trusted_extensions.join(' '));

        QFont font("Open Sans");
        font.setPixelSize(14);
        extensions->setFont(font);
        const auto background = native_theme_color("windowBg", Qt::white).name();
        const auto foreground = native_theme_color("windowFg", Qt::black).name();
        const auto border = native_theme_color("inputBorder", QColor("#d9d9d9")).name();
        extensions->setStyleSheet(QStringLiteral(
            "QPlainTextEdit { background:%1; color:%2; border:none; border-bottom:1px solid %3; padding:6px 0; }")
            .arg(background, foreground, border));
        input_layout->addWidget(extensions);
        layout->addWidget(input);

        const auto description = [&](const QString& text) {
            auto* label = new QLabel(text, owner);
            label->setWordWrap(true);
            label->setTextFormat(Qt::PlainText);
            label->setContentsMargins(24, 10, 24, 12);
            label->setFont(font);
            label->setStyleSheet(QStringLiteral("color:%1; background:%2;").arg(
                native_theme_color("windowSubTextFg", QColor("#707579")).name(), background));
            layout->addWidget(label);
        };
        description(QObject::tr("Open files with the following extensions without additional confirmation."));

        ip_toggle->setChecked(preferences.ip_reveal_warning);
        ip_row->setObjectName("fileOpenIpRow");
        ip_toggle->setObjectName("fileOpenIpToggle");
        layout->addWidget(ip_row);
        description(QObject::tr("Show confirmation when opening files that may reveal your IP address."));

        error = new QLabel(owner);
        error->setObjectName("fileOpenSettingsError");
        error->setTextFormat(Qt::PlainText);
        error->setWordWrap(true);
        error->setContentsMargins(24, 4, 24, 8);
        error->hide();
        layout->addWidget(error);
    }

    QPlainTextEdit* extensions;
    QAbstractButton* ip;
    QLabel* error;
};

NativeFileOpenConfirmationsPane::NativeFileOpenConfirmationsPane(downloads::FileOpenPreferences preferences,
    QWidget* ip_row, QAbstractButton* ip_toggle, QWidget* parent)
    : QWidget(parent), impl_(std::make_unique<Impl>(this, std::move(preferences), ip_row, ip_toggle)) {}

NativeFileOpenConfirmationsPane::~NativeFileOpenConfirmationsPane() = default;

downloads::FileOpenPreferences NativeFileOpenConfirmationsPane::preferences() const {
    return {downloads::parse_trusted_extensions(impl_->extensions->toPlainText()), impl_->ip->isChecked()};
}

void NativeFileOpenConfirmationsPane::set_error(QString message) {
    impl_->error->setText(std::move(message));
    impl_->error->setVisible(!impl_->error->text().isEmpty());
    updateGeometry();
}

} // namespace telegram_like::client::app_desktop
