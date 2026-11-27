#pragma once

#include <QAbstractButton>
#include <functional>

namespace telegram_like::client::app_desktop {

// Uses the same source masks, ripple, keyboard handling and animation policy
// as the ordinary timeline. The callback positions the control as it animates.
QAbstractButton* createNativeHistoryDownButton(
    QWidget* parent, std::function<void(qreal)> position);
void setNativeHistoryDownShown(QAbstractButton* button, bool shown, bool animated=true);

} // namespace telegram_like::client::app_desktop
