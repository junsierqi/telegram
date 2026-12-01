#include "app_desktop/settings/account_inactivity_pane.h"

#include "app_desktop/desktop_widgets.h"
#include "privacy/account_inactivity.h"

#include <QButtonGroup>
#include <QLabel>
#include <QVBoxLayout>

namespace telegram_like::client::app_desktop {

QString account_inactivity_days_label(int days) {
    switch (days) {
        case 30: return QStringLiteral("1 month");
        case 90: return QStringLiteral("3 months");
        case 180: return QStringLiteral("6 months");
        case 365: return QStringLiteral("12 months");
        case 548: return QStringLiteral("18 months");
        case 720: return QStringLiteral("24 months");
        default: return QStringLiteral("%1 days").arg(days);
    }
}

NativeAccountInactivityPane::NativeAccountInactivityPane(QWidget* parent)
    : QWidget(parent), options_(new QButtonGroup(this)), status_(new QLabel(this)) {
    setObjectName("accountInactivityPane");
    auto* body = new QVBoxLayout(this);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);

    auto* description = new QLabel(
        "Saving enables automatic account deletion after the selected period without account activity. "
        "Other people can retain their conversation history.", this);
    description->setObjectName("accountInactivityDescription");
    description->setWordWrap(true);
    description->setTextFormat(Qt::PlainText);
    description->setContentsMargins(22, 8, 22, 14);
    body->addWidget(description);

    for (const auto days : privacy::account_inactivity_days) {
        auto* radio = new NativeRadioButton(account_inactivity_days_label(days), this);
        radio->setObjectName("accountInactivityOption");
        radio->setProperty("inactivityDays", days);
        radio->setContentsMargins(22, 8, 22, 8);
        radio->setFixedHeight(38);
        options_->addButton(radio, days);
        body->addWidget(radio);
    }

    status_->setObjectName("accountInactivityStatus");
    status_->setWordWrap(true);
    status_->setTextFormat(Qt::PlainText);
    status_->setContentsMargins(22, 10, 22, 8);
    body->addWidget(status_);
    setBusy(true);
}

void NativeAccountInactivityPane::refreshEnabled(bool busy) {
    for (auto* button : options_->buttons()) {
        button->setEnabled(known_ && !busy);
    }
}

void NativeAccountInactivityPane::setCurrentDays(int days) {
    known_ = days > 0;
    if (known_) {
        options_->button(privacy::nearest_account_inactivity_days(days))->setChecked(true);
        status_->clear();
    }
    refreshEnabled(false);
}

void NativeAccountInactivityPane::setBusy(bool busy) {
    refreshEnabled(busy);
    status_->setText(busy ? QStringLiteral("Working...") : QString());
}

void NativeAccountInactivityPane::setError(const QString& error) {
    status_->setText(error);
    refreshEnabled(false);
}

int NativeAccountInactivityPane::selectedDays() const {
    return known_ ? options_->checkedId() : 0;
}

} // namespace telegram_like::client::app_desktop
