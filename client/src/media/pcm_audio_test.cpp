#include "media/pcm_audio.h"

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
namespace media = telegram_like::client::media;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::string constant_frame(int sample) {
    std::string result(media::call_audio_frame_bytes, '\0');
    // Construct independently of the mixer encoder to check byte order.
    for (int offset = 0; offset < media::call_audio_frame_bytes; offset += 2) {
        result[offset] = static_cast<char>(sample & 0xff);
        result[offset + 1] = static_cast<char>((static_cast<unsigned int>(sample) >> 8) & 0xff);
    }
    return result;
}
} // namespace

int main() {
    try {
        const auto positive = constant_frame(24000);
        const auto negative = constant_frame(-24000);
        std::vector<std::string_view> frames{positive, positive};
        require(media::mix_call_audio(frames) == constant_frame(32767), "Positive clipping wrapped");
        frames = {negative, negative};
        require(media::mix_call_audio(frames) == constant_frame(-32768), "Negative clipping wrapped");
        frames = {negative, positive};
        require(media::mix_call_audio(frames) == constant_frame(0), "Opposite phases did not cancel");
        frames = {positive};
        require(media::mix_call_audio(frames) == positive, "One speaker changed gain");
        frames.clear();
        require(media::mix_call_audio(frames) == constant_frame(0), "Missing peers did not produce silence");
        const auto tiny = std::string("\0\0", 2);
        frames = {tiny};
        require(!media::mix_call_audio(frames), "A truncated frame reached playback");
        frames.assign(media::max_call_audio_streams + 1, positive);
        require(!media::mix_call_audio(frames), "An oversized mixer input was accepted");
        std::string stereo;
        for (int sample = 0; sample < media::call_audio_frame_samples; ++sample) {
            stereo += std::string("\x00\x40\x00\xe0", 4); // +16384 and -8192.
        }
        require(media::downmix_call_audio(stereo, 2) == constant_frame(4096), "Stereo downmix changed sign or gain");
        require(media::downmix_call_audio(negative, 1) == negative, "Mono capture changed bytes");
        require(!media::downmix_call_audio(stereo, 3) && !media::downmix_call_audio(tiny, 1),
                "Invalid capture formats reached the network");
        std::cout << "[ok] portable call audio clipping, mixing, mono/stereo and format bounds\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
