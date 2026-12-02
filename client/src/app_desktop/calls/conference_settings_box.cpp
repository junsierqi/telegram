#include "app_desktop/calls/conference_settings_box.h"

#include "app_desktop/calls/conference_device_picker.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPainter>
#include <QVariantAnimation>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {

class MicrophoneLevelMeter final : public QWidget {
public:
    explicit MicrophoneLevelMeter(QWidget* parent) : QWidget(parent) {
        setObjectName("conferenceMicrophoneLevel");
        setAccessibleName("Microphone input level");
        setFixedHeight(18);
        animation_ = new QVariantAnimation(this);
        animation_->setDuration(200);
        connect(animation_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
            level_ = value.toFloat();
            update();
        });
    }

    void set_level(float value) {
        value = std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : 0.f;
        animation_->stop();
        animation_->setStartValue(target_);
        animation_->setEndValue(value);
        target_ = value;
        animation_->start();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        constexpr int lines = 44;
        constexpr int line_width = 3;
        const int spacing = std::clamp((width() - lines * line_width) / (lines - 1), 0, 5);
        for (int index = 0; index < lines; ++index) {
            painter.setBrush(static_cast<float>(index + 1) / lines <= level_
                ? QColor("#4db8ff") : QColor("#39424f"));
            painter.drawRoundedRect(QRectF(index * (line_width + spacing), 0, line_width, height()), 1, 1);
        }
    }

private:
    QVariantAnimation* animation_ = nullptr;
    float level_ = 0.f;
    float target_ = 0.f;
};

class SettingsBox final : public QDialog {
public:
    SettingsBox(QWidget* parent, ConferenceSettingsOptions options)
        : QDialog(parent), options_(std::move(options)), devices_(options_.devices) {
        setObjectName("conferenceSettingsBox");
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle("Settings");
        resize(360, 260);
        setStyleSheet(
            "QDialog{background:#2c333d;color:white;}QLabel{color:white;background:transparent;}"
            "QPushButton{background:transparent;color:#4db8ff;border:0;padding:10px;}"
            "QPushButton[deviceRow=true]{padding:10px 24px 8px 24px;text-align:left;}"
            "QPushButton[deviceRow=true]:hover{background:#3a424d;}"
        );
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 18, 0, 8);
        layout->setSpacing(0);
        auto* title = new QLabel("Settings", this);
        title->setContentsMargins(24, 0, 24, 16);
        title->setStyleSheet("font-size:16px;font-weight:600;");
        layout->addWidget(title);
        const auto row = [&](const QString& label, const QString& name, NativeMediaDeviceKind kind,
                             const QString& key, const QString& inherited) {
            auto* button = new QPushButton(this);
            button->setObjectName(name);
            button->setAccessibleName(label);
            button->setProperty("deviceRow", true);
            button->setFixedHeight(44);
            auto* content = new QHBoxLayout(button);
            content->setContentsMargins(24, 10, 24, 8);
            auto* caption = new QLabel(label, button);
            caption->setAttribute(Qt::WA_TransparentForMouseEvents);
            content->addWidget(caption);
            content->addStretch();
            auto* value = new QLabel(button);
            value->setObjectName(name + "Value");
            value->setStyleSheet("color:#4db8ff;");
            value->setAttribute(Qt::WA_TransparentForMouseEvents);
            value->setTextFormat(Qt::PlainText);
            content->addWidget(value);
            layout->addWidget(button);
            connect(button, &QPushButton::clicked, this, [this, kind, key, inherited] {
                open_picker(kind, key, inherited);
            });
            return value;
        };
        speakers_ = row("Speakers", "conferenceSpeakers", NativeMediaDeviceKind::Playback,
                        "media/call_playback_device", "media/playback_device");
        microphone_ = row("Microphone", "conferenceMicrophone", NativeMediaDeviceKind::Capture,
                          "media/call_capture_device", "media/capture_device");
        auto* level_wrap = new QWidget(this);
        auto* level_layout = new QHBoxLayout(level_wrap);
        level_layout->setContentsMargins(22, 10, 20, 10);
        meter_ = new MicrophoneLevelMeter(level_wrap);
        level_layout->addWidget(meter_);
        layout->addWidget(level_wrap);
        auto* level_timer = new QTimer(this);
        level_timer->setInterval(100);
        connect(level_timer, &QTimer::timeout, this, [this] {
            if (!valid()) {
                reject();
                return;
            }
            const auto read = options_.input_level;
            const QPointer guard(this);
            const float level = read ? read() : 0.f;
            if (guard) {
                meter_->set_level(level);
            }
        });
        level_timer->start();
        error_ = new QLabel(this);
        error_->setObjectName("conferenceSettingsError");
        error_->setTextFormat(Qt::PlainText);
        error_->setWordWrap(true);
        error_->setContentsMargins(24, 6, 24, 6);
        error_->hide();
        layout->addWidget(error_);
        layout->addStretch();
        auto* buttons = new QDialogButtonBox(this);
        buttons->setContentsMargins(12, 0, 12, 0);
        buttons->addButton("Done", QDialogButtonBox::AcceptRole);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        layout->addWidget(buttons);
        if (devices_) {
            connect(devices_, &NativeMediaDevices::devicesChanged, this, [this] { refresh(); });
            connect(devices_, &QObject::destroyed, this, &QDialog::reject);
        }
        auto* timer = new QTimer(this);
        timer->setInterval(200);
        connect(timer, &QTimer::timeout, this, [this] { refresh(); });
        timer->start();
        refresh();
    }

