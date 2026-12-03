#include "app_desktop/tests/notification_volume_smoke.h"

#include "app_desktop/notifications/notification_sound_player.h"
#include <QAbstractAnimation>
#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QThread>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool value, const char* message) {
    if (!value) {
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

void key(QWidget* target, int value) {
    QKeyEvent press(QEvent::KeyPress, value, Qt::NoModifier);
    QKeyEvent release(QEvent::KeyRelease, value, Qt::NoModifier);
    QApplication::sendEvent(target, &press);
    QApplication::sendEvent(target, &release);
}

QAction* tone_action(QMenu* menu) {
    for (auto* action : menu->actions()) {
        if (action->text() == "Select tone") {
            return action;
        }
        if (action->menu()) {
            if (auto* nested = tone_action(action->menu())) {
                return nested;
            }
        }
    }
    return nullptr;
}
} // namespace

void verify_notification_volume(const NotificationVolumeSmokeActions& actions) {
    const auto& ui = actions.ui;
    const QDir folder(ui.evidence);
    QFile input(folder.filePath("volume-case"));
    require(input.open(QIODevice::ReadOnly), "Owned volume scenario missing");
    const auto scenario = QString::fromUtf8(input.readAll());
    require(NotificationSoundPlayer::save_master_volume(37), "Owned master volume save failed");
    QSettings settings;
    settings.setValue("notifications/Play a sound", true);
    settings.setValue("notifications/Desktop notifications", false);
    settings.setValue("notifications/Flash the taskbar icon", false);
    int requests = 0;
    int requested_volume = 0;
    ui.player->playback_requested = [&](int volume) {
        require(ui.player->output_muted() && std::abs(ui.player->output_volume() - volume / 100.f) < .001f,
                "Actual output is not muted or selected volume was not applied");
        requested_volume = volume;
        ++requests;
    };
    struct ClearCallback {
        NotificationSoundPlayer* player;
        ~ClearCallback() { player->playback_requested = {}; }
    } clear{ui.player};
    const auto capture = [&](QWidget* page, const QString& name) {
        require(page && page->grab().save(folder.filePath(name + ".png")), "Volume capture failed");
    };
    const auto peer = [&] {
        ui.host->show();
        auto* menu = ui.open_peer_menu();
        auto* select = tone_action(menu);
        require(select && select->isEnabled(), "Actual peer Select tone missing");
        select->trigger();
        menu->close();
        menu->deleteLater();
        QPointer<QDialog> dialog = ui.tone_dialog();
        auto* slider = dialog ? dialog->findChild<QSlider*>("notificationToneVolume") : nullptr;
        require(slider && wait_for([&] { return slider->isVisible(); }), "Peer volume slider missing");
        return std::pair(dialog, slider);
    };
    const auto change = [&](QSlider* slider, int value) {
        slider->setValue(value + 1);
        key(slider, Qt::Key_Left);
        require(slider->value() == value, "Completed keyboard volume interaction failed");
    };
    const auto save = [&](QDialog* dialog) {
        auto* button = dialog->findChild<QPushButton*>("notificationToneSave");
        require(button && button->isEnabled(), "Tone Save unavailable");
        button->click();
    };
    const auto incoming = [&](int phase, int expected) {
        const int before = requests;
        ui.prepare_incoming();
        QFile marker(folder.filePath("volume-incoming-" + QString::number(phase) + "-ready"));
        require(marker.open(QIODevice::WriteOnly) && marker.write("ready") == 5, "Incoming volume marker failed");
        marker.close();
        const auto text = "Owned notification volume " + QString::number(phase);
        require(wait_for([&] { return ui.received(text) && (!expected || requests == before + 1); }),
                "Real incoming volume message or playback missing");
        require(expected ? requests == before + 1 && requested_volume == expected : requests == before,
                "Incoming volume precedence or authoritative silence failed");
    };

    if (scenario == "success") {
        auto* page = ui.open_category("Private chats");
        auto* slider = page ? page->findChild<QSlider*>("projectCategoryVolume") : nullptr;
        require(slider && wait_for([&] { return slider->isVisible() && ui.rules().ok; }) && slider->value() == 100,
                "Category slider source default missing");
        slider->setValue(45);
        require(actions.preferences().category_volume("private") == 0 && requests == 0,
                "Programmatic category changes committed or sounded");
        key(slider, Qt::Key_Home);
        require(actions.preferences().category_volume("private") == 1 && requested_volume == 1,
                "Category keyboard endpoint did not save and preview");
        const QPointF end(slider->width() - 8, slider->height() / 2);
        QMouseEvent press(QEvent::MouseButtonPress, end, end, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, end, end, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(slider, &press);
        QApplication::sendEvent(slider, &release);
        require(actions.preferences().category_volume("private") == 100 && requested_volume == 100,
                "Category mouse endpoint did not save and preview");
        change(slider, 62);
        require(actions.preferences().category_volume("private") == 62 && requested_volume == 62 &&
                    actions.preferences().category_volume("groups") == 0,
                "Category volume persisted in wrong scope");
        auto* notification_row = page->findChild<QWidget*>("projectCategoryNotifications");
        auto* notifications = notification_row ? notification_row->findChild<QPushButton*>() : nullptr;
        require(notifications && notifications->isChecked(), "Category volume changed notification enable state");
        const bool settled = wait_for([&] {
            for (auto* animation : page->findChildren<QAbstractAnimation*>()) {
                if (animation->state() != QAbstractAnimation::Stopped) {
                    return false;
                }
            }
            for (auto* label : page->findChildren<QLabel*>()) {
                if (label->text() == "62%" && !label->visibleRegion().contains(label->rect())) {
                    return false;
                }
            }
            return slider->visibleRegion().contains(slider->rect());
        });
        if (!settled) {
            for (auto* widget = static_cast<QWidget*>(slider); widget && widget != page; widget = widget->parentWidget()) {
                std::cerr << "[volume-layout] " << widget->metaObject()->className() << " "
                          << widget->objectName().toStdString() << " size=" << widget->width() << "," << widget->height()
                          << " hint=" << widget->sizeHint().height()
                          << " visible=" << widget->visibleRegion().boundingRect().height() << '\n';
            }
            capture(page, "notification-category-volume-unsettled");
        }
        require(settled, "Category volume capture did not reach a fully visible settled frame");
        capture(page, "notification-category-volume");
        auto* tone = page->findChild<QPushButton*>("projectCategoryTone");
        tone->click();
        auto* category_tone = ui.tone_dialog();
        require(category_tone && !category_tone->findChild<QSlider*>("notificationToneVolume")->isVisible(),
                "Category tone chooser added a slider absent from source");
        category_tone->reject();
        incoming(0, 62);

        auto [draft, volume] = peer();
        require(volume->value() == 100, "Unset peer UI volume did not use source default100");
        change(volume, 18);
        require(requested_volume == 18 && actions.preferences().peer_volume("conv_alice_bob") == 0,
                "Peer draft was not previewed or committed before Save");
        draft->setAttribute(Qt::WA_DeleteOnClose, false);
        QPointer<QDialog> draft_cover = ui.cover();
        volume->setValue(22);
        key(volume, Qt::Key_Left);
        save(draft);
        require(actions.preferences().peer_volume("conv_alice_bob") == 0,
                "Covered peer Save committed its draft");
        draft_cover->reject();
        draft->reject();
        save(draft);
        require(actions.preferences().peer_volume("conv_alice_bob") == 0,
                "Closed peer Save committed its draft");
        draft->deleteLater();
        auto reopened = peer();
        require(reopened.second->value() == 100, "Cancel saved peer draft");
        change(reopened.second, 19);
        key(reopened.first, Qt::Key_Escape);
        require(actions.preferences().peer_volume("conv_alice_bob") == 0, "Escape saved peer volume");
    }

    auto [dialog, slider] = peer();
    change(slider, 18);
    if (scenario == "local-failure") {
        const auto blocked_path = folder.filePath("blocked-settings");
        QFile blocked(blocked_path);
        require(blocked.open(QIODevice::WriteOnly), "Owned local write failure fixture missing");
        blocked.close();
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, blocked_path);
        save(dialog);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path());
        auto* status = dialog->findChild<QLabel*>("notificationToneStatus");
        require(status && status->isVisible() && status->text().contains("volume could not be saved") &&
                    actions.preferences().peer_volume("conv_alice_bob") == 0,
                "Local volume failure was swallowed or changed existing preferences");
        capture(dialog, "notification-volume-local-error");
    }
    save(dialog);
    if (scenario == "cloud-failure") {
        auto* status = dialog->findChild<QLabel*>("notificationToneStatus");
        require(status && wait_for([&] {
                    return status->isVisible() && status->text().contains("Volume saved on this device");
                }) &&
                    actions.preferences().peer_volume("conv_alice_bob") == 18,
                "Cloud failure concealed the source-ordered local save");
        capture(dialog, "notification-volume-cloud-error");
        save(dialog);
    }
    require(wait_for([&] { return !dialog || !dialog->isVisible(); }) &&
                actions.preferences().peer_volume("conv_alice_bob") == 18,
            "Peer Save/retry did not persist local volume and finish");
    auto [saved, volume] = peer();
    require(volume->value() == 18 && NotificationSoundPlayer::master_volume() == 37,
            "Reopened peer lost override or changed master");
    capture(saved, "notification-peer-volume");
    if (scenario == "success") {
        incoming(1, 18);
        incoming(2, 0);
        ui.host->show();
        auto* page = ui.open_category("Private chats");
        auto* category_volume = page->findChild<QSlider*>("projectCategoryVolume");
        QPointer<QDialog> cover = ui.cover();
        category_volume->setValue(55);
        key(category_volume, Qt::Key_Left);
        require(actions.preferences().category_volume("private") == 62, "Covered category committed local preference");
        cover->reject();
        page->setAttribute(Qt::WA_DeleteOnClose, false);
        page->reject();
        category_volume->setValue(54);
        key(category_volume, Qt::Key_Left);
        require(actions.preferences().category_volume("private") == 62, "Closed category committed local preference");
        page->deleteLater();
        auto stale = peer();
        ui.invalidate();
        change(stale.second, 52);
        save(stale.first);
        require(actions.preferences().peer_volume("conv_alice_bob") == 18,
                "Stale account callback committed peer draft");
    }
    ui.close_all();
    ui.player->stop();
    QFile result(folder.filePath("volume-ui-passed"));
    require(result.open(QIODevice::WriteOnly) && result.write("passed") == 6, "Volume result marker failed");
}
} // namespace telegram_like::client::app_desktop
