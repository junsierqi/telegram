#include "app_desktop/platform/media_devices.h"

#include <algorithm>
#include <utility>

#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
#include <QAudioDevice>
#include <QCameraDevice>
#include <QMediaDevices>
#endif

namespace telegram_like::client::app_desktop {

QVector<NativeMediaDevice> native_media_devices(NativeMediaDeviceKind kind, bool preview) {
    // Fixtures must return before constructing or querying a hardware monitor.
    if (preview) {
        if (kind == NativeMediaDeviceKind::Playback) {
            return {{"preview-speakers", "Built-in Speakers"}, {"preview-headphones", "USB Headphones"}};
        }
        if (kind == NativeMediaDeviceKind::Capture) {
            return {{"preview-microphone", "Built-in Microphone"}, {"preview-usb-microphone", "USB Microphone"}};
        }
        return {{"preview-camera", "Integrated Camera"}, {"preview-usb-camera", "USB Camera"}};
    }
    QVector<NativeMediaDevice> result;
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    if (kind == NativeMediaDeviceKind::Camera) {
        for (const auto& device : QMediaDevices::videoInputs()) {
            result.push_back({device.id(), device.description()});
        }
    } else {
        const auto devices = kind == NativeMediaDeviceKind::Capture
            ? QMediaDevices::audioInputs() : QMediaDevices::audioOutputs();
        for (const auto& device : devices) {
            result.push_back({device.id(), device.description()});
        }
    }
#endif
    return result;
}

bool native_audio_devices_supported() {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    return true;
#else
    return false;
#endif
}

NativeMediaDevices::NativeMediaDevices(bool preview, QObject* parent)
    : QObject(parent), preview_(preview) {
    setObjectName("nativeMediaDevices");
    for (const auto kind : {NativeMediaDeviceKind::Playback, NativeMediaDeviceKind::Capture,
                           NativeMediaDeviceKind::Camera}) {
        updateDevices(kind, native_media_devices(kind, preview_));
    }
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    if (!preview_) {
        auto* monitor = new QMediaDevices(this);
        connect(monitor, &QMediaDevices::audioOutputsChanged, this, &NativeMediaDevices::refresh);
        connect(monitor, &QMediaDevices::audioInputsChanged, this, &NativeMediaDevices::refresh);
        connect(monitor, &QMediaDevices::videoInputsChanged, this, &NativeMediaDevices::refresh);
    }
#endif
}

QVector<NativeMediaDevice> NativeMediaDevices::devices(NativeMediaDeviceKind kind) const {
    return devices_.value(static_cast<int>(kind));
}

void NativeMediaDevices::updateDevices(NativeMediaDeviceKind kind, QVector<NativeMediaDevice> devices) {
    const auto previous = devices_.value(static_cast<int>(kind));
    for (const auto& old : previous) {
        const bool found = std::any_of(devices.cbegin(), devices.cend(), [&](const auto& current) {
            return current.id == old.id;
        });
        if (!found) {
            auto missing = old;
            missing.inactive = true;
            devices.push_back(std::move(missing));
        }
    }
    devices_[static_cast<int>(kind)] = std::move(devices);
}

void NativeMediaDevices::refresh() {
    if (preview_) {
        return;
    }
    for (const auto kind : {NativeMediaDeviceKind::Playback, NativeMediaDeviceKind::Capture,
                           NativeMediaDeviceKind::Camera}) {
        updateDevices(kind, native_media_devices(kind, false));
    }
    emit devicesChanged();
}

bool NativeMediaDevices::setPreviewDevices(NativeMediaDeviceKind kind, QVector<NativeMediaDevice> devices) {
    if (!preview_) {
        return false;
    }
    updateDevices(kind, std::move(devices));
    emit devicesChanged();
    return true;
}

} // namespace telegram_like::client::app_desktop
