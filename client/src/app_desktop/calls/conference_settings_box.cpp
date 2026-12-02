#include "app_desktop/calls/conference_settings_box.h"

#include "app_desktop/calls/conference_device_picker.h"
#include "app_desktop/platform/global_shortcut.h"

#include <QDialog>
#include <QApplication>
#include <QEvent>
#include <QCheckBox>
#include <QSignalBlocker>
#include <QSlider>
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
            painter.setBrush(static_cast<float>(index + 1) / lines <= level_ ? QColor("#4db8ff") : QColor("#39424f"));
            painter.drawRoundedRect(QRectF(index * (line_width + spacing), 0, line_width, height()), 1, 1);
        }
    }

private:
    QVariantAnimation* animation_ = nullptr;
    float level_ = 0.f;
    float target_ = 0.f;
};

class ConferenceToggle final : public QCheckBox {
public:
    ConferenceToggle(const QString& label, const QString& name, QWidget* parent) : QCheckBox(label, parent) {
        setObjectName(name);
        setAccessibleName(text());
        setFixedHeight(44);
        setCursor(Qt::PointingHandCursor);
        animation_ = new QVariantAnimation(this);
        animation_->setDuration(120);
        connect(animation_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
            progress_ = value.toReal();
            update();
        });
        connect(this, &QCheckBox::toggled, this, [this](bool checked) {
            animation_->stop();
            animation_->setStartValue(progress_);
            animation_->setEndValue(checked ? 1. : 0.);
            animation_->start();
        });
    }

    void restore_checked(bool checked) {
        const QSignalBlocker blocker(this);
        animation_->stop();
        setChecked(checked);
        progress_ = checked ? 1. : 0.;
        update();
    }

protected:
    bool hitButton(const QPoint& point) const override {
        return rect().contains(point);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::white);
        painter.drawText(QRect(24, 0, width() - 100, height()), Qt::AlignVCenter | Qt::AlignLeft, text());
        if (hasFocus()) {
            painter.setPen(QPen(QColor("#4db8ff"), 1, Qt::DotLine));
            painter.drawRect(rect().adjusted(20, 4, -20, -4));
        }
        painter.translate(width() - 58, (height() - 20) / 2);
        if (layoutDirection() == Qt::RightToLeft) {
            painter.translate(34, 0);
            painter.scale(-1, 1);
        }
        const QColor off("#91979e");
        const QColor on("#4db8ff");
        const auto mix = [&](int a, int b) {
            return qRound(a + (b - a) * progress_);
        };
        const QColor color(mix(off.red(), on.red()), mix(off.green(), on.green()), mix(off.blue(), on.blue()));
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawRoundedRect(QRectF(3, 3, 28, 14), 7, 7);
        painter.setPen(QPen(color, 2));
        painter.setBrush(QColor("#2c333d"));
        painter.drawEllipse(QRectF(2 + qRound(14 * progress_), 2, 16, 16));
    }

private:
    QVariantAnimation* animation_ = nullptr;
    qreal progress_ = 0.;
};

class SettingsBox final : public QDialog {
public:
    SettingsBox(QWidget* parent, ConferenceSettingsOptions options)
        : QDialog(parent), options_(std::move(options)), devices_(options_.devices), shortcuts_(options_.shortcuts) {
        setObjectName("conferenceSettingsBox");
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle("Settings");
        resize(360, 304);
        setStyleSheet("QDialog{background:#2c333d;color:white;}QLabel{color:white;background:transparent;}"
                      "QPushButton{background:transparent;color:#4db8ff;border:0;padding:10px;}"
                      "QPushButton[deviceRow=true]{padding:10px 24px 8px 24px;text-align:left;}"
                      "QPushButton[deviceRow=true]:hover{background:#3a424d;}");
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 18, 0, 8);
        layout->setSpacing(0);
        auto* title = new QLabel("Settings", this);
        title->setContentsMargins(24, 0, 24, 16);
        title->setStyleSheet("font-size:16px;font-weight:600;");
        layout->addWidget(title);
        const auto row = [&](const QString& label, const QString& name, NativeMediaDeviceKind kind, const QString& key,
                             const QString& inherited) {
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
        speakers_ = row("Speakers", "conferenceSpeakers", NativeMediaDeviceKind::Playback, "media/call_playback_device",
                        "media/playback_device");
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
        noise_ = new ConferenceToggle("Enable Noise Suppression", "conferenceNoiseSuppression", this);
        noise_->setChecked(QSettings().value("media/group_call_noise_suppression", false).toBool());
        layout->addWidget(noise_);
        connect(noise_, &QCheckBox::clicked, this, [this](bool enabled) {
            save_noise_suppression(enabled);
        });
        error_ = new QLabel(this);
        error_->setObjectName("conferenceSettingsError");
        error_->setTextFormat(Qt::PlainText);
        error_->setWordWrap(true);
        error_->setContentsMargins(24, 6, 24, 6);
        error_->hide();
        layout->addWidget(error_);
        add_push_to_talk(layout);
        layout->addStretch();
        auto* buttons = new QDialogButtonBox(this);
        buttons->setContentsMargins(12, 0, 12, 0);
        buttons->addButton("Done", QDialogButtonBox::AcceptRole);
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        layout->addWidget(buttons);
        if (devices_) {
            connect(devices_, &NativeMediaDevices::devicesChanged, this, [this] {
                refresh();
            });
            connect(devices_, &QObject::destroyed, this, &QDialog::reject);
        }
        auto* timer = new QTimer(this);
        timer->setInterval(200);
        connect(timer, &QTimer::timeout, this, [this] {
            refresh();
        });
        timer->start();
        refresh();
    }

