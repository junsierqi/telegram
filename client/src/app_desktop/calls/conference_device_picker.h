#pragma once

#include "app_desktop/platform/media_devices.h"

#include <QString>

#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {

struct ConferenceDevicePickerOptions {
    NativeMediaDevices* devices = nullptr;
    NativeMediaDeviceKind kind = NativeMediaDeviceKind::Playback;
    QString title;
    QString preference_key;
    QString inherited_key;
    std::function<bool()> account_valid;
    std::function<void()> changed;
};

QDialog* create_conference_device_picker(QWidget* parent, ConferenceDevicePickerOptions options);

} // namespace telegram_like::client::app_desktop
