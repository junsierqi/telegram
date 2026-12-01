#include "animation/sticker_playback.h"
#include "animation/sticker_animation.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHash>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <algorithm>
#include <exception>
#include <limits>

namespace telegram_like::client::animation {
namespace {
using animation::StickerAnimation;
using animation::StickerError;
QString failure_text(StickerError error) {
    if (error == StickerError::RuntimeUnavailable) {
        return QObject::tr("Sticker decoder is unavailable.");
    }
    if (error == StickerError::ResourceLimit) {
        return QObject::tr("Sticker exceeds the playback limits.");
    }
    if (error == StickerError::NotSupported) {
        return QObject::tr("This sticker format is not supported.");
    }
    return QObject::tr("Sticker could not be loaded.");
}
constexpr int maximum_jobs = 4;
qint64 clock_add(qint64 base, qint64 interval) {
    return base > std::numeric_limits<qint64>::max() - interval ? std::numeric_limits<qint64>::max() : base + interval;
}
} // namespace
struct StickerPlayback::Impl {
    struct Entry {
        StickerPlaybackItem item;
        unsigned long long requested_order = 0;
        std::unique_ptr<StickerAnimation> cursor; // Only accessed by one worker at a time.
        qint64 origin = 0, last_timestamp = 0, last_duration = 0, last_gap = 16;
        bool timed = false, pending_wrap = false;
        std::optional<animation::StickerFrame> pending;
        bool busy = false, loaded = false, animated = false, finished = false, failed = false;
        QImage poster;
        QString error;
    };
    StickerPlayback* owner;
    Callbacks callbacks;
    StickerPlaybackScope scope;
    std::vector<StickerPlaybackItem> wanted;
    QHash<QString, std::shared_ptr<Entry>> entries;
    QTimer timer;
    QElapsedTimer clock;
    qint64 paused_at = 0;
    bool visible = false, animate = false, loop = true;
    int jobs = 0, maximum_entries = 16;
    unsigned long long generation = 0, requests = 0;
    Impl(StickerPlayback* value, Callbacks cb, int limit)
        : owner(value), callbacks(std::move(cb)), maximum_entries(std::clamp(limit, 1, 128)) {
        clock.start();
        timer.setInterval(16);
        QObject::connect(&timer, &QTimer::timeout, owner, [this] { tick(); });
    }
    bool current(const std::shared_ptr<Entry>& entry) const {
        return entries.value(QString::fromStdString(entry->item.message)) == entry &&
               (!callbacks.current || callbacks.current(scope, entry->item));
    }
    void retire() {
        ++generation;
        timer.stop();
        wanted.clear();
        const auto old = std::move(entries);
        entries.clear();
        if (callbacks.present) {
            for (const auto& entry : old) {
                callbacks.present(entry->item, {}, {});
            }
        }
        // Jobs own their entry and finish independently. The shared in-flight
        // counter includes retired work, so rapid account changes stay bounded.
    }
    void tick() {
        if (!visible || !scope.backend) {
            return;
        }
        for (const auto& item : wanted) {
            if (entries.size() >= maximum_entries) {
                break;
            }
            const auto key = QString::fromStdString(item.message);
            if (entries.contains(key)) {
                continue;
            }
            auto entry = std::make_shared<Entry>();
            entry->item = item;
            entries.insert(key, std::move(entry));
        }
        const auto now = clock.elapsed();
        const QPointer<StickerPlayback> life(owner);
        auto snapshot = entries.values();
        // Unordered entries must not let continuously ready animations starve
        // first posters or other animated cells when decoding takes a frame.
        std::stable_sort(snapshot.begin(), snapshot.end(), [](const auto& a, const auto& b) {
            if (a->loaded != b->loaded) {
                return !a->loaded;
            }
            return a->requested_order < b->requested_order;
        });
        for (const auto& entry : snapshot) {
            if (entry->busy || entry->failed || entry->finished || !current(entry)) {
                continue;
            }
            if (entry->pending && (!entry->loaded || animate) &&
                now >= clock_add(entry->origin, entry->pending->timestamp_ms)) {
                auto frame = std::move(*entry->pending);
                entry->pending.reset();
                if (entry->loaded && frame.timestamp_ms > entry->last_timestamp) {
                    entry->last_gap = frame.timestamp_ms - entry->last_timestamp;
                }
                entry->last_timestamp = frame.timestamp_ms;
                entry->last_duration = frame.duration_ms;
                entry->loaded = true;
                entry->finished = entry->pending_wrap && !loop;
                entry->pending_wrap = false;
                entry->poster = std::move(frame.image);
                const auto present = callbacks.present;
                if (present) {
                    present(entry->item, entry->poster, {});
                }
                if (!life) {
                    return;
                }
                if (!current(entry)) {
                    continue;
                }
            }
            // Decode one frame ahead, then hold it until its actual PTS. Packet
            // DefaultDuration may disagree with a variable-rate stream's PTS.
            if (entry->pending || entry->finished || (entry->loaded && (!animate || !entry->animated))) {
                continue;
            }
            if (jobs < maximum_jobs) {
                start(entry);
            }
        }
        if (jobs == 0 && std::none_of(entries.begin(), entries.end(), [&](const auto& entry) {
                return !entry->failed && !entry->finished && (!entry->loaded || (animate && entry->animated));
            })) {
            timer.stop();
        }
    }
    void start(const std::shared_ptr<Entry>& entry) {
        entry->busy = true;
        entry->requested_order = ++requests;
        ++jobs;
        const auto expected = generation;
        const auto backend = scope.backend;
        const QPointer<StickerPlayback> life(owner);
        QThreadPool::globalInstance()->start([life, entry, backend, expected] {
            QString error;
            bool animated = false, finished = false;
            qint64 duration = 0;
            std::optional<animation::StickerFrame> frame;
            try {
                if (!entry->cursor) {
                    const auto fetched = backend->fetch_attachment(entry->item.attachment);
                    if (!fetched.ok || fetched.attachment_id != entry->item.attachment || fetched.content.empty() ||
                        fetched.content.size() > media::maximum_sticker_bytes ||
                        (!fetched.mime_type.empty() && fetched.mime_type != entry->item.mime)) {
                        error = QObject::tr("Sticker could not be loaded.");
                    } else {
                        StickerError failure{};
                        entry->cursor = StickerAnimation::open(
                            QByteArray(fetched.content.data(), qsizetype(fetched.content.size())),
                            entry->item.document.sticker->format, &failure);
                        if (!entry->cursor) {
                            error = failure_text(failure);
                        }
                    }
                }
                if (entry->cursor) {
                    const auto info = entry->cursor->information();
                    animated = info.animated;
                    duration = info.duration_ms;
                    auto size = QSize(entry->item.document.width, entry->item.document.height);
                    if (size.width() > 224 || size.height() > 224) {
                        size.scale(224, 224, Qt::KeepAspectRatio);
                    }
                    size.setWidth(std::max(1, size.width()));
                    size.setHeight(std::max(1, size.height()));
                    if (!entry->item.render_size.isEmpty()) {
                        size = entry->item.render_size;
                    }
                    frame = entry->cursor->next(size);
                    if (!frame && entry->cursor->error() == StickerError::None && animated) {
                        if (entry->cursor->rewind()) {
                            frame = entry->cursor->next(size);
                        }
                        finished = true; // Source once-policy returns to frame zero.
                    }
                    if (!frame) {
                        error = failure_text(entry->cursor->error());
                    }
                    if (!animated || !frame) {
                        entry->cursor.reset();
                    }
                }
            } catch (const std::exception&) {
                frame.reset();
                entry->cursor.reset();
                error = QObject::tr("Sticker could not be loaded.");
            }
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [life, entry, expected, animated, finished, duration, frame = std::move(frame),
                 error = std::move(error)]() mutable {
                    if (!life) {
                        return;
                    }
                    auto& self = *life->impl_;
                    --self.jobs;
                    entry->busy = false;
                    if (expected != self.generation || !self.current(entry)) {
                        return;
                    }
                    if (frame && (frame->timestamp_ms < 0 || frame->duration_ms < 0)) {
                        frame.reset();
                        error = QObject::tr("Sticker timing is invalid.");
                    }
                    entry->failed = !error.isEmpty();
                    entry->animated = animated;
                    entry->error = error;
                    if (frame) {
                        if (!entry->timed) {
                            entry->origin = (self.visible && self.animate ? self.clock.elapsed() : self.paused_at) -
                                            frame->timestamp_ms;
                            entry->timed = true;
                        }
                        if (finished) {
                            const auto tail = entry->last_duration > 0 ? entry->last_duration : entry->last_gap;
                            const auto cycle = duration > entry->last_timestamp
                                                   ? duration
                                                   : clock_add(entry->last_timestamp, std::max<qint64>(1, tail));
                            entry->origin = clock_add(entry->origin, std::max<qint64>(1, cycle));
                        }
                        entry->pending = std::move(frame);
                        entry->pending_wrap = finished;
                    } else {
                        entry->pending.reset();
                        entry->poster = {};
                        const auto present = self.callbacks.present;
                        if (self.visible && present) {
                            present(entry->item, {}, error);
                        }
                        if (!life) {
                            return;
                        }
                    }
                    self.tick();
                },
                Qt::QueuedConnection);
        });
    }
};
StickerPlayback::StickerPlayback(Callbacks callbacks, QObject* parent, int limit)
    : QObject(parent), impl_(std::make_unique<Impl>(this, std::move(callbacks), limit)) {}
