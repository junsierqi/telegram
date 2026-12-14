#pragma once

#include "backend/backend_models.h"
#include "media/gif_catalog.h"
#include "app_desktop/media/native_attachment_fetch.h"

#include <QImage>
#include <QObject>
#include <QString>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>

namespace telegram_like::client::app_desktop {
class NativeCachedVideoPlayer;

// GUI-owned fetch/playback lifetime shared by catalogue and template views.
// Fetch runs off-thread; context/identity/viewport checks run on the GUI thread.
class NativeGifPlayback final : public QObject {
public:
    static constexpr qint64 maximum_content_bytes = 64LL * 1024 * 1024;
    struct Callbacks {
        std::function<void(QString)> state;
        std::function<void(QImage)> frame;
        std::function<void(QString)> error;
        std::function<void()> ready;
        std::function<void(qint64)> position;
        std::function<void(qint64)> duration;
        std::function<void(bool)> waiting;
        std::function<void(std::size_t)> content_size;
        std::function<void(bool)> playing;
        std::function<void()> finished;
    };
    using Fetch = std::function<backend::AttachmentFetchResult()>;
    using InvalidReason = std::function<QString()>;

    explicit NativeGifPlayback(Callbacks callbacks, QObject* parent = nullptr);
    ~NativeGifPlayback() override;
    void load(media::GifItem item, Fetch fetch, InvalidReason invalid_reason, bool animate = true);
    void load_video_note(media::VideoNoteItem item, Fetch fetch, InvalidReason invalid_reason, bool play = false);
    void set_animated(bool animate);
    void seek(qint64 position);
    void stop_video_note();
    void clear(bool keep_frame = false);

private:
    bool current(quint64 generation);
    bool present_state(const QString& state);
    void cancel();
    void begin(Fetch fetch, InvalidReason invalid_reason, bool animate);
    void fail_video_note(quint64 generation, QString error);
    void accept(quint64 generation, backend::AttachmentFetchResult result);
    Callbacks callbacks_;
    NativeAttachmentFetch fetch_;
    InvalidReason invalid_reason_;
    std::optional<media::GifItem> item_;
    std::optional<media::VideoNoteItem> video_note_;
    std::unique_ptr<NativeCachedVideoPlayer> player_;
    quint64 generation_ = 0;
    bool animate_ = true;
    bool poster_delivered_ = false;
    bool video_ended_ = false;
    bool video_playing_ = false;
    qint64 pending_seek_ = -1;
};
} // namespace telegram_like::client::app_desktop
