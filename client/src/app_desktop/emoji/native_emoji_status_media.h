#pragma once

#include "animation/sticker_playback.h"

#include <QColor>
#include <QImage>
#include <QRect>
#include <QSize>
#include <QString>

#include <functional>
#include <optional>

class QWidget;

namespace telegram_like::client::app_desktop {

using EmojiStatusFrame = std::function<void(QImage, QString, bool)>;

// One widget owns one scoped player. Presentation never grants media access.
void set_emoji_status_media(QWidget* owner, animation::StickerPlaybackScope scope,
    std::optional<media::StickerItem> document, long long expires_at_ms,
    std::function<bool()> current, EmojiStatusFrame present, QSize logical_size = QSize(18, 18),
    std::optional<media::OwnedEmojiStatusCollectible> collectible = std::nullopt);

[[nodiscard]] QImage color_custom_emoji_frame(QImage image, const media::DocumentMedia& document,
    QColor foreground);

[[nodiscard]] QImage collectible_emoji_frame(QImage image, const media::OwnedEmojiStatusCollectible& collectible,
    QColor foreground, qint64 elapsed_ms = 0);

struct EmojiStatusFlightMedia {
    animation::StickerPlaybackScope scope;
    std::string document_id;
    std::optional<media::StickerItem> generic_effect;
};

void start_emoji_status_flight(QWidget* body, QWidget* badge, QImage frame, QRect origin_global,
    std::function<bool()> current, std::optional<EmojiStatusFlightMedia> source = std::nullopt);

} // namespace telegram_like::client::app_desktop
