#pragma once

#include "backend/backend_models.h"

#include <QByteArray>
#include <QImage>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>
#include <string>

namespace telegram_like::client::app_desktop {

// One capture/playback device pair per conference. Encrypted transports are
// participant-scoped and never open additional microphones or audio sinks.
class NativeConferenceMedia final : public QObject {
public:
    explicit NativeConferenceMedia(QObject* parent = nullptr);
    ~NativeConferenceMedia() override;

    bool start(const backend::ConferenceMediaResult& routes, const QByteArray& input,
               const QByteArray& output, bool synthetic = false);
    bool update_peers(const backend::ConferenceMediaResult& routes);
    bool set_devices(const QByteArray& input, const QByteArray& output);
    void set_muted(bool muted);
    // Consume local capture peaks, including muted input; playback never contributes.
    float take_input_level();
    void set_camera(bool enabled, const QByteArray& device = {});
    bool set_noise_suppression(bool enabled);
    bool noise_suppression_enabled() const;
    // Capture frames pass through local processing; prepared wire frames bypass it.
    bool send_capture_frame(const QByteArray& mono_pcm);
    bool send_audio_frame(const QByteArray& mono_pcm);
    bool send_video_frame(const QImage& image);

    std::function<void(std::string, QString)> peer_status_changed;
    std::function<void(std::string, QByteArray)> audio_received;
    std::function<void(std::string, QImage)> video_received;
    std::function<void(QByteArray)> mixed_audio;
    std::function<void(QString)> device_error;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace telegram_like::client::app_desktop
