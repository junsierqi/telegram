#include "media/noise_suppressor.h"
#include "media/pcm_audio.h"

#include <cstdint>
#include <iostream>

using namespace telegram_like::client::media;

int main() {
    NoiseSuppressor processor;
    std::string input(call_audio_frame_bytes, '\0');
    std::uint32_t random = 42;
    const auto noise = [&] {
        for (int index = 0; index < call_audio_frame_samples; ++index) {
            random = random * 1664525u + 1013904223u;
            write_pcm_sample(input, index * 2, static_cast<int>((random >> 16) % 2001) - 1000);
        }
    };
    noise();
    if (processor.enabled() || processor.process(input) != input || processor.process("bad")) {
        return 1;
    }
    if (!processor.set_enabled(true) || !processor.enabled()) {
        return 2;
    }
    double input_energy = 0;
    double output_energy = 0;
    for (int frame = 0; frame < 500; ++frame) {
        noise();
        const auto output = processor.process(input);
        if (!output || output->size() != input.size()) {
            return 3;
        }
        if (frame >= 300) {
            for (int index = 0; index < call_audio_frame_samples; ++index) {
                const double before = read_pcm_sample(input, index * 2);
                const double after = read_pcm_sample(*output, index * 2);
                input_energy += before * before;
                output_energy += after * after;
            }
        }
    }
    std::cout << "Stationary noise energy ratio: " << output_energy / input_energy << '\n';
    if (output_energy >= input_energy * 0.25) {
        return 4;
    }
    if (!processor.set_enabled(false) || processor.enabled() || processor.process(input) != input) {
        return 5;
    }
    if (!processor.set_enabled(true)) {
        return 6;
    }
    const std::string silence(call_audio_frame_bytes, '\0');
    for (int frame = 0; frame < 20; ++frame) {
        if (processor.process(silence) != silence) {
            return 7;
        }
    }
    return 0;
}
