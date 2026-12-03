#pragma once

#include <QString>
#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {
class NotificationSoundPlayer;

struct NotificationSoundSmokeActions {
    QWidget* host = nullptr;
    NotificationSoundPlayer* player = nullptr;
    QString evidence;
    std::function<QDialog*()> open_page;
    std::function<QDialog*()> cover;
    std::function<void()> prepare_incoming;
    std::function<void()> refresh;
    std::function<bool(const QString&)> received;
};

void verify_notification_sound(const NotificationSoundSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
