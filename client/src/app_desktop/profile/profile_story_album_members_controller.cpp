#include "app_desktop/profile/profile_story_album_members_controller.h"

#include "app_desktop/desktop_profile_header.h"
#include "app_desktop/profile/profile_story_media.h"
#include "app_desktop/profile/profile_story_video_thumbnails.h"

#include <QApplication>
#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <algorithm>
#include <thread>
#include <utility>

namespace telegram_like::client::app_desktop {

ProfileStoryAlbumMembersController::ProfileStoryAlbumMembersController(QDialog* dialog,
    NativeStoriesPhotoGrid* grid, QLabel* empty, QLabel* error, QPushButton* more, QPushButton* save,
    std::shared_ptr<backend::ChatBackend> provider, std::string actor, std::vector<std::string> initial,
    std::function<bool()> context_valid, std::function<bool()> interaction_valid,
    ProfileStoryAlbumsController::SaveMembers submit)
    : QObject(dialog), dialog_(dialog), grid_(grid), empty_(empty), error_(error), more_(more), save_(save),
      provider_(std::move(provider)), actor_(std::move(actor)), initial_(std::move(initial)),
      selected_(initial_.begin(), initial_.end()), context_valid_(std::move(context_valid)),
      interaction_valid_(std::move(interaction_valid)), submit_(std::move(submit)) {
    setObjectName("projectStoryAlbumMembersController");
    video_thumbnails_ = new ProfileStoryVideoThumbnails(this, provider_, [this] { return valid(); });
    grid_->setSelectionInteractionEnabled(true);
    grid_->setSelection({}, true, false);
    grid_->photoActivated = [this](int index) {
        if (!valid() || !interaction_valid_() || pending_ || submitting_ || failed_
            || index < 0 || index >= static_cast<int>(stories_.size())) {
            return;
        }
        range_base_.reset();
        auto ids = selected_;
        const auto& id = stories_[index].id;
        if (!ids.erase(id)) {
            ids.insert(id);
        }
        select(std::move(ids));
    };
    grid_->selectionRangeChanged = [this](int from, int to, bool selected, NativeStoryGridRangePhase phase) {
        if (!valid() || !interaction_valid_() || pending_ || submitting_ || failed_) {
            return;
        }
        if (!range_base_) {
            range_base_ = selected_;
        }
        auto ids = *range_base_;
        if (phase != NativeStoryGridRangePhase::Cancel) {
            for (int index = std::max(0, std::min(from, to));
                 index <= std::max(from, to) && index < static_cast<int>(stories_.size()); ++index) {
                if (selected) {
                    ids.insert(stories_[index].id);
                } else {
                    ids.erase(stories_[index].id);
                }
            }
        }
        if (phase != NativeStoryGridRangePhase::Preview) {
            range_base_.reset();
        }
        select(std::move(ids));
    };
    grid_->selectionCancelled = [this] {
        if (valid() && interaction_valid_() && !submitting_) {
            dialog_->reject();
        }
    };
    connect(dialog, &QDialog::finished, this, [this] {
        closed_ = true;
        video_thumbnails_->cancel();
    });
    connect(more, &QPushButton::clicked, this, [this] {
        if (valid() && interaction_valid_()) {
            load();
        }
    });
    connect(save, &QPushButton::clicked, this, [this] { this->submit(); });
    render();
}

bool ProfileStoryAlbumMembersController::valid() const {
    return !closed_ && dialog_ && grid_ && context_valid_();
}

bool ProfileStoryAlbumMembersController::pending() const {
    return pending_ || submitting_ || (video_thumbnails_ && video_thumbnails_->pending());
}

void ProfileStoryAlbumMembersController::refresh() {
    if (valid() && !pending_ && !submitting_) {
        load();
    }
}

void ProfileStoryAlbumMembersController::load() {
    if (!valid() || pending_ || submitting_ || (loaded_ && next_before_.empty() && !failed_)) {
        return;
    }
    pending_ = true;
    message_.clear();
    render();
    const auto cursor = next_before_;
    const auto photo_fallback = story_placeholder(false);
    const auto video_fallback = story_placeholder(true);
    const QPointer<ProfileStoryAlbumMembersController> owner(this);
    std::thread([owner, provider = provider_, actor = actor_, cursor, photo_fallback, video_fallback] {
        auto result = provider->list_stories(actor, "album_candidates", cursor);
        std::set<std::string> ids;
        bool canonical = result.ok && result.stories.size() <= 50;
        std::optional<std::pair<long long, std::string>> previous;
        for (const auto& story : result.stories) {
            const auto key = std::make_pair(story.created_at_ms, story.id);
            canonical = canonical && story.owner_user_id == actor && !story.id.empty()
                && ids.insert(story.id).second && (!previous || key < *previous);
            previous = key;
        }
        if (!result.next_before.empty()) {
            canonical = canonical && !result.stories.empty() && result.next_before != cursor;
            if (!result.stories.empty()) {
                const auto& last = result.stories.back();
                canonical = canonical && result.next_before == std::to_string(last.created_at_ms) + "." + last.id;
            }
        }
        std::vector<QImage> photos;
        bool failed_media = false;
        if (canonical) {
            for (const auto& story : result.stories) {
                if (story.mime_type == "video/mp4") {
                    photos.push_back(video_fallback);
                    continue;
                }
                const auto media = provider->story_photo(story.id, false);
                auto image = media.ok ? decode_thumbnail(media.contents) : QImage{};
                if (image.isNull()) {
                    failed_media = true;
                    image = photo_fallback;
                }
                photos.push_back(std::move(image));
            }
        }
        QMetaObject::invokeMethod(qApp,
            [owner, cursor, result = std::move(result), photos = std::move(photos), canonical, failed_media]() mutable {
                if (!owner || !owner->valid()) {
                    return;
                }
                owner->pending_ = false;
                bool valid = canonical && !owner->cursors_.contains(result.next_before);
                std::set<std::string> ids;
                for (const auto& story : owner->stories_) {
                    ids.insert(story.id);
                }
                for (const auto& story : result.stories) {
                    valid = valid && ids.insert(story.id).second;
                }
                if (!owner->stories_.empty() && !result.stories.empty()) {
                    const auto& previous = owner->stories_.back();
                    const auto& next = result.stories.front();
                    valid = valid && std::make_pair(next.created_at_ms, next.id)
                        < std::make_pair(previous.created_at_ms, previous.id);
                }
                // Reject a complete malformed page; no partial rows become selectable.
                if (!valid || failed_media) {
                    owner->failed_ = true;
                    owner->message_ = !valid ? "Stories could not be loaded. Retry."
                        : "Some previews could not be loaded. Retry.";
                    owner->render();
                    return;
                }
                if (!cursor.empty()) {
                    owner->cursors_.insert(cursor);
                }
                owner->stories_.insert(owner->stories_.end(), result.stories.begin(), result.stories.end());
                owner->photos_.insert(owner->photos_.end(), photos.begin(), photos.end());
                owner->next_before_ = std::move(result.next_before);
                owner->loaded_ = true;
                owner->failed_ = false;
                owner->grid_->setPhotos(owner->photos_, std::vector<bool>(owner->photos_.size(), true));
                std::vector<bool> hidden;
                for (const auto& story : owner->stories_) {
                    hidden.push_back(!story.on_profile);
                }
                owner->grid_->setDecorations(std::move(hidden));
                owner->render();
                owner->video_durations_.assign(owner->stories_.size(), std::nullopt);
                owner->video_thumbnails_->sync(owner->actor_, owner->stories_,
                    [owner](const std::string& id, const QImage& image, qint64 seconds) {
                        if (!owner || !owner->valid()) {
                            return;
                        }
                        const auto found = std::find_if(owner->stories_.begin(), owner->stories_.end(),
                            [&](const auto& story) { return story.id == id; });
                        if (found == owner->stories_.end()) {
                            return;
                        }
                        const auto index = static_cast<std::size_t>(found - owner->stories_.begin());
                        owner->photos_[index] = image;
                        owner->video_durations_[index] = seconds;
                        owner->grid_->setPhoto(static_cast<int>(index), image);
                        owner->grid_->setVideoDurations(owner->video_durations_);
                    });
                owner->dialog_->resize(364, std::clamp(48 + owner->grid_->heightForWidth(364) + 66, 220, 700));
            }, Qt::QueuedConnection);
    }).detach();
}

void ProfileStoryAlbumMembersController::select(std::set<std::string> ids) {
    if (ids.size() > 100) {
        message_ = "You can add up to 100 stories to an album.";
    } else {
        selected_ = std::move(ids);
        message_.clear();
    }
    render();
}

std::vector<std::string> ProfileStoryAlbumMembersController::ordered_selection() const {
    std::vector<std::string> ids;
    std::set<std::string> remaining = selected_;
    // Keep original members, including those on pages not loaded yet, in stored order.
    for (const auto& id : initial_) {
        if (remaining.erase(id)) {
            ids.push_back(id);
        }
    }
    for (const auto& story : stories_) {
        if (remaining.erase(story.id)) {
            ids.push_back(story.id);
        }
    }
    return ids;
}

void ProfileStoryAlbumMembersController::render() {
    std::vector<bool> flags;
    for (const auto& story : stories_) {
        flags.push_back(selected_.contains(story.id));
    }
    grid_->setSelection(std::move(flags), true, false);
    grid_->setEnabled(!pending_ && !submitting_ && !failed_);
    grid_->setVisible(!stories_.empty());
    empty_->setText(loaded_ ? "Your stories will be here." : "Loading...");
    empty_->setVisible(stories_.empty() && !failed_);
    error_->setText(message_);
    error_->setVisible(!message_.isEmpty());
    more_->setText(failed_ ? "Retry" : "Show more");
    more_->setVisible(failed_ || (loaded_ && !next_before_.empty()));
    more_->setEnabled(!pending_ && !submitting_);
    const std::set<std::string> original(initial_.begin(), initial_.end());
    const bool removed = std::any_of(original.begin(), original.end(),
        [&](const auto& id) { return !selected_.contains(id); });
    const bool added = std::any_of(selected_.begin(), selected_.end(),
        [&](const auto& id) { return !original.contains(id); });
    save_->setText(added && !removed ? "Add Stories" : "Save");
    save_->setEnabled(loaded_ && !pending_ && !submitting_ && !failed_ && selected_.size() <= 100);
    dialog_->setProperty("projectStoryAlbumSubmitting", submitting_);
    dialog_->setProperty("projectStoryAlbumCandidatesLoaded", loaded_);
    dialog_->setProperty("projectStoryAlbumCandidateCount", static_cast<int>(stories_.size()));
    dialog_->setProperty("projectStoryAlbumSelectedCount", static_cast<int>(selected_.size()));
}

void ProfileStoryAlbumMembersController::submit() {
    if (!valid() || !interaction_valid_() || pending_ || submitting_ || failed_ || !loaded_
        || selected_.size() > 100 || range_base_) {
        return;
    }
    auto ids = ordered_selection();
    if (ids == initial_) {
        dialog_->accept();
        return;
    }
    submitting_ = true;
    render();
    const QPointer<ProfileStoryAlbumMembersController> owner(this);
    submit_(std::move(ids), [owner](QString error) {
        if (!owner || !owner->valid()) {
            return;
        }
        owner->submitting_ = false;
        owner->message_ = std::move(error);
        owner->render();
        if (owner->message_.isEmpty()) {
            owner->dialog_->accept();
        }
    });
}

} // namespace telegram_like::client::app_desktop