private:
    bool valid() const {
        return devices_ && (!options_.account_valid || options_.account_valid());
    }

    QString device_name(NativeMediaDeviceKind kind, const QString& key, const QString& inherited) const {
        const QSettings settings;
        auto id = settings.value(key).toByteArray();
        if (id.isEmpty()) {
            id = settings.value(inherited).toByteArray();
        }
        for (const auto& device : devices_->devices(kind)) {
            if (!device.inactive && device.id == id) {
                return device.name;
            }
        }
        return "Default";
    }

    void refresh() {
        if (!valid()) {
            reject();
            return;
        }
        speakers_->setText(device_name(NativeMediaDeviceKind::Playback,
            "media/call_playback_device", "media/playback_device"));
        microphone_->setText(device_name(NativeMediaDeviceKind::Capture,
            "media/call_capture_device", "media/capture_device"));
    }

    void open_picker(NativeMediaDeviceKind kind, const QString& key, const QString& inherited) {
        if (!valid()) {
            reject();
            return;
        }
        if (picker_) {
            picker_->raise();
            picker_->activateWindow();
            return;
        }
        ConferenceDevicePickerOptions options;
        options.devices = devices_;
        options.kind = kind;
        options.title = kind == NativeMediaDeviceKind::Playback ? "Output device" : "Input device";
        options.preference_key = key;
        options.inherited_key = inherited;
        options.account_valid = options_.account_valid;
        const QPointer guard(this);
        options.changed = [guard] {
            if (guard && guard->valid()) {
                guard->refresh();
                const auto apply = guard->options_.apply_preferences;
                if (apply) {
                    const auto error = apply();
                    if (guard) {
                        guard->error_->setText(error);
                        guard->error_->setVisible(!error.isEmpty());
                    }
                }
            }
        };
        picker_ = create_conference_device_picker(this, std::move(options));
        if (picker_) {
            picker_->setWindowModality(Qt::WindowModal);
            picker_->open();
        }
    }

    ConferenceSettingsOptions options_;
    QPointer<NativeMediaDevices> devices_;
    QPointer<QDialog> picker_;
    QLabel* speakers_ = nullptr;
    QLabel* microphone_ = nullptr;
    QLabel* error_ = nullptr;
    MicrophoneLevelMeter* meter_ = nullptr;
};

} // namespace

QDialog* create_conference_settings_box(QWidget* parent, ConferenceSettingsOptions options) {
    if (!options.devices || (options.account_valid && !options.account_valid())) {
        return nullptr;
    }
    return new SettingsBox(parent, std::move(options));
}

} // namespace telegram_like::client::app_desktop
