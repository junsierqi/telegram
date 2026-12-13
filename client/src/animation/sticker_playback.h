#pragma once
#include "backend/chat_backend.h"
#include "media/document_media.h"
#include <QImage>
#include <QObject>
#include <functional>
#include <memory>
#include <vector>

namespace telegram_like::client::animation {
struct StickerPlaybackScope {
    std::shared_ptr<backend::ChatBackend> backend;
    std::string account, actor, peer;
    unsigned long long generation = 0;
    bool operator==(const StickerPlaybackScope&) const = default;
};
struct StickerPlaybackItem {
    std::string message, attachment, mime;
    media::DocumentMedia document;
    QSize render_size; // Optional physical-pixel box; empty preserves chat sizing.
    bool operator==(const StickerPlaybackItem&) const = default;
};
// GUI-thread owner. Shared animation cursors run off-thread; no Widgets, view
// pointers, account singleton or decoder state in the main window is required.
class StickerPlayback final : public QObject {
public:
    struct Callbacks {
        std::function<bool(const StickerPlaybackScope&, const StickerPlaybackItem&)> current;
        // Empty image/error clears retired state; an error is explicit failure.
        std::function<void(const StickerPlaybackItem&, QImage, QString)> present;
    };
    explicit StickerPlayback(Callbacks, QObject* parent = nullptr, int maximum_entries = 16);
    ~StickerPlayback() override;
    void synchronize(StickerPlaybackScope, std::vector<StickerPlaybackItem>, bool visible, bool animate,
                     bool loop = true);
    void clear();
    [[nodiscard]] bool terminal(const StickerPlaybackItem&) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace telegram_like::client::animation
