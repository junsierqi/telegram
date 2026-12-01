#pragma once
#include "media/sticker_document.h"
#include <QByteArray>
#include <QImage>
#include <QSize>
#include <memory>
#include <optional>

namespace telegram_like::client::animation {
enum class StickerError { None, InvalidInput, NotSupported, RuntimeUnavailable, DecodeFailed, ResourceLimit };
struct StickerInformation {
    QSize size;
    qint64 duration_ms = 0;
    bool animated = false;
};
struct StickerFrame {
    QImage image;
    qint64 timestamp_ms = 0, duration_ms = 0;
};
// Shared deterministic frame cursor. Views own clocks, visibility and provider
// lifetime. One serialized cursor per instance; returned images own their data.
class StickerAnimation final {
public:
    static std::unique_ptr<StickerAnimation> open(const QByteArray&, media::StickerFormat,
                                                  StickerError* error = nullptr);
    ~StickerAnimation();
    StickerAnimation(const StickerAnimation&) = delete;
    StickerAnimation& operator=(const StickerAnimation&) = delete;
    [[nodiscard]] StickerInformation information() const;
    [[nodiscard]] StickerError error() const;
    [[nodiscard]] std::optional<StickerFrame> next(QSize box = {});
    bool rewind();

private:
    struct Impl;
    explicit StickerAnimation(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> impl_;
};
} // namespace telegram_like::client::animation
