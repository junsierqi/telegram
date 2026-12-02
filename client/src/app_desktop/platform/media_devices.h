#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

namespace telegram_like::client::app_desktop {

enum class NativeMediaDeviceKind { Playback, Capture, Camera };
struct NativeMediaDevice {
    QByteArray id;
    QString name;
    bool inactive = false;
};
[[nodiscard]] QVector<NativeMediaDevice> native_media_devices(NativeMediaDeviceKind kind, bool preview);
[[nodiscard]] bool native_audio_devices_supported();

// Keeps recently disconnected devices for the source-style Unavailable group.
// Preview models never create QMediaDevices or enumerate physical hardware.
class NativeMediaDevices final : public QObject {
    Q_OBJECT
public:
    explicit NativeMediaDevices(bool preview, QObject* parent = nullptr);
    [[nodiscard]] QVector<NativeMediaDevice> devices(NativeMediaDeviceKind kind) const;
    bool setPreviewDevices(NativeMediaDeviceKind kind, QVector<NativeMediaDevice> devices);
signals:
    void devicesChanged();
private:
    void refresh();
    void updateDevices(NativeMediaDeviceKind kind, QVector<NativeMediaDevice> devices);
    bool preview_ = false;
    QHash<int, QVector<NativeMediaDevice>> devices_;
};

} // namespace telegram_like::client::app_desktop
