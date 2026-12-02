#pragma once

#include <algorithm>
#include <chrono>
#include <optional>

namespace telegram_like::client::calls {

// The frontend supplies key transitions and a monotonic clock. No platform hooks,
// device capture, service permissions or persistence belong to this state machine.
// Own the state on one frontend control thread.
class PushToTalkState final {
public:
    using Clock = std::chrono::steady_clock;

    void set_enabled(bool enabled) {
        if (enabled_ != enabled) {
            enabled_ = enabled;
            cancel();
        }
    }

    void set_muted(bool muted) {
        manually_muted_ = muted;
        cancel();
    }

    void set_pressed(bool pressed, Clock::time_point now, std::chrono::milliseconds release_delay) {
        advance(now);
        if (pressed_ == pressed) {
            return;
        }
        pressed_ = pressed;
        if (!enabled_ || !manually_muted_) {
            cancel();
            return;
        }
        if (pressed) {
            active_ = true;
            release_at_.reset();
        } else if (active_) {
            const auto delay = std::clamp(release_delay, std::chrono::milliseconds(0), std::chrono::milliseconds(2000));
            if (delay.count() == 0) {
                cancel();
            } else {
                release_at_ = now + delay;
            }
        }
    }

    void advance(Clock::time_point now) {
        if (release_at_ && now >= *release_at_) {
            cancel();
        }
    }

    void cancel() {
        active_ = false;
        release_at_.reset();
    }

    bool muted() const {
        return manually_muted_ && !active_;
    }

    bool active() const {
        return active_;
    }

private:
    bool enabled_ = false;
    bool manually_muted_ = false;
    bool pressed_ = false;
    bool active_ = false;
    std::optional<Clock::time_point> release_at_;
};

} // namespace telegram_like::client::calls
