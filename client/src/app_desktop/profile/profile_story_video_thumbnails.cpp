#include "app_desktop/profile/profile_story_video_thumbnails.h"

#include "app_desktop/media/video_details_probe.h"
#include "files/prepared_file_content.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QPointer>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <exception>
#include <optional>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {
class StoryVideoQueue final : public QThreadPool {
public:
    explicit StoryVideoQueue(QObject* parent) : QThreadPool(parent) {
        setObjectName("profileStoryVideoQueue");
        setMaxThreadCount(2);
        connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this] { stop(); });
    }
    ~StoryVideoQueue() override { stop(); }
    [[nodiscard]] bool accepting() const { return !stopping_.load(std::memory_order_acquire); }

    void stop() {
        Q_ASSERT(QThread::currentThread() == thread());
        if (stopping_.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        clear();
        // Frame conversion/Qt media teardown can need GUI events on Windows.
        // Join this owned pool before Qt dies, without accepting user actions.
        while (!waitForDone(0)) {
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 10);
            QThread::msleep(1);
        }
    }

private:
    std::atomic<bool> stopping_ {false};
};

StoryVideoQueue* video_queue() {
    static QPointer<StoryVideoQueue> queue;
    auto* app = QCoreApplication::instance();
    Q_ASSERT(app && QThread::currentThread() == app->thread());
    if (!queue) {
        queue = new StoryVideoQueue(app);
    }
    return queue;
}
} // namespace

ProfileStoryVideoThumbnails::ProfileStoryVideoThumbnails(QObject* parent,
    std::shared_ptr<backend::ChatBackend> provider, std::function<bool()> context_valid)
    : QObject(parent), provider_(std::move(provider)), context_valid_(std::move(context_valid)), requests_(this) {
    auto* timer = new QTimer(this);
    timer->setInterval(100);
    connect(timer, &QTimer::timeout, this, [this] {
        if (cancelled_ && !context_valid_()) {
            cancel();
        }
    });
    timer->start();
}

ProfileStoryVideoThumbnails::~ProfileStoryVideoThumbnails() {
    requests_.invalidate();
    if (cancelled_) {
        cancelled_->store(true, std::memory_order_release);
    }
}

void ProfileStoryVideoThumbnails::cancel() {
    if (cancelled_) {
        cancelled_->store(true, std::memory_order_release);
    }
    cancelled_.reset();
    requests_.next_generation();
    pending_.clear();
    publish_ = {};
    active_ = 0;
}

void ProfileStoryVideoThumbnails::sync(std::string source,
    const std::vector<backend::StoryItem>& stories, Publish publish) {
    cancel();
    if (source_ != source) {
        cache_.clear();
        cache_order_.clear();
        source_ = std::move(source);
    }
    if (!context_valid_()) {
        return;
    }
    cancelled_ = std::make_shared<std::atomic<bool>>(false);
    publish_ = std::move(publish);
    for (const auto& story : stories) {
        if (story.mime_type != "video/mp4") {
            continue;
        }
        const auto found = cache_.find(story.id);
        if (found != cache_.end()) {
            publish_(story.id, found->second.image, found->second.seconds);
        } else {
            pending_.push_back(story.id);
        }
    }
    pump();
}

void ProfileStoryVideoThumbnails::remember(const std::string& id, Preview preview) {
    if (cache_.size() == 64) {
        cache_.erase(cache_order_.front());
        cache_order_.pop_front();
    }
    cache_.emplace(id, std::move(preview));
    cache_order_.push_back(id);
}

void ProfileStoryVideoThumbnails::pump() {
    if (!cancelled_ || !context_valid_()) {
        cancel();
        return;
    }
    auto* queue = video_queue();
    while (active_ < 2 && !pending_.empty() && queue->accepting()) {
        auto id = std::move(pending_.front());
        pending_.pop_front();
        ++active_;
        const auto token = requests_.capture();
        queue->start([this, queue, token, cancelled = cancelled_, provider = provider_, id = std::move(id)] {
            std::optional<Preview> preview;
            const auto retired = [&] {
                return cancelled->load(std::memory_order_acquire) || !queue->accepting();
            };
            if (retired()) {
                return;
            }
            try {
                const auto media = provider->story_media(id, false);
                if (!retired() && media.ok && media.mime_type == "video/mp4"
                    && !media.contents.empty() && media.contents.size() <= 8 * 1024 * 1024) {
                    const auto content = files::PreparedFileContent::fromBytes(
                        QByteArray(media.contents.data(), static_cast<qsizetype>(media.contents.size())));
                    auto details = probe_video_details(content, "story.mp4");
                    if (details && details->duration_ms > 0 && !details->thumbnail.isNull()) {
                        preview = Preview{details->thumbnail.scaled(240, 350,
                            Qt::KeepAspectRatio, Qt::SmoothTransformation), details->duration_ms / 1000};
                    }
                }
            } catch (const std::exception&) {
                // A failed preview does not revoke valid metadata or draft IDs.
            }
            if (retired()) {
                return;
            }
            async::QtRequestContext::post(token, [this, id, preview = std::move(preview)]() mutable {
                --active_;
                if (!context_valid_()) {
                    cancel();
                    return;
                }
                if (preview) {
                    remember(id, *preview);
                    publish_(id, preview->image, preview->seconds);
                }
                pump();
            });
        });
    }
}

} // namespace telegram_like::client::app_desktop
