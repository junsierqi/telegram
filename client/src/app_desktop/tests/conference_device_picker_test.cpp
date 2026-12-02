#include "app_desktop/calls/conference_device_picker.h"
#include "app_desktop/calls/conference_settings_box.h"

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QElapsedTimer>
#include <QThread>
#include <QFontDatabase>
#include <QFont>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>

namespace {
namespace desktop = telegram_like::client::app_desktop;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

QRadioButton* option(QDialog* dialog, const QByteArray& id) {
    for (auto* button : dialog->findChildren<QRadioButton*>("conferenceDeviceOption")) {
        if (button->property("deviceId").toByteArray() == id) {
            return button;
        }
    }
    throw std::runtime_error("The requested device option is missing");
}

template <typename Condition>
void wait_until(Condition ready, const char* message) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 2000) {
        QCoreApplication::processEvents();
        QThread::msleep(2);
    }
    require(ready(), message);
}

bool active_input_bar(QWidget* meter) {
    const auto image = meter->grab().toImage();
    const auto ratio = meter->devicePixelRatioF();
    const auto color = image.pixelColor(qRound(ratio), qRound(9 * ratio));
    return color.blue() > 220 && color.green() > 120 && color.red() < 130;
}

void discard_closed() {
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QTemporaryDir directory;
    if (!directory.isValid()) {
        return 1;
    }
    QCoreApplication::setOrganizationName("ConferenceDevicePickerFixture");
    QCoreApplication::setApplicationName("ConferenceDevicePickerFixture");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    try {
        require(QFontDatabase::addApplicationFont(
                    "client/src/app_desktop/assets/native/fonts/OpenSans-Regular.ttf") >= 0,
                "The pinned settings font could not load");
        app.setFont(QFont("Open Sans", 10));
        QSettings settings;
        settings.setValue("media/capture_device", QByteArray("preview-microphone"));
        desktop::NativeMediaDevices devices(true);
        using Kind = desktop::NativeMediaDeviceKind;
        bool valid = true;
        int changes = 0;
        desktop::ConferenceDevicePickerOptions options;
        options.devices = &devices;
        options.kind = Kind::Capture;
        options.title = "Input device";
        options.preference_key = "media/call_capture_device";
        options.inherited_key = "media/capture_device";
        options.account_valid = [&] { return valid; };
        options.changed = [&] { ++changes; };
        auto create = [&] {
            const QPointer dialog(desktop::create_conference_device_picker(nullptr, options));
            require(dialog, "The device picker could not create");
            dialog->show();
            QCoreApplication::processEvents();
            return dialog;
        };
        auto dialog = create();
        require(option(dialog, "preview-microphone")->isChecked(), "An empty call override did not inherit capture");
        option(dialog, "preview-usb-microphone")->click();
        require(changes == 1 && settings.value(options.preference_key).toByteArray() == "preview-usb-microphone"
                    && settings.value(options.inherited_key).toByteArray() == "preview-microphone",
                "Choosing a call microphone changed the inherited device or failed to persist");
        discard_closed();
        require(!dialog, "A chosen device did not close its picker");

        dialog = create();
        const auto original = devices.devices(Kind::Capture);
        devices.setPreviewDevices(Kind::Capture, {{"preview-microphone", "Built-in Microphone"}});
        auto* unavailable = dialog->findChild<QRadioButton*>("conferenceDeviceUnavailable");
        require(unavailable && !unavailable->isEnabled() && unavailable->text() == "USB Microphone"
                    && option(dialog, "default")->isChecked(),
                "A disconnected selection was lost or became an enabled stale option");
        devices.setPreviewDevices(Kind::Capture, original);
        require(!dialog->findChild<QRadioButton*>("conferenceDeviceUnavailable")
                    && option(dialog, "preview-usb-microphone")->isChecked(),
                "Reconnecting a selected microphone did not restore its active radio");
        QCoreApplication::processEvents();
        for (auto* button : dialog->findChildren<QRadioButton*>("conferenceDeviceOption")) {
            require(button->isVisible() && dialog->rect().contains(button->mapTo(dialog, button->rect().center())),
                    "A live device option was not laid out inside its picker");
        }
        const auto evidence = qEnvironmentVariable("TELEGRAM_CONFERENCE_DEVICE_EVIDENCE");
        if (!evidence.isEmpty()) {
            require(dialog->grab().save(evidence), "The device picker evidence did not render");
        }
        option(dialog, "default")->click();
        require(changes == 2 && settings.value(options.preference_key).toByteArray() == "default",
                "Explicit Default was confused with inherited capture");
        discard_closed();

        dialog = create();
        valid = false;
        option(dialog, "preview-microphone")->click();
        require(changes == 2 && settings.value(options.preference_key).toByteArray() == "default",
                "An expired account view saved a device selection");
        discard_closed();
        require(!dialog, "An expired account view did not close");
        valid = true;
        dialog = create();
        dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
        require(changes == 2 && settings.value(options.preference_key).toByteArray() == "default",
                "Closing an unchanged picker saved or applied another selection");
        discard_closed();
        desktop::ConferenceSettingsOptions settings_options;
        settings_options.devices = &devices;
        settings_options.account_valid = [&] { return valid; };
        bool fail_activation = false;
        float input_level = .75f;
        settings_options.input_level = [&] { return input_level; };
        settings_options.apply_preferences = [&] {
            ++changes;
            return fail_activation ? QStringLiteral("Could not activate the selected audio device.") : QString();
        };
        const QPointer settings_box(desktop::create_conference_settings_box(nullptr, settings_options));
        require(settings_box, "The actual conference Settings box did not create");
        settings_box->show();
        QCoreApplication::processEvents();
        auto* level_meter = settings_box->findChild<QWidget*>("conferenceMicrophoneLevel");
        require(level_meter && level_meter->height() == 18, "The conference input meter is missing");
        wait_until([&] { return active_input_bar(level_meter); }, "Real input values did not paint active meter bars");
        input_level = 0.f;
        wait_until([&] { return !active_input_bar(level_meter); }, "The microphone meter retained an old input level");
        auto* microphone = settings_box->findChild<QPushButton*>("conferenceMicrophone");
        require(microphone, "The conference Settings box has no microphone entry");
        microphone->click();
        auto* nested = settings_box->findChild<QDialog*>("conferenceDevicePicker");
        require(nested, "The microphone entry did not open its real picker");
        option(nested, "preview-usb-microphone")->click();
        discard_closed();
        require(changes == 3 && settings_box->isVisible()
                    && settings_box->findChild<QLabel*>("conferenceMicrophoneValue")->text() == "USB Microphone",
                "The Settings box did not retain its page, refresh its value and apply the selected device");
        QCoreApplication::processEvents();
        auto* value = settings_box->findChild<QLabel*>("conferenceMicrophoneValue");
        require(value->isVisible() && value->fontMetrics().horizontalAdvance(value->text()) <= value->width(),
                "The selected microphone name was clipped after layout");
        const auto settings_evidence = qEnvironmentVariable("TELEGRAM_CONFERENCE_SETTINGS_EVIDENCE");
        if (!settings_evidence.isEmpty()) {
            require(settings_box->grab().save(settings_evidence), "The conference Settings page did not render");
        }
        fail_activation = true;
        microphone->click();
        nested = settings_box->findChild<QDialog*>("conferenceDevicePicker");
        require(nested, "The microphone picker could not reopen for an activation failure");
        option(nested, "default")->click();
        QCoreApplication::processEvents();
        auto* activation_error = settings_box->findChild<QLabel*>("conferenceSettingsError");
        require(changes == 4 && settings.value(options.preference_key).toByteArray() == "default"
                    && activation_error && activation_error->isVisible()
                    && activation_error->text().contains("Could not activate"),
                "A saved preference concealed its failed device activation");
        discard_closed();
        valid = false;
        microphone->click();
        discard_closed();
        require(!settings_box && changes == 4, "An expired conference Settings page remained actionable");
        std::cout << "[ok] call device inheritance, persistence, hotplug, stale-account rejection and unchanged close\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