StickerPlayback::~StickerPlayback() {
    impl_->callbacks = {};
    impl_->retire();
}
void StickerPlayback::clear() {
    impl_->retire();
}
void StickerPlayback::synchronize(StickerPlaybackScope scope, std::vector<StickerPlaybackItem> items, bool visible,
                                  bool animate, bool loop) {
    auto& self = *impl_;
    if (scope != self.scope) {
        self.retire();
        self.scope = std::move(scope);
    }
    std::erase_if(items, [](const auto& item) {
        return item.message.empty() || item.attachment.empty() || !media::is_sticker(item.document, item.mime);
    });
    const bool resumed = visible && !self.visible;
    const bool resumeLoop = loop && !self.loop;
    const bool wasAdvancing = self.visible && self.animate, advancing = visible && animate;
    const auto now = self.clock.elapsed();
    if (wasAdvancing && !advancing) {
        self.paused_at = now;
    } else if (!wasAdvancing && advancing) {
        for (const auto& entry : self.entries) {
            if (entry->timed) {
                entry->origin = clock_add(entry->origin, now - self.paused_at);
            }
        }
    }
    self.wanted = std::move(items);
    self.visible = visible;
    self.animate = animate;
    self.loop = loop;
    for (auto it = self.entries.begin(); it != self.entries.end();) {
        if (std::find(self.wanted.begin(), self.wanted.end(), it.value()->item) == self.wanted.end()) {
            const auto old = it.value();
            it = self.entries.erase(it);
            if (self.callbacks.present) {
                self.callbacks.present(old->item, {}, {});
            }
        } else {
            if (resumeLoop && it.value()->animated) {
                if (it.value()->finished && it.value()->timed) {
                    it.value()->origin = now - it.value()->last_timestamp;
                }
                it.value()->finished = false;
            }
            if (resumed && self.current(it.value()) && self.callbacks.present &&
                (!it.value()->poster.isNull() || it.value()->failed)) {
                self.callbacks.present(it.value()->item, it.value()->poster, it.value()->error);
            }
            ++it;
        }
    }
    if (visible && self.scope.backend && !self.wanted.empty()) {
        self.timer.start();
        self.tick();
    } else {
        self.timer.stop();
    }
}
} // namespace telegram_like::client::animation