    ~SettingsBox() override {
        if (qApp) {
            qApp->removeEventFilter(this);
        }
        if (shortcuts_) {
            shortcuts_->cancel_recording();
        }
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (shortcuts_ && shortcuts_->recording() && isVisible() &&
            (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease ||
             event->type() == QEvent::ShortcutOverride)) {
            event->accept();
            return true;
        }
        return QDialog::eventFilter(watched, event);
    }

private:
    bool valid() const {
        return devices_ && (!options_.account_valid || options_.account_valid());
    }

    bool save_shortcut_preference(const QString& key, const QVariant& value) {
        if (!valid()) {
            reject();
            return false;
        }
        QSettings settings;
        const auto previous = settings.value(key);
        settings.setValue(key, value);
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            if (previous.isValid()) {
                settings.setValue(key, previous);
            } else {
                settings.remove(key);
            }
            error_->setText("Could not save your shortcut settings. Please try again.");
            error_->show();
            return false;
        }
        const QPointer guard(this);
        const auto apply = options_.apply_preferences;
        const auto error = apply ? apply() : QString();
        if (guard) {
            error_->setText(error);
            error_->setVisible(!error.isEmpty());
        }
        return true;
    }

    void add_push_to_talk(QVBoxLayout* layout) {
        const auto shortcuts = shortcuts_;
        if (!shortcuts || !shortcuts->available()) {
            return;
        }
        qApp->installEventFilter(this);
        auto* enabled = new ConferenceToggle("Push-to-Talk Shortcut", "conferencePushToTalk", this);
        enabled->setChecked(QSettings().value("media/group_call_push_to_talk", false).toBool());
        layout->addWidget(enabled);
        auto* controls = new QWidget(this);
        controls->setObjectName("conferencePushToTalkControls");
        auto* content = new QVBoxLayout(controls);
        content->setContentsMargins(0, 0, 0, 10);
        content->setSpacing(8);
        auto* record = new QPushButton(controls);
        record->setObjectName("conferenceRecordShortcut");
        record->setProperty("deviceRow", true);
        record->setFixedHeight(44);
        auto* row = new QHBoxLayout(record);
        row->setContentsMargins(24, 10, 24, 8);
        auto* caption = new QLabel("Edit Keyboard Shortcut", record);
        caption->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(caption);
        row->addStretch();
        const auto set_record_text = [record, caption](const QString& text) {
            caption->setText(text);
            record->setAccessibleName(text);
        };
        set_record_text("Edit Keyboard Shortcut");
        content->addWidget(record);
        auto* value = new QLabel(shortcuts->shortcut_text(), record);
        value->setObjectName("conferenceShortcutValue");
        value->setTextFormat(Qt::PlainText);
        value->setStyleSheet("color:#4db8ff;");
        value->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(value);
        auto* delay = new QLabel(controls);
        delay->setContentsMargins(24, 0, 24, 0);
        delay->setObjectName("conferenceShortcutDelayLabel");
        content->addWidget(delay);
        auto* slider = new QSlider(Qt::Horizontal, controls);
        slider->setObjectName("conferenceShortcutDelay");
        slider->setRange(0, 200);
        slider->setValue(
            std::clamp(QSettings().value("media/group_call_push_to_talk_delay_ms", 0).toInt() / 10, 0, 200));
        slider->setAccessibleName("Microphone release delay");
        const auto update_delay = [delay](int index) {
            const int milliseconds = index * 10;
            delay->setText(milliseconds < 1000 ? QString("Release delay: %1 ms").arg(milliseconds)
                                               : QString("Release delay: %1 s").arg(milliseconds / 1000., 0, 'f', 2));
        };
        update_delay(slider->value());
        auto* slider_wrap = new QWidget(controls);
        auto* slider_layout = new QHBoxLayout(slider_wrap);
        slider_layout->setContentsMargins(24, 0, 24, 0);
        slider_layout->addWidget(slider);
        content->addWidget(slider_wrap);
        layout->addWidget(controls);
        const auto show_controls = [this, controls, layout](bool show) {
            controls->setVisible(show);
            layout->invalidate();
            layout->activate();
            resize(360, std::max(304, layout->sizeHint().height()));
        };
        show_controls(enabled->isChecked());
        connect(enabled, &QCheckBox::clicked, this, [this, enabled, shortcuts, show_controls](bool checked) {
            const QPointer guard(this);
            if (shortcuts && !checked) {
                shortcuts->cancel_recording();
            }
            const bool saved = save_shortcut_preference("media/group_call_push_to_talk", checked);
            if (!guard) {
                return;
            }
            if (!saved) {
                enabled->restore_checked(!checked);
            }
            show_controls(enabled->isChecked());
        });
        connect(slider, &QSlider::valueChanged, this, [this, slider, update_delay](int index) {
            const QPointer guard(this);
            const int previous = QSettings().value("media/group_call_push_to_talk_delay_ms", 0).toInt() / 10;
            const bool saved = save_shortcut_preference("media/group_call_push_to_talk_delay_ms", index * 10);
            if (!guard) {
                return;
            }
            if (!saved) {
                const QSignalBlocker blocker(slider);
                slider->setValue(std::clamp(previous, 0, 200));
            }
            update_delay(slider->value());
        });
        connect(record, &QPushButton::clicked, this, [this, shortcuts, set_record_text, value] {
            if (!valid() || !shortcuts) {
                reject();
                return;
            }
            if (shortcuts->recording()) {
                shortcuts->cancel_recording();
                set_record_text("Edit Keyboard Shortcut");
                value->setText(shortcuts->shortcut_text());
                return;
            }
            if (!shortcuts->begin_recording()) {
                error_->setText("Global shortcuts are unavailable. Please try again.");
                error_->show();
                return;
            }
            set_record_text("Stop Recording");
        });
        const QPointer guard(this);
        shortcuts->recording_progress = [guard, value](const QString& text) {
            if (guard) {
                value->setText(text);
            }
        };
        shortcuts->recording_finished = [guard, shortcuts, set_record_text, value](const QByteArray& serialized) {
            if (!guard || !shortcuts) {
                return;
            }
            const bool saved = guard->save_shortcut_preference("media/group_call_push_to_talk_shortcut", serialized);
            if (!guard || !shortcuts) {
                return;
            }
            if (saved && !shortcuts->set_shortcut(serialized)) {
                guard->error_->setText("Could not apply the recorded shortcut. Please try again.");
                guard->error_->show();
            }
            if (guard && shortcuts) {
                set_record_text("Edit Keyboard Shortcut");
                value->setText(shortcuts->shortcut_text());
            }
        };
        connect(this, &QDialog::finished, this, [shortcuts] {
            if (shortcuts) {
                shortcuts->cancel_recording();
            }
        });
    }

    void save_noise_suppression(bool enabled) {
        if (!valid()) {
            reject();
            return;
        }
        constexpr auto key = "media/group_call_noise_suppression";
        QSettings settings;
        const auto previous = settings.value(key);
        settings.setValue(key, enabled);
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            if (previous.isValid()) {
                settings.setValue(key, previous);
            } else {
                settings.remove(key);
            }
            noise_->restore_checked(previous.isValid() ? previous.toBool() : false);
            error_->setText("Could not save noise suppression. Please try again.");
            error_->show();
            return;
        }
        const auto apply = options_.apply_preferences;
        const QPointer guard(this);
        const auto error = apply ? apply() : QString();
        if (guard) {
            error_->setText(error);
            error_->setVisible(!error.isEmpty());
        }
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
        speakers_->setText(
            device_name(NativeMediaDeviceKind::Playback, "media/call_playback_device", "media/playback_device"));
        microphone_->setText(
            device_name(NativeMediaDeviceKind::Capture, "media/call_capture_device", "media/capture_device"));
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
    QPointer<NativeGlobalShortcut> shortcuts_;
    QPointer<QDialog> picker_;
    QLabel* speakers_ = nullptr;
    QLabel* microphone_ = nullptr;
    QLabel* error_ = nullptr;
    MicrophoneLevelMeter* meter_ = nullptr;
    ConferenceToggle* noise_ = nullptr;
};

} // namespace

QDialog* create_conference_settings_box(QWidget* parent, ConferenceSettingsOptions options) {
    if (!options.devices || (options.account_valid && !options.account_valid())) {
        return nullptr;
    }
    return new SettingsBox(parent, std::move(options));
}

} // namespace telegram_like::client::app_desktop
