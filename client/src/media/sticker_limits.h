#pragma once

namespace telegram_like::client::media {
// Source storage/file_download.h and data/data_types.cpp. These are resource
// bounds; provider validation and sticker document attributes are separate.
inline constexpr long long maximum_sticker_bytes = 2LL * 1024 * 1024;
inline constexpr long long maximum_sticker_pixels = 2560LL * 2560;
[[nodiscard]] constexpr bool valid_sticker_dimensions(int width, int height) {
    return width > 0 && height > 0 &&
           static_cast<long long>(width) * height <= maximum_sticker_pixels;
}
} // namespace telegram_like::client::media
