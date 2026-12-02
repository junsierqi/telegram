#include "media/noise_suppressor.h"

#include "media/pcm_audio.h"

#include <speex/speex_preprocess.h>

#include <array>

namespace telegram_like::client::media {

struct NoiseSuppressor::State {
    SpeexPreprocessState* processor = nullptr;

    ~State() {
        if (processor) {
            speex_preprocess_state_destroy(processor);
        }
    }
};

NoiseSuppressor::NoiseSuppressor() = default;
NoiseSuppressor::~NoiseSuppressor() = default;

bool NoiseSuppressor::set_enabled(bool enabled) {
    if (enabled == this->enabled()) {
        return true;
    }
    if (!enabled) {
        state_.reset();
        return true;
    }
    auto next = std::make_unique<State>();
    next->processor = speex_preprocess_state_init(call_audio_frame_samples, call_audio_sample_rate);
    if (!next->processor) {
        return false;
    }
    int on = 1;
    int off = 0;
    int suppression_db = -20;
    if (speex_preprocess_ctl(next->processor, SPEEX_PREPROCESS_SET_DENOISE, &on) != 0 ||
        speex_preprocess_ctl(next->processor, SPEEX_PREPROCESS_SET_NOISE_SUPPRESS, &suppression_db) != 0 ||
        speex_preprocess_ctl(next->processor, SPEEX_PREPROCESS_SET_AGC, &off) != 0) {
        return false;
    }
    state_ = std::move(next);
    return true;
}

bool NoiseSuppressor::enabled() const {
    return state_ && state_->processor;
}

std::optional<std::string> NoiseSuppressor::process(std::string_view mono_pcm) {
    if (mono_pcm.size() != call_audio_frame_bytes) {
        return std::nullopt;
    }
    if (!enabled()) {
        return std::string(mono_pcm);
    }
    std::array<spx_int16_t, call_audio_frame_samples> samples{};
    for (std::size_t index = 0; index < samples.size(); ++index) {
        samples[index] = static_cast<spx_int16_t>(read_pcm_sample(mono_pcm, index * 2));
    }
    speex_preprocess_run(state_->processor, samples.data());
    std::string output(call_audio_frame_bytes, '\0');
    for (std::size_t index = 0; index < samples.size(); ++index) {
        write_pcm_sample(output, index * 2, samples[index]);
    }
    return output;
}

} // namespace telegram_like::client::media
