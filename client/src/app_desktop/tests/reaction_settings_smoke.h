#pragma once

#include "app_desktop/notifications/reaction_settings_controller.h"
#include <QString>
#include <functional>

namespace telegram_like::client::app_desktop {
struct ReactionSettingsSmokeActions {
    QWidget* host = nullptr;
    ReactionSettingsController* controller = nullptr;
    QString evidence;
    std::function<QDialog*()> open_parent;
    std::function<QDialog*()> active;
    std::function<void()> close_all;
    std::function<QDialog*()> cover;
    std::function<void()> invalidate;
};

void verify_reaction_settings(const ReactionSettingsSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
