#include "app_desktop/notifications/notification_sound_player.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <cmath>
#include <iostream>
#include <stdexcept>

using telegram_like::client::app_desktop::NotificationSoundPlayer;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir folder;
    require(folder.isValid(), "Owned notification settings directory missing");
    app.setOrganizationName("Telegram-like-test");
    app.setApplicationName("notification-sound-test");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path());
    try {
        QSettings settings;
        require(NotificationSoundPlayer::master_volume() == 100, "Default master volume changed");
        for (const auto invalid : {0, -1, 101}) {
            require(!NotificationSoundPlayer::save_master_volume(invalid), "Invalid volume accepted");
        }
        for (const auto& invalid : {QVariant(0), QVariant(101), QVariant("broken")}) {
            settings.setValue("notifications/volume", invalid);
            require(NotificationSoundPlayer::master_volume() == 100, "Corrupt volume not normalized");
        }
        require(NotificationSoundPlayer::save_master_volume(37) &&
                    QSettings().value("notifications/volume").toInt() == 37,
                "Master volume not persisted");
        const auto blocked_path = folder.filePath("settings-path-is-a-file");
        QFile blocked(blocked_path);
        require(blocked.open(QIODevice::WriteOnly), "Owned settings failure fixture missing");
        blocked.close();
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, blocked_path);
        require(!NotificationSoundPlayer::save_master_volume(82), "Failed settings write reported success");
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path());
        require(NotificationSoundPlayer::master_volume() == 37, "Failed write changed existing local volume");
        QFile tone(":/application/notifications/msg_incoming.mp3");
        require(tone.open(QIODevice::ReadOnly) && tone.size() == 34480, "Pinned default sound resource missing");
        NotificationSoundPlayer player(true);
        if (!NotificationSoundPlayer::volume_supported()) {
            require(!player.play(), "Unsupported build claimed playback");
            std::cout << "notification local settings and unsupported audio path ok\n";
            return 0;
        }
        bool ended = false;
        QString error;
        int requests = 0;
        player.finished = [&] { ended = true; };
        player.playback_error = [&](const QString& message) { error = message; };
        player.playback_requested = [&](int volume) {
            require(volume == 37, "Player did not use saved master volume");
            ++requests;
        };
        require(player.play() && player.output_muted() && std::abs(player.output_volume() - .37f) < .001f,
                "Muted actual output did not apply volume");
        QElapsedTimer deadline;
        deadline.start();
        while (!ended && error.isEmpty() && deadline.elapsed() < 12000) {
            app.processEvents();
            QThread::msleep(5);
        }
        require(error.isEmpty() && ended && requests == 1, "Actual notification MP3 did not decode to completion");
        player.stop();
        require(NotificationSoundPlayer::save_master_volume(1) && NotificationSoundPlayer::master_volume() == 1 &&
                    NotificationSoundPlayer::save_master_volume(100) && NotificationSoundPlayer::master_volume() == 100,
                "Volume endpoints failed");
        std::cout << "notification master settings, actual muted decoder and volume output ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
