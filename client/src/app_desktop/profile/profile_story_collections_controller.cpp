#include "app_desktop/profile/profile_story_collections_controller.h"

#include "app_desktop/desktop_widgets.h"
#include "files/prepared_file_content.h"
#include "stories/story_state.h"

#include <QApplication>
#include <QBuffer>
#include <QDialog>
#include <QEvent>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QPushButton>
#include <QStringList>
#include <QVBoxLayout>

#include <algorithm>
#include <exception>
#include <thread>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {
QImage decode_recent_thumbnail(const std::string& contents) {
    if (contents.empty() || contents.size() > 8 * 1024 * 1024) {
        return {};
    }
    auto bytes = QByteArray::fromStdString(contents);
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer, "PNG");
    const auto size = reader.size();
    if (!size.isValid() || size.width() > 8192 || size.height() > 8192) {
        return {};
    }
    reader.setScaledSize(size.scaled(96, 96, Qt::KeepAspectRatio));
    return reader.read();
}
} // namespace

ProfileStoryCollectionsController::ProfileStoryCollectionsController(QDialog* page,
    std::shared_ptr<backend::ChatBackend> provider, std::string actor, std::function<bool()> context_valid)
    : QObject(page), page_(page), provider_(std::move(provider)), actor_(std::move(actor)),
      context_valid_(std::move(context_valid)), refresh_timer_(this) {
    setObjectName("projectStoryCollectionsController");
    if (!page) {
        return;
    }
    archive_ = dynamic_cast<NativeSettingsRow*>(page->findChild<QWidget*>("profileStoryArchive"));
    recent_ = dynamic_cast<NativeSettingsRow*>(page->findChild<QWidget*>("profileStoryRecent"));
    strip_ = dynamic_cast<NativeStoryRecentThumbnails*>(page->findChild<QWidget*>("profileStoryRecentThumbnails"));
    if (!archive_ || !recent_ || !strip_) {
        return;
    }
    auto* layout = qobject_cast<QVBoxLayout*>(recent_->parentWidget()->layout());
    if (!layout) {
        return;
    }
    errors_ = new QWidget(recent_->parentWidget());
    errors_->setObjectName("profileStoryCollectionsErrors");
    auto* line = new QHBoxLayout(errors_);
    line->setContentsMargins(22, 0, 22, 8);
    status_ = new QLabel(errors_);
    status_->setObjectName("profileStoryCollectionsStatus");
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    retry_ = new QPushButton("Retry", errors_);
    retry_->setObjectName("profileStoryCollectionsRetry");
    line->addWidget(status_, 1);
    line->addWidget(retry_, 0, Qt::AlignTop);
    layout->insertWidget(layout->indexOf(recent_) + 1, errors_);
    errors_->hide();
    connect(retry_.data(), &QPushButton::clicked, this, [this] { refresh(); });
    connect(page, &QDialog::finished, this, [this] {
        cancelled_->store(true);
        refresh_timer_.stop();
        video_previews_.clear();
        items_.clear();
    });
    page->installEventFilter(this);
    refresh_timer_.setInterval(15000);
    connect(&refresh_timer_, &QTimer::timeout, this, [this] { refresh(); });
    refresh_timer_.start();
}

ProfileStoryCollectionsController::~ProfileStoryCollectionsController() {
    cancelled_->store(true);
    refresh_timer_.stop();
    ++generation_;
    video_previews_.clear();
}

bool ProfileStoryCollectionsController::current() const {
    return page_ && context_valid_ && context_valid_();
}

bool ProfileStoryCollectionsController::eventFilter(QObject* watched, QEvent* event) {
    if (watched == page_) {
        if (event->type() == QEvent::Hide || event->type() == QEvent::Show) {
            const bool visible = event->type() == QEvent::Show && current();
            for (const auto& [id, player] : video_previews_) {
                player->setPaused(!visible || ready_videos_.contains(id));
            }
        } else if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
            update_status();
        }
    }
    return QObject::eventFilter(watched, event);
}

std::vector<backend::StoryItem> ProfileStoryCollectionsController::recent_snapshot() const {
    return current() ? items_ : std::vector<backend::StoryItem>{};
}

