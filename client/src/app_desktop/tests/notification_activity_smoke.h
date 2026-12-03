#pragma once

#include "app_desktop/notifications/activity_notifications.h"
#include <QString>
#include <functional>

class QDialog;

namespace telegram_like::client::app_desktop {
class NotificationSoundPlayer;

struct NotificationActivitySmokeActions {
    QWidget* host = nullptr;
    ActivityNotificationController* controller = nullptr;
    NotificationSoundPlayer* player = nullptr;
    QString evidence;
    std::function<void()> prepare_incoming;
    std::function<void()> invalidate;
    std::function<void()> destroy_controller;
    std::function<void(long long)> advance_clock;
    std::function<QDialog*()> cover;
    std::function<QDialog*()> active_dialog;
    std::function<std::string()> selected_conversation;
};

void verify_notification_activity(const NotificationActivitySmokeActions& actions);
} // namespace telegram_like::client::app_desktop
