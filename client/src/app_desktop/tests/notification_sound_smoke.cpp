#include "app_desktop/tests/notification_sound_smoke.h"

#include "app_desktop/notifications/notification_sound_player.h"
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QThread>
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

void key(QWidget* target, int value) {
    QKeyEvent press(QEvent::KeyPress, value, Qt::NoModifier);
    QKeyEvent release(QEvent::KeyRelease, value, Qt::NoModifier);
    QApplication::sendEvent(target, &press);
    QApplication::sendEvent(target, &release);
}

void marker(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Notification marker failed");
}
} // namespace

void verify_notification_sound(const NotificationSoundSmokeActions& actions) {
    require(actions.host && actions.player && NotificationSoundPlayer::volume_supported(),
            "Actual controllable notification audio missing");
    const QDir folder(actions.evidence);
    int requests = 0;
    int requested_volume = 0;
    actions.player->playback_requested = [&](int volume) {
        ++requests;
        requested_volume = volume;
    };
    // Clear the callback before returning or unwinding: it observes stack state.
    struct ClearCallback {
        NotificationSoundPlayer* player;
        ~ClearCallback() { player->playback_requested = {}; }
    } clear{actions.player};
    QSettings settings;
    settings.setValue("notifications/Play a sound", true);
    settings.setValue("notifications/Desktop notifications", false);
    settings.setValue("notifications/Flash the taskbar icon", false);
    QPointer<QDialog> page = actions.open_page();
    auto* slider = page ? page->findChild<QSlider*>("notificationVolume") : nullptr;
    require(slider && slider->isVisible() && slider->minimum() == 1 && slider->maximum() == 100,
            "Project backend master volume slider missing");
    slider->setValue(19);
    require(NotificationSoundPlayer::master_volume() == 100 && requests == 0,
            "Programmatic slider changes committed or sounded");
    key(slider, Qt::Key_Home);
    require(NotificationSoundPlayer::master_volume() == 1 && requested_volume == 1,
            "Keyboard volume did not save and preview");
    const QPointF end(slider->width() - 8, slider->height() / 2);
    QMouseEvent press(QEvent::MouseButtonPress, end, end, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, end, end, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(slider, &press);
    QApplication::sendEvent(slider, &release);
    require(NotificationSoundPlayer::master_volume() == 100 && requested_volume == 100,
            "Mouse volume endpoint did not save and preview");
    slider->setValue(38);
    key(slider, Qt::Key_Left);
    require(NotificationSoundPlayer::master_volume() == 37 && requested_volume == 37 && actions.player->output_muted(),
            "Actual muted player ignored persisted slider volume");
    page = actions.open_page();
    slider = page ? page->findChild<QSlider*>("notificationVolume") : nullptr;
    require(slider && slider->value() == 37, "Reopened page lost local volume");
    QPointer<QDialog> covered = actions.cover();
    slider->setValue(64);
    key(slider, Qt::Key_Left);
    require(NotificationSoundPlayer::master_volume() == 37, "Covered page committed a volume change");
    covered->reject();
    slider->setValue(37);
    auto* sound_row = page->findChild<QWidget*>("notificationRow_Play a sound");
    auto* sound = sound_row ? sound_row->findChild<QPushButton*>() : nullptr;
    auto* wrap = page->findChild<QWidget*>("notificationVolumeWrap");
    require(sound && sound->isCheckable() && wrap, "Sound toggle or volume wrapper missing");
    sound->click();
    require(wait_for([&] { return !slider->isVisible(); }), "Disallowed sound retained volume control");
    sound->click();
    require(wait_for([&] { return slider->isVisible(); }), "Allowed sound did not restore volume control");
    require(wait_for([&] { return wrap->height() >= 60; }), "Master volume expansion did not complete");
    QElapsedTimer animation;
    animation.start();
    require(wait_for([&] { return animation.elapsed() >= 250; }), "Sound toggle animation did not settle");
    require(page->grab().save(folder.filePath("notification-master-volume.png")), "Notification page capture failed");
    page->setAttribute(Qt::WA_DeleteOnClose, false);
    page->reject();
    slider->setValue(55);
    key(slider, Qt::Key_Left);
    require(NotificationSoundPlayer::master_volume() == 37, "Closed page changed local volume");
    page->deleteLater();
    actions.prepare_incoming();
    require(!actions.host->isActiveWindow(), "Incoming sound fixture is still foreground");
    requests = 0;
    const int expected[] = {1, 0, 0, 0, 0, 1};
    for (int phase = 0; phase < 6; ++phase) {
        settings.setValue("notifications/Play a sound", phase != 2);
        const auto before = requests;
        const auto prefix = folder.filePath("incoming-" + QString::number(phase));
        marker(prefix + "-ready");
        require(wait_for([&] { return QFile::exists(prefix + "-sent"); }), "Real incoming server step missing");
        const auto text = "Owned notification sound " + QString::number(phase);
        actions.refresh();
        require(wait_for([&] { return actions.received(text); }), "Real incoming message not in desktop store");
        require(requests - before == expected[phase], "Incoming sound did not respect local/service/silent policy");
        if (expected[phase]) {
            require(requested_volume == 37, "Incoming sound ignored master volume");
        }
        marker(prefix + "-checked");
    }
    require(requests == 2, "Unexpected real incoming playback count");
    actions.player->stop();
}
} // namespace telegram_like::client::app_desktop