void ProfileStoryCollectionsController::open_recent() {
    const auto source = recent_snapshot();
    if (!recent_ || !recent_->isVisible() || !open_story || source.empty()) {
        return;
    }
    if (const auto index = stories::first_story_to_open(source)) {
        open_story(source[*index]);
    }
}

void ProfileStoryCollectionsController::refresh() {
    if (!current() || !provider_ || !archive_ || !recent_ || !strip_ || !errors_ || cancelled_->load()) {
        return;
    }
    if (pending_) {
        refresh_requested_ = true;
        return;
    }
    pending_ = true;
    update_status();
    const auto request = ++generation_;
    video_previews_.clear();
    ready_videos_.clear();
    QImage fallback(64, 64, QImage::Format_RGB32);
    fallback.fill(native_theme_color("windowBgOver", QColor("#eeeeee")));
    const auto owner = QPointer<ProfileStoryCollectionsController>(this);
    const auto application = QPointer<QCoreApplication>(QCoreApplication::instance());
    std::thread([owner, application, request, provider = provider_, actor = actor_, cancelled = cancelled_,
                 cache = thumbnail_cache_, fallback] {
        backend::StoryListResult archive;
        backend::StoryListResult active;
        try {
            archive = provider->list_stories(actor, "archive");
        } catch (const std::exception&) {
            archive.error_message = "The archive could not be checked.";
        }
        try {
            active = provider->list_stories(actor, "active");
            std::set<std::string> cursors;
            while (active.ok && !active.next_before.empty() && !cancelled->load()) {
                if (!cursors.insert(active.next_before).second) {
                    active.ok = false;
                    break;
                }
                auto next = provider->list_stories(actor, "active", active.next_before);
                if (!next.ok) {
                    active.ok = false;
                    active.error_message = next.error_message;
                    break;
                }
                active.stories.insert(active.stories.end(), next.stories.begin(), next.stories.end());
                active.next_before = std::move(next.next_before);
            }
            std::set<std::string> identifiers;
            for (const auto& item : active.stories) {
                if (item.id.empty() || item.owner_user_id != actor || !identifiers.insert(item.id).second) {
                    active.ok = false;
                    break;
                }
            }
            if (active.ok) {
                active.stories = stories::ordered_owner_stories(active.stories, actor);
            }
        } catch (const std::exception&) {
            active.ok = false;
            active.error_message = "Recent stories could not be loaded.";
        }
        std::vector<Thumbnail> thumbnails;
        bool failed_previews = false;
        if (active.ok) {
            for (auto item = active.stories.rbegin(); item != active.stories.rend() && thumbnails.size() < 3; ++item) {
                if (cancelled->load()) {
                    return;
                }
                Thumbnail thumbnail{item->id, fallback, {}, false};
                const auto previous = cache.find(item->id);
                if (previous != cache.end()) {
                    thumbnail.image = previous->second;
                    thumbnail.ready = true;
                } else {
                    try {
                        if (item->mime_type == "video/mp4") {
                            auto media = provider->story_media(item->id, false);
                            if (media.ok && media.mime_type == "video/mp4" && !media.contents.empty()) {
                                thumbnail.video = std::move(media.contents);
                            } else {
                                failed_previews = true;
                            }
                        } else {
                            const auto photo = provider->story_photo(item->id, false);
                            const auto image = photo.ok ? decode_recent_thumbnail(photo.contents) : QImage();
                            if (!image.isNull()) {
                                thumbnail.image = image;
                                thumbnail.ready = true;
                            } else {
                                failed_previews = true;
                            }
                        }
                    } catch (const std::exception&) {
                        failed_previews = true;
                    }
                }
                thumbnails.push_back(std::move(thumbnail));
            }
        }
        if (!application || cancelled->load()) {
            return;
        }
        QMetaObject::invokeMethod(application, [owner, request, archive = std::move(archive),
                active = std::move(active), thumbnails = std::move(thumbnails), failed_previews]() mutable {
            if (owner) {
                owner->accept(request, std::move(archive), std::move(active), std::move(thumbnails), failed_previews);
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void ProfileStoryCollectionsController::accept(std::uint64_t generation, backend::StoryListResult archive,
    backend::StoryListResult active, std::vector<Thumbnail> thumbnails, bool failed_previews) {
    if (generation != generation_) {
        return;
    }
    pending_ = false;
    if (!current() || cancelled_->load()) {
        return;
    }
    archive_->setVisible(archive.ok && !archive.stories.empty());
    archive_->setToolTip(QString::fromStdString(archive.error_message));
    archive_error_ = archive.ok ? QString() : QStringLiteral("Story Archive could not be checked.");
    if (active.ok) {
        video_previews_.clear();
        ready_videos_.clear();
        items_ = std::move(active.stories);
        thumbnails_ = std::move(thumbnails);
        thumbnail_cache_.clear();
        for (const auto& thumbnail : thumbnails_) {
            if (thumbnail.ready) {
                thumbnail_cache_.emplace(thumbnail.id, thumbnail.image);
            }
        }
        recent_error_.clear();
        failed_previews_ = failed_previews;
        render_previews();
        start_video_previews();
    } else {
        recent_error_ = "Recent stories could not be loaded.";
    }
    recent_->setVisible(!items_.empty());
    recent_->setToolTip(recent_error_);
    update_status();
    if (std::exchange(refresh_requested_, false)) {
        refresh();
    }
}

void ProfileStoryCollectionsController::render_previews() {
    if (!strip_) {
        return;
    }
    std::vector<QImage> images;
    for (const auto& thumbnail : thumbnails_) {
        images.push_back(thumbnail.image);
    }
    strip_->setPhotos(std::move(images));
}

void ProfileStoryCollectionsController::start_video_previews() {
    const auto request = generation_;
    const auto owner = QPointer<ProfileStoryCollectionsController>(this);
    for (std::size_t index = 0; index < thumbnails_.size(); ++index) {
        auto& thumbnail = thumbnails_[index];
        if (thumbnail.video.empty()) {
            continue;
        }
        const auto id = thumbnail.id;
        NativeCachedVideoPlayer::Callbacks callbacks;
        callbacks.frame = [owner, request, id, index](QImage image, qint64, qint64) {
            if (!owner || owner->generation_ != request || image.isNull()) {
                return;
            }
            if (const auto player = owner->video_previews_.find(id); player != owner->video_previews_.end()) {
                player->second->setPaused(true);
            }
            if (!owner->current() || index >= owner->thumbnails_.size() || owner->thumbnails_[index].id != id) {
                return;
            }
            image = image.scaled(96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            owner->thumbnails_[index].image = image;
            owner->thumbnails_[index].ready = true;
            owner->thumbnail_cache_[id] = std::move(image);
            owner->ready_videos_.insert(id);
            owner->render_previews();
        };
        callbacks.error = [owner, request, id](const QString&) {
            if (owner && owner->current() && owner->generation_ == request && !owner->ready_videos_.contains(id)) {
                owner->failed_previews_ = true;
                owner->update_status();
            }
        };
        auto content = files::PreparedFileContent::fromBytes(QByteArray::fromStdString(thumbnail.video));
        thumbnail.video.clear();
        video_previews_.emplace(id, std::make_unique<NativeCachedVideoPlayer>(std::move(content),
            QStringLiteral("story.mp4"), this, std::move(callbacks), true, true));
        video_previews_.at(id)->setPaused(!page_->isVisible() || ready_videos_.contains(id));
    }
}

void ProfileStoryCollectionsController::update_status() {
    if (!errors_ || !status_ || !retry_) {
        return;
    }
    QStringList messages;
    if (!archive_error_.isEmpty()) {
        messages.push_back(archive_error_);
    }
    if (!recent_error_.isEmpty()) {
        messages.push_back(recent_error_);
    }
    if (failed_previews_) {
        messages.push_back("Some Story previews could not be loaded.");
    }
    status_->setText(messages.join(' '));
    status_->setStyleSheet(QString("background:transparent;color:%1;font-size:13px;")
        .arg(native_theme_color("windowSubTextFg", QColor("#999999")).name()));
    retry_->setEnabled(!pending_);
    errors_->setVisible(!messages.empty());
}
} // namespace telegram_like::client::app_desktop
