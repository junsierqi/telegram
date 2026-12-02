#include "calls/push_to_talk.h"

#include <iostream>
#include <stdexcept>

namespace {
using telegram_like::client::calls::PushToTalkState;
using namespace std::chrono_literals;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main() {
    try {
        PushToTalkState talk;
        const auto start = PushToTalkState::Clock::time_point{};
        require(!talk.muted() && !talk.active(), "The initial state changed manual microphone intent");
        talk.set_muted(true);
        talk.set_pressed(true, start, 200ms);
        require(talk.muted(), "A disabled shortcut opened the microphone");
        talk.set_enabled(true);
        talk.set_pressed(true, start, 200ms);
        require(talk.muted(), "Enabling a held shortcut opened the microphone");
        talk.set_pressed(false, start, 200ms);
        talk.set_pressed(true, start, 200ms);
        require(!talk.muted() && talk.active(), "A fresh shortcut did not open a muted microphone");
        talk.set_pressed(false, start, 200ms);
        talk.advance(start + 199ms);
        require(talk.active(), "The microphone closed before its release delay");
        talk.advance(start + 200ms);
        require(talk.muted() && !talk.active(), "The release delay left the microphone open");
        talk.set_pressed(true, start + 300ms, 200ms);
        talk.set_pressed(false, start + 310ms, 200ms);
        talk.set_pressed(true, start + 400ms, 200ms);
        talk.advance(start + 1000ms);
        require(talk.active(), "A previous release timer interrupted a renewed press");
        talk.set_muted(false);
        talk.set_pressed(false, start + 1100ms, 200ms);
        talk.advance(start + 2000ms);
        require(!talk.muted() && !talk.active(), "Shortcut release overrode manual unmute");
        talk.set_muted(true);
        talk.set_pressed(true, start + 2100ms, 0ms);
        talk.set_muted(true);
        talk.set_pressed(true, start + 2200ms, 0ms);
        require(talk.muted(), "A held key overrode manual mute");
        talk.set_pressed(false, start + 2300ms, 0ms);
        talk.set_pressed(true, start + 2400ms, 0ms);
        require(talk.active(), "A fresh press could not resume after manual mute");
        talk.set_enabled(false);
        require(talk.muted(), "Disabling push to talk left its temporary microphone open");
        talk.set_enabled(true);
        talk.set_pressed(false, start + 2500ms, 0ms);
        talk.set_pressed(true, start + 2600ms, 0ms);
        talk.set_pressed(false, start + 2700ms, 0ms);
        require(talk.muted(), "Zero release delay did not close the microphone immediately");
        talk.set_pressed(true, start + 2800ms, -10ms);
        talk.set_pressed(false, start + 2900ms, -10ms);
        require(talk.muted(), "A negative delay was not clamped to immediate release");
        talk.set_pressed(true, start + 3000ms, 10s);
        talk.set_pressed(false, start + 3100ms, 10s);
        talk.advance(start + 5099ms);
        require(talk.active(), "The maximum release delay ended too early");
        talk.advance(start + 5100ms);
        require(talk.muted(), "An invalid delay exceeded the source's two-second maximum");
        talk.set_pressed(true, start + 6000ms, 200ms);
        talk.cancel();
        talk.set_pressed(true, start + 6100ms, 200ms);
        require(talk.muted(), "A held key resumed a canceled temporary microphone");
        std::cout << "[ok] push-to-talk press, release, delay, renewed press and manual mute intent\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
