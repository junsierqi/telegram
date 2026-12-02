#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace telegram_like::client::media {

inline constexpr int call_audio_sample_rate = 48000;
inline constexpr int call_audio_frame_samples = call_audio_sample_rate / 100;
inline constexpr int call_audio_frame_bytes = call_audio_frame_samples * 2;
inline constexpr int max_call_audio_streams = 15;

inline int read_pcm_sample(std::string_view frame, std::size_t offset) {
    const auto low = static_cast<unsigned char>(frame[offset]);
    const auto high = static_cast<unsigned char>(frame[offset + 1]);
    const auto value = static_cast<unsigned int>(low) | (static_cast<unsigned int>(high) << 8);
    return value >= 0x8000 ? static_cast<int>(value) - 0x10000 : static_cast<int>(value);
}

inline void write_pcm_sample(std::string& frame, std::size_t offset, int sample) {
    const auto value = static_cast<unsigned int>(std::clamp(sample, -32768, 32767)) & 0xffff;
    frame[offset] = static_cast<char>(value & 0xff);
    frame[offset + 1] = static_cast<char>((value >> 8) & 0xff);
}

// A nonretaining input meter may sample one or several interleaved capture frames.
inline std::optional<float> call_audio_level(std::string_view input) {
    if (input.size() % 2 != 0) {
        return std::nullopt;
    }
    int peak = 0;
    for (std::size_t offset = 0; offset < input.size(); offset += 2) {
        const int sample = read_pcm_sample(input, offset);
        peak = std::max(peak, sample < 0 ? -sample : sample);
    }
    return static_cast<float>(peak) / 32768.f;
}

// Fixed 10 ms, signed 16-bit little-endian frames. Each peer contributes at
// most once. Missing peers contribute silence; clipping never wraps sign.
inline std::optional<std::string> mix_call_audio(std::span<const std::string_view> frames) {
    if (frames.size() > max_call_audio_streams) {
        return std::nullopt;
    }
    for (const auto frame : frames) {
        if (frame.size() != call_audio_frame_bytes) {
            return std::nullopt;
        }
    }
    std::string output(call_audio_frame_bytes, '\0');
    for (int offset = 0; offset < call_audio_frame_bytes; offset += 2) {
        int mixed = 0;
        for (const auto frame : frames) {
            mixed += read_pcm_sample(frame, offset);
        }
        write_pcm_sample(output, offset, mixed);
    }
    return output;
}

inline std::optional<std::string> downmix_call_audio(std::string_view input, int channels) {
    if ((channels != 1 && channels != 2)
            || input.size() != static_cast<std::size_t>(call_audio_frame_bytes * channels)) {
        return std::nullopt;
    }
    if (channels == 1) {
        return std::string(input);
    }
    std::string output(call_audio_frame_bytes, '\0');
    for (int sample = 0; sample < call_audio_frame_samples; ++sample) {
        const int value = (read_pcm_sample(input, sample * 4) + read_pcm_sample(input, sample * 4 + 2)) / 2;
        write_pcm_sample(output, sample * 2, value);
    }
    return output;
}

} // namespace telegram_like::client::media
