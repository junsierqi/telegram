#pragma once

#include <QString>
#include <functional>
#include <optional>

class QWidget;

namespace telegram_like::client::app_desktop {
class NotificationSoundPlayer;

struct NotificationRulesSmokeActions {
    QWidget* host = nullptr;
    NotificationSoundPlayer* player = nullptr;
    QString evidence;
    std::function<void()> prepare;
    std::function<bool(const QString&)> received;
    std::function<int()> completed_responses;
    std::function<void()> request_refresh;
    std::function<std::optional<bool>()> account_enabled;
};

void verify_notification_rules(const NotificationRulesSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
