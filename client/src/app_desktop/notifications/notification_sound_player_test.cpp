#include "app_desktop/notifications/notification_sound_player.h"
#include "app_desktop/notifications/notification_volume_settings.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>
#include <cmath>
#include <iostream>
#include <stdexcept>

using telegram_like::client::app_desktop::NotificationSoundPlayer;
using telegram_like::client::app_desktop::NotificationVolumeSettings;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
void verify_account_volumes() {
    const auto scope = NotificationVolumeSettings::account_scope("project", false, " LOCALHOST ", 8787, {}, "u_alice");
    require(!scope.isEmpty() && scope == NotificationVolumeSettings::account_scope("project", false, "localhost", 8787,
                                                                                   "unused-for-tcp", "u_alice"),
            "Endpoint canonicalization or stable authenticated identity changed");
    NotificationVolumeSettings alice(scope);
    require(alice.category_volume("private") == 0 && alice.peer_volume("peer/a") == 0 &&
                alice.effective_volume("private", "peer/a") == 37,
            "Missing overrides did not inherit the actual master volume");
    for (const auto value : {0, -1, 101}) {
        require(!alice.save_category_volume("private", value) && !alice.save_peer_volume("peer/a", value),
                "Invalid account volume accepted");
    }
    require(!alice.save_category_volume("bad/category", 20) && !alice.save_peer_volume({}, 20) &&
                !NotificationVolumeSettings(QString()).save_peer_volume("peer/a", 20),
            "Invalid category/peer/account scope accepted");
    require(alice.save_category_volume("private", 62) && alice.effective_volume("private", "peer/a") == 62 &&
                alice.effective_volume("groups", "peer/a") == 37 && alice.save_peer_volume("peer/a", 18) &&
                alice.effective_volume("private", "peer/a") == 18 &&
                NotificationVolumeSettings(scope).peer_volume("peer/a") == 18,
            "Peer/category/master replacement or local readback failed");
    for (const auto& other :
         {NotificationVolumeSettings::account_scope("project", false, "localhost", 8787, {}, "u_bob"),
          NotificationVolumeSettings::account_scope("other", false, "localhost", 8787, {}, "u_alice"),
          NotificationVolumeSettings::account_scope("project", true, "localhost", 8787, {}, "u_alice"),
          NotificationVolumeSettings::account_scope("project", false, "elsewhere", 8787, {}, "u_alice"),
          NotificationVolumeSettings::account_scope("project", false, "localhost", 8788, {}, "u_alice"),
          NotificationVolumeSettings::account_scope("project", true, "localhost", 8787, "other", "u_alice")}) {
        require(other != scope && NotificationVolumeSettings(other).effective_volume("private", "peer/a") == 37,
                "Volume leaked between accounts/providers/transports/endpoints");
    }
    require(NotificationVolumeSettings::account_scope("project", false, "localhost", 8787, {}, {}).isEmpty(),
            "Unauthenticated account identity accepted");
    QSettings settings;
    const auto category_key = "notifications/accounts/" + scope + "/volume/categories/private";
    for (const auto& invalid : {QVariant(0), QVariant(-1), QVariant(101), QVariant("broken")}) {
        settings.setValue(category_key, invalid);
        require(alice.category_volume("private") == 0 && alice.effective_volume("private", "different-peer") == 37,
                "Malformed category volume overrode master fallback");
    }
    require(alice.save_category_volume("private", 62), "Valid category could not replace corrupt value");
    require(!settings.allKeys().contains("preview/notifications/volume/private"),
            "Actual preferences wrote preview namespace");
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
        verify_account_volumes();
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
        player.playback_requested = [&](int volume) {
            require(volume == 63, "Explicit playback volume ignored");
            ++requests;
        };
        require(player.play(63) && std::abs(player.output_volume() - .63f) < .001f && requests == 2 &&
                    NotificationSoundPlayer::master_volume() == 37,
                "Explicit playback rewrote or multiplied the master volume");
        require(!player.play(0) && !player.play(101) && requests == 2, "Invalid explicit playback volume accepted");
        player.stop();
        player.playback_requested = {};
        QFile custom_file(":/test/notification-tone-short.mp3");
        require(custom_file.open(QIODevice::ReadOnly), "Owned custom audio fixture missing");
        const auto custom_bytes = custom_file.readAll();
        const auto custom_hash = QCryptographicHash::hash(custom_bytes, QCryptographicHash::Sha256).toHex();
        tone.seek(0);
        const auto default_hash = QCryptographicHash::hash(tone.readAll(), QCryptographicHash::Sha256).toHex();
        require(custom_hash != default_hash, "Custom fixture duplicates the default sound");
        for (const bool custom : {true, false, true}) {
            ended = false;
            error.clear();
            require(custom ? player.play(custom_bytes, 24) : player.play(24), "Audio source switch failed");
            require(player.source_sha256() == (custom ? custom_hash : default_hash),
                    "Player retained a stale audio source after switching");
            deadline.restart();
            while (!ended && error.isEmpty() && deadline.elapsed() < 12000) {
                app.processEvents();
                QThread::msleep(5);
            }
            require(error.isEmpty() && ended && player.output_muted() &&
                        std::abs(player.output_volume() - .24f) < .001f,
                    "Custom/default audio switch did not decode with the requested output volume");
        }
        require(!player.play(QByteArray(), 24) && !player.play(QByteArray(102401, 'x'), 24) &&
                    !player.play(custom_bytes, 24, "application/octet-stream") &&
                    !player.play(custom_bytes, 0),
                "Invalid custom audio input was accepted");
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
