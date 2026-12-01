#include "animation/lottie_animation.h"
#include "animation/frame_geometry.h"
#include "media/document_media.h"

#include <QtZlib/zlib.h>
#include <tlottie.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>

namespace telegram_like::client::animation {
namespace {
constexpr qsizetype maximum_json_bytes = 2 * 1024 * 1024;
constexpr int maximum_edge = 4096, maximum_rate = 60, maximum_frames = 210;
constexpr qint64 maximum_output_pixels = media::maximum_decoded_document_pixels;
using NativeInstance = std::unique_ptr<TLottieInstance, decltype(&tlottie_drop)>;

QByteArray json_content(const QByteArray& data) {
    if (data.isEmpty() || data.size() > maximum_json_bytes) {
        return {};
    }
    auto result = data;
    if (data.startsWith(QByteArray::fromHex("1f8b"))) {
        QByteArray output(maximum_json_bytes + 1, Qt::Uninitialized);
        z_stream stream{};
        stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.constData()));
        stream.avail_in = uInt(data.size());
        stream.next_out = reinterpret_cast<Bytef*>(output.data());
        stream.avail_out = uInt(output.size());
        if (inflateInit2(&stream, MAX_WBITS + 16) != Z_OK) {
            return {};
        }
        const auto status = inflate(&stream, Z_FINISH);
        const auto input = stream.total_in, length = stream.total_out;
        inflateEnd(&stream);
        if (status != Z_STREAM_END || input != uLong(data.size()) || length > uLong(maximum_json_bytes)) {
            return {};
        }
        output.resize(qsizetype(length));
        result = std::move(output);
    }
    // Match source ReadUtf8: skip BOM bytes without inventing a conversion.
    if (result.startsWith(QByteArray::fromHex("0000feff")) || result.startsWith(QByteArray::fromHex("fffe0000"))) {
        result.remove(0, 4);
    } else if (result.startsWith(QByteArray::fromHex("fffe")) || result.startsWith(QByteArray::fromHex("feff"))) {
        result.remove(0, 2);
    } else if (result.startsWith(QByteArray::fromHex("efbbbf"))) {
        result.remove(0, 3);
    }
    return result;
}
} // namespace

struct LottieAnimation::Impl {
    NativeInstance native{nullptr, tlottie_drop};
    Information info;
    int multiplier = 1;
    std::mutex mutex;
};
LottieAnimation::LottieAnimation(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
LottieAnimation::~LottieAnimation() = default;
std::unique_ptr<LottieAnimation> LottieAnimation::decode(const QByteArray& data, const Options& options, Error* error) {
    if (error) {
        *error = Error::ParseFailed;
    }
    if ((options.quality != Quality::Default && options.quality != Quality::High &&
         options.quality != Quality::Synchronous) ||
        std::uint32_t(options.skin) > std::uint32_t(SkinModifier::Type6)) {
        return {};
    }
    const auto json = json_content(data);
    if (json.isEmpty()) {
        return {};
    }
    std::vector<TLottieColorReplacement> colors;
    colors.reserve(options.colors.size());
    for (const auto& [from, to] : options.colors) {
        colors.push_back({from, to});
    }
    auto impl = std::make_unique<Impl>();
    impl->native.reset(tlottie_new_with_options(
        reinterpret_cast<const uint8_t*>(json.constData()), std::size_t(json.size()), std::uint32_t(options.skin),
        nullptr, 0, colors.empty() ? nullptr : colors.data(), colors.size(), TLOTTIE_CHANNEL_BGRA));
    if (!impl->native) {
        return {};
    }
    if (error) {
        *error = Error::NotSupported;
    }
    const auto width = tlottie_width(impl->native.get()), height = tlottie_height(impl->native.get());
    const auto raw_rate = tlottie_frame_rate(impl->native.get());
    const auto raw_count = tlottie_frame_count(impl->native.get());
    if (!width || !height || width > maximum_edge || height > maximum_edge || !std::isfinite(raw_rate) ||
        raw_rate < 0 || double(raw_rate) > std::numeric_limits<int>::max()) {
        return {};
    }
    const auto rate = int(std::lround(raw_rate));
    impl->multiplier = options.quality == Quality::Default && rate == 60 ? 2 : 1;
    const auto count = (std::uint64_t(raw_count) + impl->multiplier - 1) / impl->multiplier;
    const auto effective_rate = rate / impl->multiplier;
    if (effective_rate <= 0 || effective_rate > maximum_rate || !count || count > maximum_frames) {
        return {};
    }
    impl->info = {QSize(int(width), int(height)), effective_rate, int(count)};
    if (error) {
        *error = Error::None;
    }
    return std::unique_ptr<LottieAnimation>(new LottieAnimation(std::move(impl)));
}
Information LottieAnimation::information() const {
    return impl_->info;
}
QSize LottieAnimation::frame_size(QSize box) const {
    return fitted_frame_size(impl_->info.size, box, 2);
}
QImage LottieAnimation::frame(int index, const FrameRequest& request) {
    if (index < 0 || index >= impl_->info.frame_count) {
        return {};
    }
    const auto size = frame_size(request.box);
    if (qint64(size.width()) * size.height() > maximum_output_pixels) {
        return {};
    }
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) {
        return {};
    }
    image.fill(Qt::transparent);
    const auto original = impl_->info.size;
    const double scale = std::min(size.width() / double(original.width()), size.height() / double(original.height()));
    const QSize fit(std::clamp(int(std::lround(original.width() * scale)), 1, size.width()),
                    std::clamp(int(std::lround(original.height() * scale)), 1, size.height()));
    QImage pixels(fit, QImage::Format_ARGB32_Premultiplied);
    if (pixels.isNull()) {
        return {};
    }
    {
        const std::lock_guard lock(impl_->mutex);
        if (tlottie_render(impl_->native.get(), float(index * impl_->multiplier), std::uint32_t(fit.width()),
                           std::uint32_t(fit.height()), reinterpret_cast<uint32_t*>(pixels.bits()),
                           std::size_t(fit.width()) * fit.height(), 1) != TLOTTIE_OK) {
            return {};
        }
    }
    const int left = (size.width() - fit.width()) / 2, top = (size.height() - fit.height()) / 2;
    for (int y = 0; y < fit.height(); ++y) {
        std::copy_n(pixels.constScanLine(y), fit.width() * 4, image.scanLine(y + top) + left * 4);
    }
    if (!request.box.isEmpty()) {
        if (request.mirror_horizontal) {
            image = image.flipped(Qt::Horizontal);
        }
        if (request.colored.isValid() && request.colored.alpha() != 0) {
            // Source Images::Colored blends RGB while retaining image alpha.
            // The integer +1 weights are part of its rounding behavior.
            const auto color = request.colored;
            const int retained = (256 - color.alpha()) * 256, tinted = color.alpha() + 1;
            for (int y = 0; y < image.height(); ++y) {
                auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
                for (int x = 0; x < image.width(); ++x) {
                    const auto pixel = row[x];
                    const int coverage = qAlpha(pixel) + 1;
                    const auto channel = [&](int original, int replacement) {
                        return (retained * original + coverage * replacement * tinted) >> 16;
                    };
                    row[x] = qRgba(channel(qRed(pixel), color.red()), channel(qGreen(pixel), color.green()),
                                   channel(qBlue(pixel), color.blue()), qAlpha(pixel));
                }
            }
        }
    }
    return image;
}
} // namespace telegram_like::client::animation
