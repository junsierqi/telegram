#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <functional>
#include <memory>

namespace telegram_like::client::app_desktop {

// Device-local playback. Account notification permissions remain in the service.
class NotificationSoundPlayer final : public QObject {
public:
    explicit NotificationSoundPlayer(bool muted_test_output = false);
    ~NotificationSoundPlayer() override;

    static bool volume_supported();
    static int master_volume();
    static bool save_master_volume(int volume);
    bool play();
    bool play(int volume);
    bool play(const QByteArray& contents, int volume, const QString& mime_type = "audio/mpeg");
    QByteArray source_sha256() const;
    void stop();
    float output_volume() const;
    bool output_muted() const;

    std::function<void()> finished;
    std::function<void(const QString&)> playback_error;
    std::function<void(int)> playback_requested;

private:
    bool play_source(const QByteArray& contents, int volume, const QString& mime_type);
    struct Playback;
    std::unique_ptr<Playback> playback_;
    bool muted_test_output_ = false;
};

} // namespace telegram_like::client::app_desktop
