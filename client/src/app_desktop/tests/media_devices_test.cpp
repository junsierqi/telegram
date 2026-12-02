#include "app_desktop/platform/media_devices.h"

#include <QCoreApplication>

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {
namespace desktop = telegram_like::client::app_desktop;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        desktop::NativeMediaDevices devices(true);
        using Kind = desktop::NativeMediaDeviceKind;
        int changes = 0;
        QObject::connect(&devices, &desktop::NativeMediaDevices::devicesChanged, [&] { ++changes; });
        const auto original = devices.devices(Kind::Capture);
        require(original.size() == 2, "The preview capture devices are missing");
        require(devices.setPreviewDevices(Kind::Capture, {{"new-mic", "New microphone"}}),
                "The preview device model did not accept a hotplug event");
        auto current = devices.devices(Kind::Capture);
        require(changes == 1 && current.size() == 3 && !current.front().inactive,
                "A hotplug update lost its active device or notification");
        for (const auto& old : original) {
            require(std::any_of(current.begin(), current.end(), [&](const auto& device) {
                return device.id == old.id && device.name == old.name && device.inactive;
            }), "A disconnected selection lost its identity or Unavailable state");
        }
        require(devices.setPreviewDevices(Kind::Capture, original), "A microphone could not reconnect");
        current = devices.devices(Kind::Capture);
        require(changes == 2 && current.size() == 3 && !current[0].inactive && !current[1].inactive
                    && current[2].id == "new-mic" && current[2].inactive,
                "A reconnected microphone remained unavailable or duplicated its old entry");
        require(devices.devices(Kind::Playback).size() == 2 && devices.devices(Kind::Camera).size() == 2,
                "Capture hotplug changed an unrelated device category");
        std::cout << "[ok] desktop media device hotplug, reconnect and unavailable identity without hardware\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
