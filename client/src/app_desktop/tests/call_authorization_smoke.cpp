#include "app_desktop/tests/call_authorization_smoke.h"

#include <QAbstractAnimation>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QThread>
#include <QUrl>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void settle() {
    QApplication::processEvents();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

template <typename Predicate>
void await(Predicate ready, const char* message) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 10000) {
        settle();
        QThread::msleep(5);
    }
    require(ready(), message);
}

QPushButton* row(QDialog* page, bool media) {
    return page ? page->findChild<QPushButton*>(media ? "mediaAcceptCalls" :
        "notificationRow_Accept calls on this device") : nullptr;
}

QPushButton* toggle(QPushButton* button) {
    return button ? button->findChild<QPushButton*>("nativeCallAuthorizationToggle") : nullptr;
}

void click(QPushButton* button) {
    require(button && button->isEnabled(), "The actual call authorization control is unavailable");
    for (auto* parent = button->parentWidget(); parent; parent = parent->parentWidget()) {
        if (auto* scroll = qobject_cast<QScrollArea*>(parent)) {
            scroll->ensureWidgetVisible(button);
        }
    }
    settle();
    const QPointF local(button->rect().center()), global(button->mapToGlobal(local.toPoint()));
    QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(button, &press);
    QApplication::sendEvent(button, &release);
    settle();
}

void capture(QDialog* page, const QString& path) {
    await([page] {
        for (const auto* animation : page->findChildren<QAbstractAnimation*>("nativeToggleAnimation")) {
            if (animation->state() != QAbstractAnimation::Stopped) {
                return false;
            }
        }
        return true;
    }, "Actual call setting toggle animation did not settle");
    settle();
    require(page->grab().save(path), "The actual call setting frame could not be saved");
}

} // namespace

void verify_call_authorization(const CallAuthorizationSmokeActions& actions) {
    const auto provider = actions.provider;
    require(provider && actions.caller && actions.mirror, "Owned actual call authorization fixture missing");
    const auto preview_key = "preview/notifications/acceptCalls/" +
        QString::fromLatin1(QUrl::toPercentEncoding(QString::fromStdString(provider->user_id())));
    const bool had_preview = QSettings().contains(preview_key);
    const auto preview_value = QSettings().value(preview_key);
    const auto open = [&](bool media) {
        (media ? actions.media : actions.notifications)();
        const QPointer<QDialog> page(actions.active());
        require(page && row(page, media) && toggle(row(page, media)), "Actual authorization row is missing");
        await([&] { return page && row(page, media)->isEnabled(); }, "Actual authorization did not load");
        require(!row(page, media)->property("nativeAcceptCallsPreview").toBool(), "Real account used preview authorization");
        return page;
    };
    const auto change = [&](QDialog* page, bool media, bool enabled) {
        auto* button = row(page, media);
        if (toggle(button)->isChecked() != enabled) {
            click(button);
        }
        await([&] { return button->isEnabled() && toggle(button)->isChecked() == enabled; },
              "Actual authorization update did not settle");
        const auto stored = provider->session_call_settings();
        require(stored.ok && stored.calls_disabled == !enabled, "Native call setting did not reach the service");
    };
    auto page = open(false);
    require(toggle(row(page, false))->isChecked(), "Fresh actual authorization was not enabled");
    change(page, false, false);
    capture(page, QDir(actions.output).filePath("call-authorization-notifications-off.png"));
    page = open(true);
    require(!toggle(row(page, true))->isChecked(), "Media settings lost shared authorization state");
    change(page, true, true);
    capture(page, QDir(actions.output).filePath("call-authorization-media-on.png"));
    page = open(false);
    require(toggle(row(page, false))->isChecked(), "Reopened notifications lost service state");
    change(page, false, false);
    const QPointer old_page(page);
    const QPointer old_toggle(toggle(row(page, false)));
    actions.cover();
    require(old_page && old_toggle, "Covered authorization page was unexpectedly destroyed");
    old_toggle->click();
    settle();
    const auto covered = provider->session_call_settings();
    require(covered.ok && covered.calls_disabled, "Covered old page wrote authorization");
    actions.close();
    page = open(false);
    const QPointer stale_toggle(toggle(row(page, false)));
    actions.invalidate();
    stale_toggle->click();
    settle();
    const auto stale = provider->session_call_settings();
    require(stale.ok && stale.calls_disabled, "Stale generation wrote authorization");
    actions.restore();
    actions.close();

    const auto first = actions.caller->call_invite(provider->user_id(), {}, "audio");
    require(first.ok, "Actual disabled incoming call could not be created");
    QElapsedTimer hidden;
    hidden.start();
    while (hidden.elapsed() < 2200) {
        settle();
        require(!actions.call_window(), "Disabled authorization presented an incoming call window");
        QThread::msleep(5);
    }
    const auto alternate = actions.mirror->pending_calls();
    require(alternate.ok && alternate.calls.size() == 1 && alternate.calls.front().call_id == first.call_id,
            "Enabled alternate authorization lost incoming call");
    require(actions.mirror->call_accept(first.call_id).ok && actions.caller->call_end(first.call_id).ok,
            "Alternate authorization could not finish disabled-owner call");
    page = open(true);
    change(page, true, true);
    actions.close();
    const auto second = actions.caller->call_invite(provider->user_id(), {}, "audio");
    require(second.ok, "Actual enabled incoming call could not be created");
    await([&] { return actions.call_window() != nullptr; }, "Enabled authorization did not present actual incoming call");
    require(actions.call_window()->grab().save(QDir(actions.output).filePath("call-authorization-incoming.png")),
            "Actual incoming call frame could not be saved");
    page = open(false);
    change(page, false, false);
    await([&] { return actions.call_window() == nullptr; }, "Confirmed opt-out did not retire local ringing window");
    const auto still_ringing = actions.caller->get_call(second.call_id);
    require(still_ringing.ok && still_ringing.state == "ringing", "Local opt-out globally declined or ended the call");
    require(actions.mirror->call_accept(second.call_id).ok && actions.caller->call_end(second.call_id).ok,
            "Local opt-out prevented another authorization accepting the same call");
    capture(page, QDir(actions.output).filePath("call-authorization-final-off.png"));
    require(QSettings().contains(preview_key) == had_preview && QSettings().value(preview_key) == preview_value,
            "Real authorization mutated preview QSettings");
    QFile result(QDir(actions.output).filePath("call-authorization-result.json"));
    require(result.open(QIODevice::WriteOnly), "Actual call authorization result could not be recorded");
    result.write(QJsonDocument(QJsonObject{{"actor", QString::fromStdString(provider->user_id())},
        {"device", "call-authorization-desktop"}, {"calls_disabled", true}, {"alternate_enabled", true},
        {"first_call", QString::fromStdString(first.call_id)}, {"second_call", QString::fromStdString(second.call_id)},
        {"local_opt_out_left_shared_call_ringing", true}, {"preview_unchanged", true}}).toJson());
    std::cout << "[ok] actual desktop call authorization rows, service state, local incoming opt-out and alternate acceptance\n";
}

} // namespace telegram_like::client::app_desktop
