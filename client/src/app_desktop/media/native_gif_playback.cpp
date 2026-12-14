#include "app_desktop/media/native_gif_playback.h"

#include "app_desktop/desktop_widgets.h"
#include "files/prepared_file_content.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QPointer>

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace telegram_like::client::app_desktop {
NativeGifPlayback::NativeGifPlayback(Callbacks callbacks, QObject* parent)
    : QObject(parent), callbacks_(std::move(callbacks)) {
}

NativeGifPlayback::~NativeGifPlayback() {
    cancel();
}

void NativeGifPlayback::cancel() {
    ++generation_;
    fetch_.clear();
    player_.reset();
    item_.reset();
    video_note_.reset();
    invalid_reason_ = {};
    poster_delivered_ = false;
    video_ended_ = false;
    video_playing_ = false;
    pending_seek_ = -1;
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
    if (keep_frame && !item_ && !video_note_ && !player_) {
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
    if (generation != generation_ || (!item_ && !video_note_)) {
        return false;
    }
    const QPointer<NativeGifPlayback> life(this);
    const auto check = invalid_reason_;
    const auto reason = check ? check() : QString();
    if (!life || generation != generation_ || (!item_ && !video_note_)) {
        return false;
    }
    if (reason.isEmpty()) {
        return true;
    }
    const auto retired_generation = generation_ + 1;
    clear();
    if (!life || generation_ != retired_generation || item_ || video_note_ || !present_state("discarded")) {
        return false;
    }
    if (!life || generation_ != retired_generation || item_ || video_note_) {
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
    if (video_note_ && player_) {
        player_->setVolume(animate ? 1. : 0.);
        if (animate && video_ended_) {
            video_ended_ = false;
            player_->seek(0);
        }
    }
    if (player_ && poster_delivered_) {
        player_->setPaused(!animate);
    }
    if (animate && video_note_ && video_playing_) {
        const QPointer<NativeGifPlayback> life(this);
        const auto generation = generation_;
        if (!current(generation) || !present_state("playing") || !life || !current(generation)) {
            return;
        }
        const auto callback = callbacks_.playing;
        if (callback) {
            callback(true);
        }
    }
}

void NativeGifPlayback::seek(qint64 position) {
    if (!video_note_) {
        return;
    }
    position = std::clamp<qint64>(position, 0, video_note_->duration_ms);
    if (player_) {
        player_->seek(position);
    } else {
        pending_seek_ = position;
    }
}

void NativeGifPlayback::stop_video_note() {
    if (video_note_) {
        set_animated(false);
        seek(0);
    }
}

void NativeGifPlayback::load(media::GifItem item, Fetch fetch, InvalidReason invalid_reason, bool animate) {
    if (item_ && *item_ == item) {
        if (current(generation_)) {
            set_animated(animate);
        }
        return;
    }
    cancel();
    item_ = std::move(item);
    begin(std::move(fetch), std::move(invalid_reason), animate);
}

void NativeGifPlayback::load_video_note(media::VideoNoteItem item, Fetch fetch,
                                      InvalidReason invalid_reason, bool play) {
    if (video_note_ && *video_note_ == item) {
        if (current(generation_)) {
            set_animated(play);
        }
        return;
    }
    cancel();
    video_note_ = std::move(item);
    begin(std::move(fetch), std::move(invalid_reason), play);
}

void NativeGifPlayback::begin(Fetch fetch, InvalidReason invalid_reason, bool animate) {
    const QPointer<NativeGifPlayback> life(this);
    invalid_reason_ = std::move(invalid_reason);
    animate_ = animate;
    const auto generation = generation_;
    if (video_note_ && !media::valid_video_note_item(*video_note_, media::video_note_max_bytes)) {
        fail_video_note(generation, "Video message metadata is unavailable.");
        return;
    }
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
    fetch_.load(std::move(fetch), [life, generation](backend::AttachmentFetchResult result) {
        if (life) {
            life->accept(generation, std::move(result));
        }
    });
}

void NativeGifPlayback::fail_video_note(quint64 generation, QString error) {
    if (!video_note_ || !current(generation)) {
        return;
    }
    const QPointer<NativeGifPlayback> life(this);
    ++generation_;
    fetch_.clear();
    player_.reset();
    animate_ = false;
    poster_delivered_ = false;
    video_playing_ = false;
    const auto next = generation_;
    if (!present_state("failed") || !life || !current(next)) {
        return;
    }
    const auto playing = callbacks_.playing;
    if (playing) {
        playing(false);
    }
    if (!life || !current(next)) {
        return;
    }
    const auto callback = callbacks_.error;
    if (callback) {
        callback(std::move(error));
    }
}

void NativeGifPlayback::accept(quint64 generation, backend::AttachmentFetchResult result) {
    if (!current(generation)) {
        return;
    }
    const QPointer<NativeGifPlayback> life(this);
    const auto attachment = video_note_ ? video_note_->attachment.attachment_id : item_->attachment_id;
    const auto mime = video_note_ ? video_note_->attachment.mime_type : item_->mime_type;
    const auto maximum = video_note_ ? media::video_note_max_bytes : maximum_content_bytes;
    if (!result.ok || result.attachment_id != attachment || result.content.empty()
        || result.content.size() > static_cast<std::size_t>(maximum) || result.mime_type != mime) {
        if (video_note_) {
            fail_video_note(generation, "Video message is unavailable.");
            return;
        }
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
    if (video_note_ && (result.content.size() != static_cast<std::size_t>(video_note_->attachment.size_bytes)
        || QCryptographicHash::hash(QByteArray::fromStdString(result.content), QCryptographicHash::Sha256)
            .toHex().toStdString() != video_note_->attachment.sha256)) {
        fail_video_note(generation, "The video message could not be verified.");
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
            if (life->video_note_ && value > 0 && std::abs(value - life->video_note_->duration_ms) > 1) {
                life->fail_video_note(generation, "Video message duration does not match its metadata.");
                return;
            }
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
        if (life && life->video_note_) {
            life->fail_video_note(generation, std::move(value));
            return;
        }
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
            || (!life->video_note_ && !life->animate_ && life->poster_delivered_)) {
            return;
        }
        if (life->video_note_ && (image.width() != life->video_note_->width
            || image.height() != life->video_note_->height)) {
            life->fail_video_note(generation, "Video message dimensions do not match its metadata.");
            return;
        }
        life->poster_delivered_ = true;
        if (!life->animate_ && life->player_) {
            life->player_->setPaused(true);
        }
        if (!life->present_state(life->video_note_ ? (life->animate_ ? "playing" : "poster")
                : (life->animate_ ? "playing" : "paused"))
            || !life || !life->current(generation)) {
            return;
        }
        const auto frame = life->callbacks_.frame;
        if (frame) {
            frame(std::move(image));
        }
    };
    if (video_note_) {
        callbacks.playing = [life, generation](bool playing) {
            if (!life || !life->current(generation)) {
                return;
            }
            life->video_playing_ = playing;
            if (playing && !life->animate_) {
                return;
            }
            if (!life->present_state(playing ? "playing" : "paused") || !life || !life->current(generation)) {
                return;
            }
            const auto callback = life->callbacks_.playing;
            if (callback) {
                callback(playing);
            }
        };
        callbacks.finished = [life, generation] {
            if (life && life->current(generation)) {
                life->video_ended_ = true;
                life->set_animated(false);
                const auto callback = life->callbacks_.finished;
                if (callback) {
                    callback();
                }
            }
        };
    }
    player_ = std::make_unique<NativeCachedVideoPlayer>(
        files::PreparedFileContent::fromBytes(QByteArray(result.content.data(), qsizetype(result.content.size()))),
        QString::fromStdString(video_note_ ? video_note_->attachment.filename : item_->filename),
        this, std::move(callbacks), !video_note_, false, nullptr, bool(video_note_),
        video_note_ && !animate_ ? 0. : 1.);
    if (pending_seek_ >= 0) {
        player_->seek(std::exchange(pending_seek_, -1));
    }
}
} // namespace telegram_like::client::app_desktop
