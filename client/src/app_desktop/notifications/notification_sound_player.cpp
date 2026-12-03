#include "app_desktop/notifications/notification_sound_player.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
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
    QBuffer buffer;
    QMediaPlayer player;
    QByteArray source_sha256;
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
    return play_source({}, volume, {});
}

bool NotificationSoundPlayer::play(const QByteArray& contents, int volume, const QString& mime_type) {
    if (contents.isEmpty() || contents.size() > 100 * 1024 ||
        (mime_type != "audio/mpeg" && mime_type != "audio/ogg" && mime_type != "audio/wav")) {
        return false;
    }
    return play_source(contents, volume, mime_type);
}

bool NotificationSoundPlayer::play_source(const QByteArray& contents, int volume, const QString& mime_type) {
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
    }
    auto& state = *playback_;
    state.player.stop();
    // Release the old media backend before replacing its QIODevice backing bytes.
    state.player.setSource({});
    state.buffer.close();
    if (contents.isEmpty()) {
        QFile resource(":/application/notifications/msg_incoming.mp3");
        if (!resource.open(QIODevice::ReadOnly)) {
            return false;
        }
        state.source_sha256 = QCryptographicHash::hash(resource.readAll(), QCryptographicHash::Sha256).toHex();
        state.player.setSource(QUrl("qrc:/application/notifications/msg_incoming.mp3"));
    } else {
        state.buffer.setData(contents);
        if (!state.buffer.open(QIODevice::ReadOnly)) {
            return false;
        }
        state.source_sha256 = QCryptographicHash::hash(contents, QCryptographicHash::Sha256).toHex();
        const auto extension = mime_type == "audio/ogg" ? "ogg" : mime_type == "audio/wav" ? "wav" : "mp3";
        state.player.setSourceDevice(&state.buffer, QUrl(QStringLiteral("notification.") + extension));
    }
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

QByteArray NotificationSoundPlayer::source_sha256() const {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    return playback_ ? playback_->source_sha256 : QByteArray();
#else
    return {};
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
