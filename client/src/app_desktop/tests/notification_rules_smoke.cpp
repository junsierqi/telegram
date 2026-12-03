#include "app_desktop/tests/notification_rules_smoke.h"

#include "app_desktop/notifications/notification_sound_player.h"
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QThread>
#include <QWidget>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready) {
    QElapsedTimer deadline;
    deadline.start();
    while (!ready() && deadline.elapsed() < 8000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

void marker(const QDir& folder, const QString& name) {
    QFile file(folder.filePath(name));
    require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Notification freshness marker failed");
}
} // namespace

void verify_notification_rules(const NotificationRulesSmokeActions& actions) {
    require(actions.host && actions.player, "Actual notification freshness workflow missing");
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("notification-rules-input.json"));
    require(input.open(QIODevice::ReadOnly), "Notification freshness input missing");
    const auto scenario = QJsonDocument::fromJson(input.readAll()).object()["case"].toString();
    int sounds = 0;
    actions.player->playback_requested = [&](int volume) {
        require(volume == 37 && actions.player->output_muted(),
                "Freshness test audio is not volume-controlled and muted");
        ++sounds;
    };
    struct ClearCallback {
        NotificationSoundPlayer* player;
        ~ClearCallback() { player->playback_requested = {}; }
    } clear{actions.player};
    require(NotificationSoundPlayer::save_master_volume(37), "Owned master preference failed");
    QSettings settings;
    settings.setValue("notifications/Play a sound", true);
    settings.setValue("notifications/Desktop notifications", false);
    settings.setValue("notifications/Flash the taskbar icon", false);
    actions.prepare();
    require(!actions.host->isActiveWindow(), "Freshness fixture still foreground");
    marker(folder, "ui-ready");
    const auto incoming = [&](int phase) {
        require(
            wait_for([&] { return QFile::exists(folder.filePath("incoming-" + QString::number(phase) + "-sent")); }),
            "Freshness server did not send the next message");
        require(wait_for([&] { return actions.received("Owned notification freshness " + QString::number(phase)); }),
                "Actual queued message did not reach desktop store");
    };
    incoming(0);
    require(sounds == 0, "Incoming sound escaped before authoritative initial policy was available");
    marker(folder, "initial-policy-checked");
    require(wait_for([&] { return actions.completed_responses() >= 1; }),
            "Actual initial policy callback not observed");
    if (scenario == "initial-enabled") {
        require(wait_for([&] { return sounds == 1 && actions.account_enabled() == true; }),
                "Allowed pending message was lost after initial policy arrived");
    } else if (scenario == "initial-failure-disabled") {
        require(wait_for([&] { return actions.completed_responses() >= 2 && actions.account_enabled() == false; }),
                "Failed initial policy did not recover authoritative disabled state");
        require(sounds == 0, "Failed initial policy defaulted to allowing sound");
    } else {
        require(actions.account_enabled() == false && sounds == 0,
                "Late initial reply replaced authoritative pushed account policy");
        marker(folder, "second-ready");
        incoming(1);
        require(sounds == 0 && actions.account_enabled() == false,
                "Late old policy allowed a later disabled notification");
        actions.request_refresh();
        marker(folder, "third-ready");
        incoming(2);
        require(wait_for([&] { return sounds == 1 && actions.account_enabled() == true; }),
                "New enabled account policy did not permit ordinary sound");
        marker(folder, "release-all-ready");
        require(wait_for([&] { return actions.completed_responses() >= 2; }),
                "Actual late second callback not observed");
        require(actions.account_enabled() == true, "Late disabled reply replaced newer enabled policy");
        marker(folder, "fourth-ready");
        incoming(3);
        require(sounds == 2, "Late response lost or duplicated the later enabled notification");
    }
    marker(folder, "release-all-ready");
    require(wait_for([&] { return QFile::exists(folder.filePath("server-released")); }),
            "Owned response cleanup missing");
    actions.player->stop();
    marker(folder, "ui-finished");
}
} // namespace telegram_like::client::app_desktop
