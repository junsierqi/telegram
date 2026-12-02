#pragma once

#include "app_desktop/platform/media_devices.h"

#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {

class NativeGlobalShortcut;

struct ConferenceSettingsOptions {
    NativeMediaDevices* devices = nullptr;
    NativeGlobalShortcut* shortcuts = nullptr;
    std::function<bool()> account_valid;
    std::function<QString()> apply_preferences;
    std::function<float()> input_level;
};

QDialog* create_conference_settings_box(QWidget* parent, ConferenceSettingsOptions options);

} // namespace telegram_like::client::app_desktop
