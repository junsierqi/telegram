#include "app_desktop/tests/interface_scale_smoke.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QScrollArea>
#include <QSettings>
#include <QSlider>
#include <QThread>
#include <QTimer>

#include <stdexcept>
#include <iostream>

namespace telegram_like::client::app_desktop {
namespace {
constexpr auto mode_key = "appearance/default_interface_scale";
constexpr auto scale_key = "appearance/interface_scale";

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < 5000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

void set_preferences(bool automatic, int percent) {
    QSettings settings;
    settings.setValue(mode_key, automatic);
    settings.setValue(scale_key, percent);
    settings.sync();
}

bool preferences_are(bool automatic, int percent) {
    QSettings settings;
    return settings.value(mode_key).toBool() == automatic && settings.value(scale_key).toInt() == percent;
}

void key(QWidget* target, int code) {
    QKeyEvent down(QEvent::KeyPress, code, Qt::NoModifier);
    QKeyEvent up(QEvent::KeyRelease, code, Qt::NoModifier);
    QApplication::sendEvent(target, &down);
    QApplication::sendEvent(target, &up);
    qApp->processEvents();
}

void drag(QSlider* slider, int target) {
    slider->setFocus();
    const auto position = [slider](int value) {
        return QPointF(7.5 + (slider->width() - 15) * double(value - slider->minimum()) /
                                 (slider->maximum() - slider->minimum()),
                       slider->height() / 2.);
    };
    const auto start = position(slider->value());
    const auto end = position(target);
    QMouseEvent down(QEvent::MouseButtonPress, start, slider->mapToGlobal(start.toPoint()), Qt::LeftButton,
                     Qt::LeftButton, Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove, end, slider->mapToGlobal(end.toPoint()), Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QMouseEvent up(QEvent::MouseButtonRelease, end, slider->mapToGlobal(end.toPoint()), Qt::LeftButton, Qt::NoButton,
                   Qt::NoModifier);
    QApplication::sendEvent(slider, &down);
    QApplication::sendEvent(slider, &move);
    QApplication::sendEvent(slider, &up);
    qApp->processEvents();
}
} // namespace

void verify_interface_scale(const InterfaceScaleSmokeActions& actions) {
    require(actions.host && !actions.evidence.isEmpty(), "Owned scale workflow missing");
    for (const bool hub : {true, false}) {
        const auto prefix = hub ? QStringLiteral("scale-hub-") : QStringLiteral("scale-general-");
        const auto capture = [&](QWidget* widget, const QString& suffix) {
            require(widget && widget->grab().save(QDir(actions.evidence).filePath(prefix + suffix + ".png")),
                    "Scale capture failed");
        };
        actions.host->setProperty("previewScaleRestartRequested", false);
        set_preferences(false, 100);
        QPointer<QDialog> page = actions.open_page(hub);
        auto* slider =
            page ? page->findChild<QSlider*>(hub ? "settingsHubScaleSlider" : "generalInterfaceScaleSlider") : nullptr;
        auto* row = page ? page->findChild<QWidget*>(hub ? "settingsHubScaleRow" : "settingsScaleTitle") : nullptr;
        auto* toggle = row ? row->findChild<QAbstractButton*>() : nullptr;
        require(page && slider && toggle, "Actual scale controls missing");
        for (auto* scroll : page->findChildren<QScrollArea*>()) {
            if (scroll->widget() && scroll->widget()->isAncestorOf(slider)) {
                scroll->ensureWidgetVisible(slider);
            }
        }
        slider->setValue(125);
        qApp->processEvents();
        require(preferences_are(false, 100) && !actions.confirmation(), "Programmatic scale update committed");
        slider->setValue(100);
        QTimer legacy_prompt;
        QObject::connect(&legacy_prompt, &QTimer::timeout, [&] {
            for (auto* widget : QApplication::allWidgets()) {
                if (auto* dialog = qobject_cast<QDialog*>(widget);
                    dialog && dialog->isVisible() && dialog->windowTitle() == "Interface scale") {
                    capture(dialog, "original-information");
                    dialog->reject();
                }
            }
        });
        legacy_prompt.start(5);
        drag(slider, 125);
        legacy_prompt.stop();
        require(slider->value() > 100, "Actual scale drag did not change the proposal");
        require(preferences_are(false, 100), "Scale was saved before restart confirmation");
        QPointer<QDialog> confirmation = actions.confirmation();
        require(confirmation, "Source restart confirmation missing");
        capture(confirmation, "confirm");
        actions.choose(confirmation, false);
        require(wait_for([&] { return !confirmation || !confirmation->isVisible(); }) && slider->value() == 100 &&
                    preferences_are(false, 100),
                "Scale Cancel wrote preferences or failed to restore controls");
        slider->setFocus();
        key(slider, Qt::Key_Right);
        confirmation = actions.confirmation();
        require(confirmation && preferences_are(false, 100), "Keyboard scale did not defer to confirmation");
        key(confirmation, Qt::Key_Escape);
        require(wait_for([&] { return !confirmation || !confirmation->isVisible(); }) && slider->value() == 100,
                "Scale Escape did not restore the configured value");
        slider->setSliderDown(true);
        slider->setSliderDown(false);
        require(!actions.confirmation() && preferences_are(false, 100), "Unchanged scale opened confirmation");
        toggle->click();
        require(preferences_are(true, 100) && !actions.confirmation(), "Same effective default scale required restart");
        drag(slider, 150);
        const auto proposed = slider->value();
        confirmation = actions.confirmation();
        require(confirmation && preferences_are(true, 100), "Custom scale persisted before Restart");
        actions.choose(confirmation, true);
        require(preferences_are(false, proposed) && actions.host->property("previewScaleRestartRequested").toBool(),
                "Explicit Restart did not commit custom scale through controlled launch");
        actions.close_all();

        actions.host->setProperty("previewScaleRestartRequested", false);
        actions.host->setProperty("previewScaleRestartFailure", true);
        set_preferences(false, 150);
        page = actions.open_page(hub);
        row = page->findChild<QWidget*>(hub ? "settingsHubScaleRow" : "settingsScaleTitle");
        toggle = row->findChild<QAbstractButton*>();
        toggle->click();
        confirmation = actions.confirmation();
        require(confirmation && preferences_are(false, 150), "Default scale persisted before confirmation");
        actions.choose(confirmation, true);
        require(confirmation && confirmation->isVisible() && preferences_are(false, 150) &&
                    !actions.host->property("previewScaleRestartRequested").toBool(),
                "Failed restart lost prior preferences");
        capture(confirmation, "launch-error");
        actions.host->setProperty("previewScaleRestartFailure", false);
        actions.choose(confirmation, true);
        require(preferences_are(true, 100) && actions.host->property("previewScaleRestartRequested").toBool(),
                "Restart retry could not recover");
        actions.close_all();
        actions.host->setProperty("previewScaleRestartRequested", false);
        set_preferences(false, 100);
        page = actions.open_page(hub);
        slider = page->findChild<QSlider*>(hub ? "settingsHubScaleSlider" : "generalInterfaceScaleSlider");
        QPointer<QDialog> cover = actions.cover();
        slider->setValue(150);
        slider->setSliderDown(true);
        slider->setSliderDown(false);
        require(preferences_are(false, 100) && !actions.confirmation(), "Covered scale controls committed");
        cover->reject();
        actions.close_all();

        page = actions.open_page(hub);
        page->setAttribute(Qt::WA_DeleteOnClose, false);
        slider = page->findChild<QSlider*>(hub ? "settingsHubScaleSlider" : "generalInterfaceScaleSlider");
        page->reject();
        slider->setValue(150);
        slider->setSliderDown(true);
        slider->setSliderDown(false);
        require(preferences_are(false, 100) && !actions.confirmation(), "Closed scale controls committed");
        page->deleteLater();
        qApp->processEvents();

        page = actions.open_page(hub);
        slider = page->findChild<QSlider*>(hub ? "settingsHubScaleSlider" : "generalInterfaceScaleSlider");
        slider->setValue(150);
        slider->setSliderDown(true);
        slider->setSliderDown(false);
        confirmation = actions.confirmation();
        require(confirmation, "Concurrent-preference confirmation missing");
        set_preferences(false, 175);
        actions.choose(confirmation, true);
        require(preferences_are(false, 175) && !actions.host->property("previewScaleRestartRequested").toBool(),
                "Old confirmation overwrote newer preferences");
        actions.choose(confirmation, false);
        require(preferences_are(false, 175), "Cancel overwrote newer preferences");
        actions.close_all();
        set_preferences(false, 100);

        page = actions.open_page(hub);
        slider = page->findChild<QSlider*>(hub ? "settingsHubScaleSlider" : "generalInterfaceScaleSlider");
        slider->setValue(150);
        slider->setSliderDown(true);
        slider->setSliderDown(false);
        confirmation = actions.confirmation();
        require(confirmation, "Stale-context confirmation missing");
        actions.invalidate();
        actions.choose(confirmation, true);
        require(preferences_are(false, 100) && !actions.host->property("previewScaleRestartRequested").toBool(),
                "Stale scale confirmation wrote or restarted");
        actions.close_all();
        std::cout << "[ok] actual scale surface " << (hub ? "hub" : "general")
                  << " confirmation/keyboard/default/custom/cancel/rollback/retry/context\n";
    }
}
} // namespace telegram_like::client::app_desktop
