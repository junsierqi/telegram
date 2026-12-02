#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace telegram_like::client::media {

// Local microphone processing only. Wire frames and remote playback bypass this processor.
class NoiseSuppressor final {
public:
    NoiseSuppressor();
    ~NoiseSuppressor();
    NoiseSuppressor(const NoiseSuppressor&) = delete;
    NoiseSuppressor& operator=(const NoiseSuppressor&) = delete;

    // A fresh instance starts disabled. Changing mode discards the learned noise profile.
    bool set_enabled(bool enabled);
    bool enabled() const;
    std::optional<std::string> process(std::string_view mono_pcm);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace telegram_like::client::media
