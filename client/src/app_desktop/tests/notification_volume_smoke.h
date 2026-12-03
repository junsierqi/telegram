#pragma once

#include "app_desktop/notifications/notification_volume_settings.h"
#include "app_desktop/tests/notification_tones_smoke.h"

namespace telegram_like::client::app_desktop {
struct NotificationVolumeSmokeActions {
    NotificationTonesSmokeActions ui;
    std::function<NotificationVolumeSettings()> preferences;
};

void verify_notification_volume(const NotificationVolumeSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
