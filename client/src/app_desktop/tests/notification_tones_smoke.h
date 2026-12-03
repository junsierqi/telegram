#pragma once

#include "backend/backend_models.h"
#include <QString>
#include <functional>

class QDialog;
class QMenu;
class QWidget;

namespace telegram_like::client::app_desktop {
class NotificationSoundPlayer;

struct NotificationTonesSmokeActions {
    QWidget* host = nullptr;
    NotificationSoundPlayer* player = nullptr;
    QString evidence;
    std::function<void()> close_all;
    std::function<QDialog*(const QString&)> open_category;
    std::function<QDialog*()> tone_dialog;
    std::function<QMenu*()> open_peer_menu;
    std::function<QDialog*(bool)> open_exception;
    std::function<backend::NotificationRules()> rules;
    std::function<int()> completed_responses;
    std::function<QDialog*()> cover;
    std::function<void()> invalidate;
    std::function<void()> prepare_incoming;
    std::function<bool(const QString&)> received;
};

void verify_notification_tones(const NotificationTonesSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
