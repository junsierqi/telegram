#include "app_desktop/tests/notification_activity_smoke.h"

#include "app_desktop/notifications/notification_sound_player.h"
#include <QAbstractAnimation>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QThread>
#include <QToolButton>
#include <memory>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& predicate, int timeout_ms = 15000) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < timeout_ms) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return predicate();
}

void capture(QWidget* widget, const QDir& folder, const QString& name) {
    require(wait_for([&] {
                for (auto* animation : widget->findChildren<QAbstractAnimation*>()) {
                    if (animation->state() != QAbstractAnimation::Stopped) {
                        return false;
                    }
                }
                return widget->isVisible() && widget->visibleRegion().contains(widget->rect());
            }),
            "Actual activity card did not settle");
    require(widget->grab().save(folder.filePath(name + ".png")), "Activity card capture failed");
}

struct PlayerObserver {
    NotificationSoundPlayer* player;
    ~PlayerObserver() { player->playback_requested = {}; }
};
} // namespace

void verify_notification_activity(const NotificationActivitySmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("notification-activity-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned activity configuration missing");
    const auto config = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = config["case"].toString("reaction");
    const auto mark = [&](const QString& name) {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Activity workflow marker failed");
    };
    const auto plays = std::make_shared<int>(0);
    PlayerObserver observer{actions.player};
    actions.player->playback_requested = [plays](int) { ++*plays; };
    actions.prepare_incoming();
    require(wait_for([&] { return actions.controller->pending() == 0; }), "Initial activity sync did not complete");
    require(actions.controller->notices().empty(), "Quiet initial synchronization displayed historical notification");
    if (scenario == "quiet") {
        require(actions.controller->unread_count() == 1, "Actual durable historical activity was not restored");
    }
    mark("activity-ui-ready");
    if (scenario == "source-none" || scenario == "blocked" || scenario == "device-disabled" ||
        scenario == "device-disabled-read") {
        require(wait_for([&] { return actions.controller->unread_count() == 1; }),
                "Suppressed real event was not retained unread");
        require(wait_for([&] { return actions.controller->pending() == 0; }), "Suppressed activity did not settle");
        require(actions.controller->notices().empty(), "Disabled or blocked actor displayed notification");
        if (scenario == "device-disabled-read") {
            actions.host->show();
            actions.host->raise();
            actions.host->activateWindow();
            QApplication::setActiveWindow(actions.host);
            require(wait_for([&] {
                        actions.controller->mark_visible();
                        return actions.controller->unread_count() == 0 && actions.controller->pending() == 0;
                    }),
                    "Disabling banners prevented actual visible activity from being read");
            require(actions.controller->notices().empty(), "Visible disabled activity displayed a card");
        }
        require(*plays == 0, "Suppressed activity played audio");
        mark("activity-ui-passed");
        return;
    }
    if (scenario == "read-before-popup" || scenario == "stale" || scenario == "controller-closed") {
        require(wait_for([&] { return QFile::exists(folder.filePath("activity-verify-held")); }),
                "Actual targeted verification was not held");
        require(actions.controller->notices().empty(), "Card displayed before authoritative verification");
        if (scenario == "stale") {
            actions.invalidate();
        }
        QPointer<QObject> controller(actions.controller);
        if (scenario == "controller-closed") {
            actions.destroy_controller();
        }
        mark("activity-verify-observed");
        if (scenario == "read-before-popup") {
            require(wait_for([&] { return actions.controller->unread_count() == 0; }),
                    "Actual cross-session read push was not received");
            mark("activity-read-observed");
        }
        require(wait_for([&] { return QFile::exists(folder.filePath("activity-verify-released")); }),
                "Owned verification response release missing");
        if (scenario != "controller-closed") {
            require(wait_for([&] { return actions.controller->pending() == 0; }),
                    "Held activity completion did not settle");
            require(actions.controller->notices().empty(), "Read or stale verification displayed a card");
        } else {
            require(!controller, "Actual controller did not close");
            require(wait_for([&] { return !actions.host->findChild<QPushButton*>("desktopActivityNotification"); }),
                    "Destroyed controller produced a late card");
        }
        require(*plays == 0, "Read/stale activity played audio");
        mark("activity-ui-passed");
        return;
    }
    require(wait_for([&] { return actions.controller->notices().size() == 1; }), "Actual live activity card missing");
    QPointer<QPushButton> notice(actions.controller->notices().front());
    auto* title = notice->findChild<QLabel*>("notificationActivityTitle");
    auto* sender = notice->findChild<QLabel*>("notificationActivitySender");
    auto* body = notice->findChild<QLabel*>("notificationActivityBody");
    require(title && sender && body && title->text() == config["peer_title"].toString(),
            "Actual activity native title missing");
    require(!notice->findChild<QPushButton*>("notificationReplySend") &&
                !notice->findChild<QWidget*>("notificationActions"),
            "Activity invented message reply controls");
    if (scenario == "no-sender") {
        require(!sender->isVisible() && !notice->accessibleDescription().contains(config["actor_name"].toString()),
                "Source sender privacy leaked actor name");
    } else {
        require(sender->isVisible() && sender->text() == config["actor_name"].toString(),
                "Actual actor subtitle missing");
    }
    if (scenario == "no-content") {
        require(body->text().contains("to your message") &&
                    !notice->accessibleDescription().contains("Owned activity target"),
                "Hidden notification content leaked target text");
    } else if (scenario == "poll") {
        require(body->text().contains("voted for") && body->text().contains("First"),
                "Actual vote body not aligned with source wording");
    } else {
        require(body->text().contains("to your"), "Actual reaction body missing");
    }
    require(*plays == 0, "Live reaction/poll activity played a message sound");
    if (!config["body_contains"].toString().isEmpty()) {
        require(body->text().contains(config["body_contains"].toString()), "Typed media reaction wording missing");
    }
    capture(notice, folder, "activity-live");

    if (scenario == "cooldown" || scenario == "distinct-kind") {
        auto* close = notice->findChild<QToolButton*>("notificationActivityClose");
        require(close, "Actual notification Close missing");
        close->click();
        require(wait_for([&] { return actions.controller->notices().empty(); }), "Close did not dismiss card");
        const int completed = actions.controller->completed_requests();
        mark("activity-second-ready");
        if (scenario == "cooldown") {
            require(wait_for([&] {
                        return actions.controller->completed_requests() > completed &&
                               actions.controller->pending() == 0;
                    }),
                    "Second actual reaction was not verified");
            require(actions.controller->notices().empty(), "Same-message reaction bypassed source one-hour cooldown");
            actions.advance_clock(60LL * 60 * 1000 + 1);
            mark("activity-third-ready");
        }
        require(wait_for([&] { return actions.controller->notices().size() == 1; }),
                "Independent kind or expired cooldown failed to display actual card");
        notice = actions.controller->notices().front();
        capture(notice, folder, "activity-next");
    }
    notice->click();
    QPointer<QDialog> cover;
    if (scenario == "covered") {
        require(wait_for([&] { return QFile::exists(folder.filePath("activity-read-held")); }),
                "Actual read response was not held");
        cover = actions.cover();
        mark("activity-read-release");
    }
    if (scenario == "read-failure") {
        require(wait_for([&] { return !actions.controller->last_error().isEmpty(); }),
                "Actual failed read was not exposed");
        require(actions.controller->unread_count() > 0, "Failed write faked successful read locally");
        mark("activity-read-failure-observed");
    }
    require(wait_for([&] { return actions.controller->unread_count() == 0 && actions.controller->pending() == 0; }),
            "Actual notification click/read did not clear owned unread state");
    require(actions.selected_conversation() == config["conversation_id"].toString().toStdString(),
            "Actual card click did not navigate to its target conversation");
    if (cover) {
        require(cover->isVisible() && actions.active_dialog() == cover, "Late read ACK dismissed a different modal");
        cover->reject();
    }
    require(*plays == 0, "Activity click/read played message sound");
    mark("activity-ui-passed");
}
} // namespace telegram_like::client::app_desktop
