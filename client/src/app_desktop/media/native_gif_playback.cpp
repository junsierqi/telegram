#include "app_desktop/media/native_gif_playback.h"

#include "app_desktop/desktop_widgets.h"
#include "files/prepared_file_content.h"

#include <QCoreApplication>
#include <QByteArray>
#include <QPointer>
#include <QThreadPool>
#include <exception>

namespace telegram_like::client::app_desktop {
NativeGifPlayback::NativeGifPlayback(Callbacks callbacks, QObject* parent)
    : QObject(parent), callbacks_(std::move(callbacks)) {
}

NativeGifPlayback::~NativeGifPlayback() {
    cancel();
}

void NativeGifPlayback::cancel() {
    ++generation_;
    player_.reset();
    item_.reset();
    invalid_reason_ = {};
    poster_delivered_ = false;
}

bool NativeGifPlayback::present_state(const QString& state) {
    const QPointer<NativeGifPlayback> life(this);
    const auto callback = callbacks_.state;
    if (callback) {
        callback(state);
    }
    return bool(life);
}

void NativeGifPlayback::clear(bool keep_frame) {
    if (keep_frame && !item_ && !player_) {
        return;
    }
    cancel();
    const auto generation = generation_;
    if (!present_state("idle")) {
        return;
    }
    if (generation != generation_) {
        return;
    }
    const auto frame = callbacks_.frame;
    if (!keep_frame && frame) {
        frame({});
    }
}

bool NativeGifPlayback::current(quint64 generation) {
    if (generation != generation_ || !item_) {
        return false;
    }
    const QPointer<NativeGifPlayback> life(this);
    const auto check = invalid_reason_;
    const auto reason = check ? check() : QString();
    if (!life || generation != generation_ || !item_) {
        return false;
    }
    if (reason.isEmpty()) {
        return true;
    }
    const auto retired_generation = generation_ + 1;
    clear();
    if (!life || generation_ != retired_generation || item_ || !present_state("discarded")) {
        return false;
    }
    if (!life || generation_ != retired_generation || item_) {
        return false;
    }
    const auto error = callbacks_.error;
    if (error) {
        error(reason);
    }
    return false;
}

void NativeGifPlayback::set_animated(bool animate) {
    if (animate_ == animate) {
        return;
    }
    animate_ = animate;
    if (player_ && poster_delivered_) {
        player_->setPaused(!animate);
    }
}

void NativeGifPlayback::load(media::GifItem item, Fetch fetch, InvalidReason invalid_reason, bool animate) {
    if (item_ && *item_ == item) {
        if (current(generation_)) {
            set_animated(animate);
        }
        return;
    }
    const QPointer<NativeGifPlayback> life(this);
    cancel();
    item_ = std::move(item);
    invalid_reason_ = std::move(invalid_reason);
    animate_ = animate;
    const auto generation = generation_;
    if (!current(generation) || !present_state("loading")) {
        return;
    }
    if (!life || !current(generation)) {
        return;
    }
    const auto frame = callbacks_.frame;
    if (frame) {
        frame({});
    }
    if (!life || !current(generation)) {
        return;
    }
    const QPointer<QCoreApplication> application(QCoreApplication::instance());
    QThreadPool::globalInstance()->start([life, application, fetch = std::move(fetch), generation] {
        backend::AttachmentFetchResult result;
        try {
            if (fetch) {
                result = fetch();
            }
        } catch (const std::exception&) {
            result.error_message = "GIF could not be loaded.";
        }
        if (application) {
            QMetaObject::invokeMethod(application, [life, generation, result = std::move(result)]() mutable {
                if (life) {
                    life->accept(generation, std::move(result));
                }
            }, Qt::QueuedConnection);
        }
    });
}

void NativeGifPlayback::accept(quint64 generation, backend::AttachmentFetchResult result) {
    if (!current(generation)) {
        return;
    }
    const QPointer<NativeGifPlayback> life(this);
    if (!result.ok || result.attachment_id != item_->attachment_id || result.content.empty()
        || result.content.size() > maximum_content_bytes || result.mime_type != item_->mime_type) {
        if (!present_state("failed") || !life || !current(generation)) {
            return;
        }
        const auto error = callbacks_.error;
        if (error) {
            error(QString::fromStdString(result.error_code.empty()
                ? "GIF is unavailable." : result.error_code));
        }
        return;
    }
    if (!present_state("decoding") || !life || !current(generation)) {
        return;
    }
    const auto content_size = callbacks_.content_size;
    if (content_size) {
        content_size(result.content.size());
    }
    if (!life || !current(generation)) {
        return;
    }
    NativeCachedVideoPlayer::Callbacks callbacks;
    callbacks.ready = [life, generation] {
        if (life && life->current(generation)) {
            const auto ready = life->callbacks_.ready;
            if (ready) {
                ready();
            }
        }
    };
    callbacks.position = [life, generation](qint64 value) {
        if (life && life->current(generation)) {
            const auto position = life->callbacks_.position;
            if (position) {
                position(value);
            }
        }
    };
    callbacks.duration = [life, generation](qint64 value) {
        if (life && life->current(generation)) {
            const auto duration = life->callbacks_.duration;
            if (duration) {
                duration(value);
            }
        }
    };
    callbacks.waiting = [life, generation](bool value) {
        if (life && life->current(generation)) {
            const auto waiting = life->callbacks_.waiting;
            if (waiting) {
                waiting(value);
            }
        }
    };
    callbacks.error = [life, generation](QString value) {
        if (life && life->current(generation) && life->present_state("failed")
            && life && life->current(generation)) {
            const auto error = life->callbacks_.error;
            if (error) {
                error(std::move(value));
            }
        }
    };
    callbacks.frame = [life, generation](QImage image, qint64, qint64) {
        if (!life || !life->current(generation) || image.isNull()
            || (!life->animate_ && life->poster_delivered_)) {
            return;
        }
        life->poster_delivered_ = true;
        if (!life->animate_ && life->player_) {
            life->player_->setPaused(true);
        }
        if (!life->present_state(life->animate_ ? "playing" : "paused")
            || !life || !life->current(generation)) {
            return;
        }
        const auto frame = life->callbacks_.frame;
        if (frame) {
            frame(std::move(image));
        }
    };
    player_ = std::make_unique<NativeCachedVideoPlayer>(
        files::PreparedFileContent::fromBytes(QByteArray(result.content.data(), qsizetype(result.content.size()))),
        QString::fromStdString(item_->filename), this, std::move(callbacks), true, false);
}
} // namespace telegram_like::client::app_desktop
