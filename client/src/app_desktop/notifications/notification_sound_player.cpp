#include "app_desktop/notifications/notification_sound_player.h"

#include <QDebug>
#include "app_desktop/notifications/notification_volume_settings.h"
#include <QUrl>
#include <algorithm>

#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
#include <QAudioOutput>
#include <QMediaPlayer>
#endif

namespace telegram_like::client::app_desktop {
struct NotificationSoundPlayer::Playback {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    QAudioOutput output;
    QMediaPlayer player;
#endif
};

NotificationSoundPlayer::NotificationSoundPlayer(bool muted_test_output) : muted_test_output_(muted_test_output) {}

NotificationSoundPlayer::~NotificationSoundPlayer() = default;

bool NotificationSoundPlayer::volume_supported() {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    return true;
#else
    return false;
#endif
}

int NotificationSoundPlayer::master_volume() { return NotificationVolumeSettings::master_volume(); }

bool NotificationSoundPlayer::save_master_volume(int volume) {
    return NotificationVolumeSettings::save_master_volume(volume);
}

bool NotificationSoundPlayer::play() { return play(master_volume()); }

bool NotificationSoundPlayer::play(int volume) {
    if (volume < 1 || volume > 100) {
        return false;
    }
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    if (!playback_) {
        playback_ = std::make_unique<Playback>();
        auto& state = *playback_;
        state.output.setMuted(muted_test_output_);
        state.player.setAudioOutput(&state.output);
        QObject::connect(&state.player, &QMediaPlayer::mediaStatusChanged, this, [this](auto status) {
            if (status == QMediaPlayer::EndOfMedia && finished) {
                finished();
            }
        });
        QObject::connect(&state.player, &QMediaPlayer::errorOccurred, this, [this](auto, const QString& message) {
            qWarning() << "Notification sound playback failed:" << message;
            if (playback_error) {
                playback_error(message);
            }
        });
        state.player.setSource(QUrl("qrc:/application/notifications/msg_incoming.mp3"));
    }
    auto& state = *playback_;
    state.player.stop();
    state.output.setVolume(float(volume) / 100.f);
    if (playback_requested) {
        playback_requested(volume);
    }
    state.player.play();
    return true;
#else
    return false;
#endif
}

void NotificationSoundPlayer::stop() {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    if (playback_) {
        playback_->player.stop();
    }
#endif
}

float NotificationSoundPlayer::output_volume() const {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    return playback_ ? playback_->output.volume() : 0.f;
#else
    return 0.f;
#endif
}

bool NotificationSoundPlayer::output_muted() const {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    return playback_ && playback_->output.isMuted();
#else
    return false;
#endif
}

} // namespace telegram_like::client::app_desktop
