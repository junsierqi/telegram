#include "animation/sticker_animation.h"
#include "animation/frame_geometry.h"
#include "animation/lottie_animation.h"
#include "animation/webm_animation.h"
#include "media/document_media.h"
#include <QBuffer>
#include <QImageReader>
#include <mutex>

namespace telegram_like::client::animation {
namespace {
StickerError mapped(WebmError error) {
    switch (error) {
    case WebmError::None:
        return StickerError::None;
    case WebmError::RuntimeUnavailable:
        return StickerError::RuntimeUnavailable;
    case WebmError::InvalidInput:
        return StickerError::InvalidInput;
    case WebmError::NotSupported:
        return StickerError::NotSupported;
    case WebmError::ResourceLimit:
        return StickerError::ResourceLimit;
    default:
        return StickerError::DecodeFailed;
    }
}
} // namespace
struct StickerAnimation::Impl {
    mutable std::mutex mutex;
    StickerInformation info;
    StickerError failure = StickerError::None;
    QImage image;
    std::unique_ptr<LottieAnimation> lottie;
    std::unique_ptr<WebmAnimation> webm;
    int index = 0;
};
StickerAnimation::StickerAnimation(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
StickerAnimation::~StickerAnimation() = default;
std::unique_ptr<StickerAnimation> StickerAnimation::open(const QByteArray& data, media::StickerFormat format,
                                                         StickerError* error) {
    if (error) {
        *error = StickerError::InvalidInput;
    }
    if (data.isEmpty() || data.size() > media::maximum_sticker_bytes) {
        return {};
    }
    auto impl = std::make_unique<Impl>();
    if (format == media::StickerFormat::Webp) {
        QBuffer buffer;
        buffer.setData(data);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer, "webp");
        // Restrict this reader, without changing global image/plugin settings.
        // https://doc.qt.io/qt-6.11/qimagereader.html#setAutoDetectImageFormat
        reader.setAutoDetectImageFormat(false);
        const auto size = reader.size();
        if (!media::valid_sticker_dimensions(size.width(), size.height())) {
            return {};
        }
        impl->image = reader.read().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (impl->image.isNull() || impl->image.size() != size) {
            return {};
        }
        impl->info = {size, 0, false};
    } else if (format == media::StickerFormat::Tgs) {
        Error failure{};
        impl->lottie = LottieAnimation::decode(data, {}, &failure);
        if (!impl->lottie) {
            if (error) {
                *error = failure == Error::NotSupported ? StickerError::NotSupported : StickerError::InvalidInput;
            }
            return {};
        }
        const auto info = impl->lottie->information();
        // Source exempts Lottie from GoodStickerDimensions: document dimensions
        // are normalized by the adapter, while the canvas uses Lottie's own
        // verified metadata/output limits. A large vector canvas is not a bitmap.
        impl->info = {info.size, qint64(info.frame_count) * 1000 / info.frame_rate, info.frame_count > 1};
    } else if (format == media::StickerFormat::Webm) {
        WebmError failure{};
        impl->webm = WebmAnimation::open(data, &failure);
        if (!impl->webm) {
            if (error) {
                *error = mapped(failure);
            }
            return {};
        }
        const auto info = impl->webm->information();
        impl->info = {info.size, info.duration_ms, true};
    } else {
        if (error) {
            *error = StickerError::NotSupported;
        }
        return {};
    }
    if (error) {
        *error = StickerError::None;
    }
    return std::unique_ptr<StickerAnimation>(new StickerAnimation(std::move(impl)));
}
StickerInformation StickerAnimation::information() const {
    const std::lock_guard lock(impl_->mutex);
    return impl_->info;
}
StickerError StickerAnimation::error() const {
    const std::lock_guard lock(impl_->mutex);
    return impl_->failure;
}
std::optional<StickerFrame> StickerAnimation::next(QSize box) {
    const std::lock_guard lock(impl_->mutex);
    if (impl_->failure != StickerError::None) {
        return {};
    }
    const auto size = impl_->lottie ? impl_->lottie->frame_size(box) : fitted_frame_size(impl_->info.size, box);
    if (qint64(size.width()) * size.height() > media::maximum_decoded_document_pixels) {
        impl_->failure = StickerError::ResourceLimit;
        return {};
    }
    if (impl_->webm) {
        auto frame = impl_->webm->next(box);
        if (!frame) {
            impl_->failure = mapped(impl_->webm->error());
            return {};
        }
        return StickerFrame{std::move(frame->image), frame->timestamp_ms, frame->duration_ms};
    }
    if (impl_->lottie) {
        const auto info = impl_->lottie->information();
        if (impl_->index >= info.frame_count) {
            return {};
        }
        const auto index = impl_->index++;
        auto image = impl_->lottie->frame(index, FrameRequest{box});
        if (image.isNull()) {
            impl_->failure = StickerError::DecodeFailed;
            return {};
        }
        const auto timestamp = qint64(index) * 1000 / info.frame_rate;
        return StickerFrame{std::move(image), timestamp, qint64(index + 1) * 1000 / info.frame_rate - timestamp};
    }
    if (impl_->index) {
        return {};
    }
    impl_->index = 1;
    auto image = impl_->image;
    if (size != image.size()) {
        image = image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    if (image.isNull()) {
        impl_->failure = StickerError::ResourceLimit;
        return {};
    }
    return StickerFrame{std::move(image), 0, 0};
}
bool StickerAnimation::rewind() {
    const std::lock_guard lock(impl_->mutex);
    impl_->index = 0;
    impl_->failure = StickerError::None;
    if (impl_->webm && !impl_->webm->rewind()) {
        impl_->failure = mapped(impl_->webm->error());
        return false;
    }
    return true;
}
} // namespace telegram_like::client::animation
