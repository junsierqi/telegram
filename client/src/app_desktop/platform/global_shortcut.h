#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>
#include <memory>

namespace telegram_like::client::app_desktop {

// Desktop-local native key combinations. The shared call state machine does not
// depend on this Qt/platform adapter. Preview events never reach OS input APIs.
class NativeGlobalShortcut final : public QObject {
public:
    explicit NativeGlobalShortcut(bool synthetic = false, QObject* parent = nullptr);
    ~NativeGlobalShortcut() override;

    bool available() const;
    bool set_enabled(bool enabled);
    bool set_shortcut(const QByteArray& serialized);
    QByteArray shortcut() const;
    QString shortcut_text() const;
    bool begin_recording();
    void cancel_recording();
    bool recording() const;
    // Release-only fallback for a missing native key-up; never synthesizes a press.
    void poll_release();
    bool feed_preview_key(std::uint32_t key, bool down, bool queued = false);

    std::function<void(bool)> pressed_changed;
    std::function<void(bool)> recording_changed;
    std::function<void(QString)> recording_progress;
    std::function<void(QByteArray)> recording_finished;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace telegram_like::client::app_desktop
