#include "app_desktop/calls/conference_device_picker.h"

#include <QButtonGroup>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPointer>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {

class DevicePicker final : public QDialog {
public:
    DevicePicker(QWidget* parent, ConferenceDevicePickerOptions options)
        : QDialog(parent), options_(std::move(options)), devices_(options_.devices) {
        setObjectName("conferenceDevicePicker");
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(options_.title);
        resize(360, 300);
        setStyleSheet(
            "QDialog,QScrollArea,QWidget#conferenceDeviceList{background:#2c333d;color:white;}"
            "QLabel,QRadioButton{color:white;background:transparent;}"
            "QRadioButton{padding:9px 0;}QRadioButton:disabled{color:#91979e;}"
            "QPushButton{color:#4db8ff;background:transparent;border:0;padding:10px;}"
            "QRadioButton::indicator{width:18px;height:18px;border:2px solid #91979e;border-radius:10px;}"
            "QRadioButton::indicator:checked{border-color:#4db8ff;background:#4db8ff;}"
        );
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(24, 18, 24, 8);
        auto* title = new QLabel(options_.title, this);
        title->setTextFormat(Qt::PlainText);
        title->setStyleSheet("font-size:16px;font-weight:600;");
        layout->addWidget(title);
        auto* scroll = new QScrollArea(this);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto* list = new QWidget(scroll);
        list->setObjectName("conferenceDeviceList");
        rows_ = new QVBoxLayout(list);
        rows_->setContentsMargins(0, 8, 0, 0);
        rows_->setSpacing(0);
        scroll->setWidget(list);
        layout->addWidget(scroll, 1);
        error_ = new QLabel(this);
        error_->setObjectName("conferenceDeviceError");
        error_->setWordWrap(true);
        error_->setTextFormat(Qt::PlainText);
        error_->hide();
        layout->addWidget(error_);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, this);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        layout->addWidget(buttons);
        if (devices_) {
            connect(devices_, &NativeMediaDevices::devicesChanged, this, [this] { render(); });
            connect(devices_, &QObject::destroyed, this, &QDialog::reject);
        }
        auto* validity = new QTimer(this);
        validity->setInterval(200);
        connect(validity, &QTimer::timeout, this, [this] {
            if (!valid()) {
                reject();
            }
        });
        validity->start();
        render();
    }

private:
    bool valid() const {
        return devices_ && (!options_.account_valid || options_.account_valid());
    }

    void choose(const QByteArray& id) {
        if (!valid()) {
            reject();
            return;
        }
        QSettings settings;
        const bool existed = settings.contains(options_.preference_key);
        const auto previous = settings.value(options_.preference_key);
        settings.setValue(options_.preference_key, id);
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            if (existed) {
                settings.setValue(options_.preference_key, previous);
            } else {
                settings.remove(options_.preference_key);
            }
            settings.sync();
            error_->setText("Could not save the device selection. Please try again.");
            error_->show();
            return;
        }
        const QPointer guard(this);
        if (options_.changed) {
            options_.changed();
        }
        if (guard) {
            accept();
        }
    }

    void render() {
        if (!valid()) {
            reject();
            return;
        }
        delete group_.data();
        while (auto* item = rows_->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        group_ = new QButtonGroup(this);
        const QSettings settings;
        auto current = settings.value(options_.preference_key).toByteArray();
        if (current.isEmpty() && !options_.inherited_key.isEmpty()) {
            current = settings.value(options_.inherited_key).toByteArray();
        }
        const auto devices = devices_->devices(options_.kind);
        const bool available = std::any_of(devices.begin(), devices.end(), [&](const auto& device) {
            return device.id == current && !device.inactive;
        });
        const auto add = [&](const QString& name, const QByteArray& id, bool selected) {
            auto* button = new QRadioButton(QString(name).replace("&", "&&"), this);
            button->setAccessibleName(name);
            button->setObjectName("conferenceDeviceOption");
            button->setProperty("deviceId", id);
            group_->addButton(button);
            button->setChecked(selected);
            rows_->addWidget(button);
            connect(button, &QRadioButton::clicked, this, [this, id] { choose(id); });
        };
        add("Default", "default", !available);
        for (const auto& device : devices) {
            if (!device.inactive) {
                add(device.name, device.id, device.id == current);
            }
        }
        const auto unavailable = std::find_if(devices.begin(), devices.end(), [&](const auto& device) {
            return device.id == current && device.inactive;
        });
        if (!available && unavailable != devices.end()) {
            auto* label = new QLabel("Unavailable", this);
            label->setContentsMargins(0, 12, 0, 0);
            label->setStyleSheet("color:#91979e;");
            rows_->addWidget(label);
            auto* missing = new QRadioButton(QString(unavailable->name).replace("&", "&&"), this);
            missing->setAccessibleName(unavailable->name);
            missing->setObjectName("conferenceDeviceUnavailable");
            missing->setAutoExclusive(false);
            missing->setChecked(true);
            missing->setEnabled(false);
            rows_->addWidget(missing);
        }
        rows_->addStretch();
    }

    ConferenceDevicePickerOptions options_;
    QPointer<NativeMediaDevices> devices_;
    QPointer<QButtonGroup> group_;
    QVBoxLayout* rows_ = nullptr;
    QLabel* error_ = nullptr;
};

} // namespace

QDialog* create_conference_device_picker(QWidget* parent, ConferenceDevicePickerOptions options) {
    if (!options.devices || options.preference_key.isEmpty()
            || (options.account_valid && !options.account_valid())) {
        return nullptr;
    }
    return new DevicePicker(parent, std::move(options));
}

} // namespace telegram_like::client::app_desktop
