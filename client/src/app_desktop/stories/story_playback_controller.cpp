#include "app_desktop/stories/story_playback_controller.h"
#include "stories/story_state.h"

#include <QCoreApplication>

#include <algorithm>
#include <stdexcept>
#include <set>
#include <thread>
#include <tuple>

namespace telegram_like::client::app_desktop {
namespace {
NativeStoryPhoto placeholder(const backend::StoryItem& item) {
    NativeStoryPhoto result;
    result.id = QString::fromStdString(item.id);
    result.posted = QDateTime::fromMSecsSinceEpoch(item.created_at_ms);
    result.caption.text = QString::fromStdString(item.caption);
    if (item.view_count >= 0) {
        result.views = item.view_count;
    }
    result.load = NativeStoryLoadState::Loading;
    if (item.mime_type == "video/mp4") {
        result.video = NativeStoryVideo({}, false);
    }
    return result;
}

bool same_story(const backend::StoryItem& left, const backend::StoryItem& right) {
    return std::tie(left.id, left.owner_user_id, left.caption, left.created_at_ms, left.expires_at_ms,
                    left.on_profile, left.viewed, left.read, left.view_count, left.liked,
                    left.like_count, left.mime_type, left.publication_order) ==
           std::tie(right.id, right.owner_user_id, right.caption, right.created_at_ms, right.expires_at_ms,
                    right.on_profile, right.viewed, right.read, right.view_count, right.liked,
                    right.like_count, right.mime_type, right.publication_order);
}
}  // namespace

StoryPlaybackController::StoryPlaybackController(
    QWidget* parent, std::shared_ptr<backend::ChatBackend> provider, std::string actor,
    std::vector<backend::StoryItem> items, const std::string& selected_id, QImage avatar,
    std::function<bool()> valid, Source source)
    : StoryPlaybackController(parent, std::move(provider), std::move(actor), std::move(items), selected_id,
          std::move(avatar), std::move(valid), std::move(source), Order::Publication) {
}

StoryPlaybackController::StoryPlaybackController(
    QWidget* parent, std::shared_ptr<backend::ChatBackend> provider, std::string actor,
    std::vector<backend::StoryItem> items, const std::string& selected_id, QImage avatar,
    std::function<bool()> valid, Source source, Order order)
    : QObject(parent), provider_(std::move(provider)), actor_(std::move(actor)),
      valid_(std::move(valid)), source_(std::move(source)), order_(order) {
    if (!provider_ || items.empty()) {
        throw std::invalid_argument("Story playback requires an authorized source");
    }
    owner_ = items.front().owner_user_id;
    items_ = normalize_source(items);
    if (items_.empty()) {
        throw std::invalid_argument("Story playback requires valid owner items");
    }
    source_items_ = items_;
    std::vector<NativeStoryPhoto> photos;
    int index = 0;
    for (const auto& item : items_) {
        if (item.id == selected_id) {
            index = static_cast<int>(photos.size());
        }
        photos.push_back(placeholder(item));
    }
    viewer_ = new NativeStoriesPhotoViewer(std::move(photos), index, std::move(avatar), parent);
    viewer_->contextValid = valid_;
    viewer_->selectionChanged = [this] {
        if (!publishing_) {
            selected();
        }
    };
    viewer_->navigation_starting = [this](int delta) {
        if (delta > 0) {
            if (const auto item = current_story()) {
                acknowledge(item->id, viewer_->playback_position_ms() > 200);
            }
        }
    };
    viewer_->playbackError = [this] { retry_current(); };
    clock_.start();
    timer_.setInterval(20);
    connect(&timer_, &QTimer::timeout, this, [this] { poll(); });
    timer_.start();
    selected();
}

std::optional<backend::StoryItem> StoryPlaybackController::current_story() const {
    if (viewer_ && !viewer_->closed()) {
        const auto id = viewer_->currentPhoto().id.toStdString();
        const auto found = std::find_if(items_.begin(), items_.end(), [&](const auto& item) {
            return item.id == id;
        });
        if (found != items_.end()) {
            return *found;
        }
    }
    return std::nullopt;
}

QString StoryPlaybackController::error_message() const {
    if (const auto item = current_story()) {
        const auto found = media_.find(item->id);
        if (found != media_.end() && !found->second.error.isEmpty()) {
            return found->second.error;
        }
        if (!receipts_supported_) {
            return QStringLiteral("Read receipts are unavailable for this backend.");
        }
        if (const auto receipt = receipts_.find(item->id); receipt != receipts_.end()) {
            return receipt->second.error;
        }
    }
    return {};
}

void StoryPlaybackController::notify() {
    if (changed) {
        changed();
    }
}

void StoryPlaybackController::selected() {
    if (!viewer_ || viewer_->closed() || !valid_()) {
        return;
    }
    const auto index = viewer_->currentIndex();
    std::erase_if(media_, [&](const auto& entry) {
        for (int offset = -1; offset <= 1; ++offset) {
            const auto nearby = index + offset;
            if (nearby >= 0 && nearby < static_cast<int>(items_.size()) &&
                items_[nearby].id == entry.first) {
                return false;
            }
        }
        return true;
    });
    load_media();
    notify();
}

void StoryPlaybackController::publish() {
    if (!viewer_ || viewer_->closed() || !valid_()) {
        return;
    }
    std::vector<NativeStoryPhoto> photos;
    for (const auto& item : items_) {
        auto photo = placeholder(item);
        if (const auto found = media_.find(item.id); found != media_.end()) {
            photo.image = found->second.photo.image;
            photo.video = found->second.photo.video;
            photo.load = found->second.photo.load;
        }
        photos.push_back(std::move(photo));
    }
    publishing_ = true;
    viewer_->replacePhotos(std::move(photos));
    publishing_ = false;
    selected();
}

void StoryPlaybackController::load_media() {
    if (!viewer_ || viewer_->closed() || !valid_()) {
        return;
    }
    const auto selected_index = viewer_->currentIndex();
    for (const int offset : {0, 1, -1}) {
        const auto index = selected_index + offset;
        if (index < 0 || index >= static_cast<int>(items_.size()) || media_requests_ >= 2) {
            continue;
        }
        const auto item = items_[index];
        auto [found, inserted] = media_.try_emplace(item.id);
        auto& media = found->second;
        if (inserted) {
            media.photo = placeholder(item);
        }
        if (media.pending || media.photo.load == NativeStoryLoadState::Ready || !media.error.isEmpty()) {
            continue;
        }
        media.pending = true;
        media.request = ++request_;
        ++media_requests_;
        const auto token = media.request;
        const QPointer<StoryPlaybackController> guard(this);
        const QPointer<QObject> application(QCoreApplication::instance());
        std::thread([guard, application, provider = provider_, item, token] {
            backend::StoryMediaResult result;
            try {
                if (item.mime_type == "video/mp4") {
                    result = provider->story_media(item.id, false);
                } else {
                    static_cast<backend::StoryPhotoResult&>(result) = provider->story_photo(item.id, false);
                }
            } catch (const std::exception&) {
                result.error_message = "Could not load this story. Try again.";
            }
            if (!application) {
                return;
            }
            QMetaObject::invokeMethod(application, [guard, item, token, result = std::move(result)] {
                if (!guard) {
                    return;
                }
                --guard->media_requests_;
                if (!guard->viewer_ || guard->viewer_->closed() || !guard->valid_()) {
                    return;
                }
                const auto found = guard->media_.find(item.id);
                if (found == guard->media_.end() || found->second.request != token) {
                    guard->load_media();
                    return;
                }
                auto& media = found->second;
                media.pending = false;
                if (result.ok && item.mime_type == "video/mp4" && result.mime_type == "video/mp4") {
                    auto content = NativeStoryVideoAsset::Content::fromBytes(QByteArray::fromStdString(result.contents));
                    media.photo.video = NativeStoryVideo(
                        std::make_shared<const NativeStoryVideoAsset>(std::move(content), QStringLiteral("story.mp4")), false);
                } else if (result.ok && item.mime_type != "video/mp4") {
                    media.photo.image = QImage::fromData(QByteArray::fromStdString(result.contents), "PNG");
                }
                const bool ready = result.ok && (item.mime_type == "video/mp4"
                    ? media.photo.video && media.photo.video->cached : !media.photo.image.isNull());
                media.photo.load = ready ? NativeStoryLoadState::Ready : NativeStoryLoadState::Stopped;
                media.error = ready ? QString() : result.error_message.empty()
                    ? QStringLiteral("Could not load this story. Try again.") : QString::fromStdString(result.error_message);
                guard->publish();
            }, Qt::QueuedConnection);
        }).detach();
    }
}

void StoryPlaybackController::retry_current() {
    if (const auto item = current_story(); item && valid_()) {
        const auto found = media_.find(item->id);
        if (found != media_.end() && !found->second.pending) {
            media_.erase(found);
            publish();
        }
    }
}

void StoryPlaybackController::update_story(const backend::StoryItem& story) {
    const auto found = std::find_if(items_.begin(), items_.end(), [&](const auto& item) {
        return item.id == story.id && item.owner_user_id == story.owner_user_id;
    });
    if (found != items_.end()) {
        *found = story;
        publish();
    }
}

void StoryPlaybackController::acknowledge(const std::string& id, bool record_view) {
    if (!valid_() || !receipts_supported_) {
        return;
    }
    const auto item = std::find_if(items_.begin(), items_.end(), [&](const auto& value) { return value.id == id; });
    if (item == items_.end() || item->owner_user_id == actor_) {
        return;
    }
    auto& receipt = receipts_[id];
    receipt.wants_view = receipt.wants_view || record_view;
    receipt.read = receipt.read || stories::story_is_read(*item);
    receipt.viewed = receipt.viewed || item->viewed;
    if (receipt.read && (!receipt.wants_view || receipt.viewed)) {
        const bool changed = receipt.retry_at_ms || !receipt.error.isEmpty();
        receipt.retry_at_ms = 0;
        receipt.error.clear();
        if (changed) {
            notify();
        }
        return;
    }
    if (receipt.pending || receipt.retry_at_ms > clock_.elapsed()) {
        return;
    }
    receipt.pending = true;
    const auto view = receipt.wants_view;
    const QPointer<StoryPlaybackController> guard(this);
    const QPointer<QObject> application(QCoreApplication::instance());
    std::thread([guard, application, provider = provider_, id, view] {
        backend::StoryResult result;
        try {
            result = provider->mark_story_read(id, view);
        } catch (const std::exception&) {
            result.error_message = "Could not update this story's read state.";
        }
        if (!application) {
            return;
        }
        QMetaObject::invokeMethod(application, [guard, id, result = std::move(result)] {
            if (!guard || !guard->valid_() || !guard->viewer_ || guard->viewer_->closed()) {
                return;
            }
            auto& receipt = guard->receipts_[id];
            receipt.pending = false;
            if (!result.ok) {
                guard->receipts_supported_ = result.error_code != "unsupported_message_type";
                receipt.retry_at_ms = guard->clock_.elapsed() + 1500;
                receipt.error = guard->receipts_supported_
                    ? QStringLiteral("Could not update this story's read state. Retrying…")
                    : QStringLiteral("Read receipts are unavailable for this backend.");
                guard->notify();
                return;
            }
            receipt.read = true;
            receipt.viewed = receipt.viewed || result.story.viewed;
            receipt.retry_at_ms = 0;
            receipt.error.clear();
            for (auto& item : guard->items_) {
                if (item.id == id) {
                    item.read = item.read || result.story.read;
                    item.viewed = item.viewed || result.story.viewed;
                    break;
                }
            }
            guard->publish();
            guard->acknowledge(id, receipt.wants_view);
        }, Qt::QueuedConnection);
    }).detach();
}

std::vector<backend::StoryItem> StoryPlaybackController::normalize_source(
    const std::vector<backend::StoryItem>& items) const {
    if (order_ == Order::Publication) {
        return stories::ordered_owner_stories(items, owner_);
    }
    std::set<std::string> ids;
    for (const auto& item : items) {
        if (owner_.empty() || item.id.empty() || item.owner_user_id != owner_ || !ids.insert(item.id).second) {
            return {};
        }
    }
    return items;
}

void StoryPlaybackController::sync_source() {
    if (!source_) {
        return;
    }
    auto next = normalize_source(source_());
    if (next.empty()) {
        viewer_->close();
        return;
    }
    if (next.size() == source_items_.size() && std::equal(next.begin(), next.end(), source_items_.begin(), same_story)) {
        return;
    }
    source_items_ = next;
    for (auto& item : next) {
        if (const auto receipt = receipts_.find(item.id); receipt != receipts_.end()) {
            receipt->second.read = receipt->second.read || stories::story_is_read(item);
            receipt->second.viewed = receipt->second.viewed || item.viewed;
            if (receipt->second.read && (!receipt->second.wants_view || receipt->second.viewed)) {
                receipt->second.retry_at_ms = 0;
                receipt->second.error.clear();
            }
            item.read = item.read || receipt->second.read;
            item.viewed = item.viewed || receipt->second.viewed;
        }
    }
    items_ = std::move(next);
    publish();
}

void StoryPlaybackController::poll() {
    if (!viewer_ || viewer_->closed()) {
        timer_.stop();
        return;
    }
    if (!valid_()) {
        viewer_->close();
        return;
    }
    if (clock_.elapsed() >= source_check_at_ms_) {
        source_check_at_ms_ = clock_.elapsed() + 200;
        sync_source();
    }
    const bool ready = viewer_ && !viewer_->closed() && viewer_->imageReady();
    if (media_ready_ != ready) {
        media_ready_ = ready;
        notify();
    }
    if (const auto item = current_story(); item && viewer_->imageReady() &&
        viewer_->playback_position_ms() > 200) {
        acknowledge(item->id, true);
    }
    for (const auto& [id, receipt] : receipts_) {
        if (!receipt.pending && receipt.retry_at_ms && receipt.retry_at_ms <= clock_.elapsed()) {
            acknowledge(id, receipt.wants_view);
        }
    }
}
}  // namespace telegram_like::client::app_desktop
