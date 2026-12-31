#include "app_desktop/profile/profile_stories_controller.h"

#include "app_desktop/profile/profile_story_media.h"
#include "app_desktop/profile/profile_story_video_thumbnails.h"
#include "app_desktop/desktop_profile_header.h"
#include "app_desktop/desktop_widgets.h"

#include <QApplication>
#include <QDialog>
#include <QEvent>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <iterator>
#include <set>
#include <thread>

namespace telegram_like::client::app_desktop {
ProfileStoriesController::ProfileStoriesController(QDialog* page,
    std::shared_ptr<backend::ChatBackend> provider, std::string actor,
    std::function<bool()> context_valid)
    : ProfileStoriesController(page, std::move(provider), std::move(actor),
          std::move(context_valid), Collection::Profile) {
}

ProfileStoriesController::ProfileStoriesController(QDialog* page,
    std::shared_ptr<backend::ChatBackend> provider, std::string actor,
    std::function<bool()> context_valid, Collection collection, std::string owner)
    : QObject(page), page_(page), provider_(std::move(provider)), actor_(std::move(actor)),
      owner_(owner.empty() ? actor_ : std::move(owner)),
      context_valid_(std::move(context_valid)), collection_(collection) {
    setObjectName("projectProfileStoriesController");
    section_ = page->findChild<QWidget*>("profileModalStories");
    album_empty_ = page->findChild<QWidget*>("storyAlbumEmpty");
    grid_ = dynamic_cast<NativeStoriesPhotoGrid*>(page->findChild<QWidget*>("profileModalStoriesGrid"));
    status_ = page->findChild<QLabel*>("profileModalStoriesEmpty");
    scroll_ = collection_ == Collection::Archive ? page->findChild<QScrollArea*>()
                                               : page->findChild<QScrollArea*>("profileModalScroll");
    if (!section_ || !grid_ || !status_) {
        return;
    }
    video_thumbnails_ = new ProfileStoryVideoThumbnails(this, provider_, [this] {
        return page_ && page_->isVisible() && grid_ && context_valid_();
    });
    connect(page, &QDialog::finished, this, [this] { video_thumbnails_->cancel(); });
    section_->setMinimumHeight(77);
    section_->setMaximumHeight(QWIDGETSIZE_MAX);
    section_->installEventFilter(this);
    page_->installEventFilter(this);
    more_ = new QPushButton("Show more", section_);
    more_->setObjectName("profileStoriesMore");
    more_->setAutoDefault(false);
    more_->hide();
    auto* layout = qobject_cast<QVBoxLayout*>(section_->layout());
    layout->insertWidget(layout->count() - 1, more_, 0, Qt::AlignHCenter);
    connect(more_, &QPushButton::clicked, this, [this] { load(retry_append_); });
    auto* cover = page->findChild<QWidget*>("profileModalHero");
    if (!cover) {
        if (auto* title = page->findChild<QWidget*>("nativeSettingsHeaderTitle")) {
            cover = title->parentWidget();
        }
    }
    if (cover) {
        selection_bar_ = new NativeStorySelectionBar(collection_ == Collection::Archive, cover);
        selection_bar_->actionTriggered = [this](NativeStorySelectionAction action) {
            if (!can_manage()) {
                return;
            }
            if (action == NativeStorySelectionAction::Clear) {
                set_selection({});
            } else if (action == NativeStorySelectionAction::Pin || action == NativeStorySelectionAction::Unpin) {
                request_management(action == NativeStorySelectionAction::Pin
                    ? backend::StoryManageOperation::PinToTop : backend::StoryManageOperation::UnpinFromTop,
                    std::vector<std::string>(selected_ids_.begin(), selected_ids_.end()));
            } else if (action == NativeStorySelectionAction::PostProfile) {
                request_management(backend::StoryManageOperation::AddToProfile,
                    std::vector<std::string>(selected_ids_.begin(), selected_ids_.end()));
            } else if (action == NativeStorySelectionAction::Delete || action == NativeStorySelectionAction::Archive) {
                request_management(action == NativeStorySelectionAction::Delete
                    ? backend::StoryManageOperation::Delete : backend::StoryManageOperation::RemoveFromProfile,
                    std::vector<std::string>(selected_ids_.begin(), selected_ids_.end()));
            }
        };
    }
    grid_->setSelectionInteractionEnabled(owner_ == actor_);
    grid_->contextMenuRequested = [this](int index, QPoint position) { show_menu(index, position); };
    grid_->selectionCancelled = [this] {
        if (can_manage()) {
            set_selection({});
        }
    };
    grid_->selectionRangeChanged = [this](int from, int to, bool selected, NativeStoryGridRangePhase phase) {
        select_range(from, to, selected, phase);
    };
    grid_->photoActivated = [this](int index) {
        if (!context_valid_() || !page_->isVisible() || index < 0 || index >= static_cast<int>(stories_.size())) {
            return;
        }
        if (!selected_ids_.empty()) {
            if (can_manage()) {
                auto selected = selected_ids_;
                if (!selected.erase(stories_[index].id) && selected.size() < 100) {
                    selected.insert(stories_[index].id);
                }
                set_selection(std::move(selected));
            }
        } else if (!management_pending_ && open_story) {
            open_story(stories_[index]);
        }
    };
    auto* timer = new QTimer(this);
    timer->setInterval(15000);
    connect(timer, &QTimer::timeout, this, [this] {
        if (!context_valid_()) {
            video_thumbnails_->cancel();
            selected_ids_.clear();
            range_base_.reset();
            if (selection_bar_) {
                selection_bar_->hide();
            }
            grid_->setPhotos({});
            grid_->hide();
            status_->clear();
            more_->hide();
            return;
        }
        if (page_->isVisible() && !pending_ && !management_pending_) {
            refresh();
        }
    });
    timer->start();
    QTimer::singleShot(0, this, [this] { refresh(); });
}

void ProfileStoriesController::select_album(std::string album_id) {
    if (collection_ != Collection::Profile || management_pending_ || !context_valid_()
        || album_id_ == album_id) {
        return;
    }
    album_id_ = std::move(album_id);
    set_empty_album_visible(false);
    video_thumbnails_->cancel();
    ++source_generation_;
    stories_.clear();
    photos_.clear();
    next_before_.clear();
    selected_ids_.clear();
    range_base_.reset();
    grid_->setPhotos({});
    grid_->hide();
    grid_->setSelectionInteractionEnabled(owner_ == actor_ && album_id_.empty());
    status_->setText("Loading...");
    status_->show();
    more_->hide();
    refresh_selection(false);
    refresh();
}

void ProfileStoriesController::refresh() {
    if (pending_ || management_pending_) {
        refresh_requested_ = true;
        return;
    }
    load(false);
}

std::vector<backend::StoryItem> ProfileStoriesController::stories_snapshot() const {
    return context_valid_() ? stories_ : std::vector<backend::StoryItem>{};
}

bool ProfileStoriesController::belongs_to_collection(const backend::StoryItem& item) const {
    return item.owner_user_id == owner_
        && (owner_ == actor_ ? !album_id_.empty() || collection_ == Collection::Archive || item.on_profile
                            : collection_ == Collection::Profile && item.on_profile);
}

bool ProfileStoriesController::can_manage() const {
    return owner_ == actor_ && page_ && grid_ && selection_bar_ && context_valid_() && page_->isVisible()
        && album_id_.empty() && !pending_ && !management_pending_ && static_cast<bool>(manage_stories);
}

void ProfileStoriesController::set_selection(std::set<std::string> ids) {
    std::erase_if(ids, [this](const auto& id) {
        return std::none_of(stories_.begin(), stories_.end(), [&](const auto& item) {
            return item.id == id && belongs_to_collection(item);
        });
    });
    while (ids.size() > 100) {
        ids.erase(std::prev(ids.end()));
    }
    if (ids != selected_ids_) {
        selected_ids_ = std::move(ids);
        ++selection_revision_;
    }
    range_base_.reset();
    refresh_selection();
}

void ProfileStoriesController::refresh_selection(bool animated) {
    if (!grid_ || !selection_bar_) {
        return;
    }
    std::vector<bool> flags;
    for (const auto& story : stories_) {
        flags.push_back(selected_ids_.contains(story.id));
    }
    grid_->setSelection(std::move(flags), !selected_ids_.empty(), animated);
    NativeStorySelectionState state;
    state.count = static_cast<int>(selected_ids_.size());
    state.can_delete = state.can_manage = state.all_in_profile = true;
    state.all_in_profile = std::all_of(stories_.begin(), stories_.end(), [this](const auto& story) {
        return !selected_ids_.contains(story.id) || story.on_profile;
    });
    state.can_toggle_pin = state.all_in_profile && pin_limit_ > 0;
    state.any_pinned = std::any_of(stories_.begin(), stories_.end(), [this](const auto& story) {
        return selected_ids_.contains(story.id) && story.pinned_to_top;
    });
    selection_bar_->setState(state, animated);
    selection_bar_->setEnabled(can_manage());
}

void ProfileStoriesController::select_range(int from, int to, bool selected, NativeStoryGridRangePhase phase) {
    if (phase == NativeStoryGridRangePhase::Cancel) {
        range_base_.reset();
        refresh_selection();
        return;
    }
    if (!can_manage() || from < 0 || to < 0 || from >= static_cast<int>(stories_.size())
        || to >= static_cast<int>(stories_.size())) {
        return;
    }
    if (!range_base_) {
        range_base_ = selected_ids_;
    }
    auto selection = *range_base_;
    for (int index = std::min(from, to); index <= std::max(from, to); ++index) {
        if (selected && selection.size() < 100) {
            selection.insert(stories_[index].id);
        } else if (!selected) {
            selection.erase(stories_[index].id);
        }
    }
    if (phase == NativeStoryGridRangePhase::Commit) {
        set_selection(std::move(selection));
    } else {
        std::vector<bool> flags;
        for (const auto& story : stories_) {
            flags.push_back(selection.contains(story.id));
        }
        grid_->setSelection(std::move(flags), !selection.empty() || !range_base_->empty());
    }
}

void ProfileStoriesController::show_menu(int index, QPoint position) {
    if (!can_manage() || !configure_menu || !add_menu_action || index < 0
        || index >= static_cast<int>(stories_.size())) {
        return;
    }
    const auto id = stories_[index].id;
    const bool over_selected = selected_ids_.contains(id);
    const std::vector<std::string> targets = over_selected
        ? std::vector<std::string>(selected_ids_.begin(), selected_ids_.end()) : std::vector<std::string>{id};
    const auto revision = selection_revision_;
    const QPointer<ProfileStoriesController> owner(this);
    const auto current = [owner, revision] {
        return owner && owner->can_manage() && owner->selection_revision_ == revision;
    };
    auto* menu = new QMenu(page_);
    menu->setObjectName("storyGridContextMenu");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    configure_menu(menu);
    if (selected_ids_.empty() || over_selected) {
        const bool all_in_profile = std::all_of(stories_.begin(), stories_.end(), [&](const auto& story) {
            return std::find(targets.begin(), targets.end(), story.id) == targets.end() || story.on_profile;
        });
        const auto add_membership_action = [&] {
            add_menu_action(menu, all_in_profile ? (over_selected ? "Archive" : "Archive Story") : "Post to Profile",
                all_in_profile ? "archive" : "story_save", [owner, current, targets, all_in_profile] {
                    if (current()) {
                        owner->request_management(all_in_profile ? backend::StoryManageOperation::RemoveFromProfile
                                                                : backend::StoryManageOperation::AddToProfile, targets);
                    }
                });
        };
        if (collection_ == Collection::Archive) {
            add_membership_action();
        }
        if (all_in_profile && pin_limit_ > 0) {
            const bool unpin = std::any_of(stories_.begin(), stories_.end(), [&](const auto& story) {
                return story.pinned_to_top && std::find(targets.begin(), targets.end(), story.id) != targets.end();
            });
            add_menu_action(menu, unpin ? "Unpin" : "Pin", unpin ? "unpin" : "pin",
                [owner, current, targets, unpin] {
                    if (current()) {
                        owner->request_management(unpin ? backend::StoryManageOperation::UnpinFromTop
                            : backend::StoryManageOperation::PinToTop, targets);
                    }
                });
        }
        if (collection_ == Collection::Profile) {
            add_membership_action();
        }
        add_menu_action(menu, over_selected ? "Delete Selected" : "Delete", "delete", [owner, current, targets] {
            if (current()) {
                owner->request_management(backend::StoryManageOperation::Delete, targets);
            }
        });
    }
    add_menu_action(menu, over_selected ? "Clear Selection" : "Select", "header_checklist",
        [owner, current, id, over_selected] {
            if (!current()) {
                return;
            }
            if (over_selected) {
                owner->set_selection({});
            } else if (owner->selected_ids_.size() < 100) {
                auto selected = owner->selected_ids_;
                selected.insert(id);
                owner->set_selection(std::move(selected));
            }
        });
    menu->popup(position);
}

void ProfileStoriesController::request_management(backend::StoryManageOperation operation, std::vector<std::string> ids) {
    if (!can_manage() || ids.empty() || ids.size() > 100 || std::any_of(ids.begin(), ids.end(), [this](const auto& id) {
            return std::none_of(stories_.begin(), stories_.end(), [&](const auto& item) {
                return item.id == id && belongs_to_collection(item);
            });
        })) {
        return;
    }
    const bool all_in_profile = std::all_of(stories_.begin(), stories_.end(), [&](const auto& story) {
        return std::find(ids.begin(), ids.end(), story.id) == ids.end() || story.on_profile;
    });
    using Operation = backend::StoryManageOperation;
    if ((operation == Operation::RemoveFromProfile && !all_in_profile)
        || ((operation == Operation::PinToTop || operation == Operation::UnpinFromTop)
            && (!all_in_profile || pin_limit_ <= 0))) {
        return;
    }
    management_pending_ = true;
    ++selection_revision_;
    refresh_selection();
    grid_->setEnabled(false);
    const QPointer<ProfileStoriesController> owner(this);
    manage_stories(operation, std::move(ids), [owner](bool applied) {
        if (owner) {
            owner->complete_management(applied);
        }
    });
}

void ProfileStoriesController::complete_management(bool applied) {
    management_pending_ = false;
    if (!page_ || !grid_ || !context_valid_()) {
        return;
    }
    grid_->setEnabled(true);
    if (applied) {
        set_selection({});
    }
    refresh_selection();
    if (applied || refresh_requested_) {
        refresh_requested_ = false;
        refresh();
    }
}

void ProfileStoriesController::show_management_error(const std::string& message) {
    if (status_ && context_valid_()) {
        status_->setTextFormat(Qt::PlainText);
        status_->setText(message.empty() ? QStringLiteral("Could not confirm these Story changes. Try again.")
                                        : QString::fromStdString(message));
        status_->show();
        update_geometry();
        const QPointer<ProfileStoriesController> owner(this);
        QTimer::singleShot(0, this, [owner] {
            if (!owner || !owner->page_ || !owner->status_ || !owner->context_valid_()) {
                return;
            }
            if (owner->scroll_) {
                owner->scroll_->ensureWidgetVisible(owner->status_, 0, 8);
            }
        });
    }
}

bool ProfileStoriesController::eventFilter(QObject* watched, QEvent* event) {
    if (watched == section_ && event->type() == QEvent::Resize) {
        update_geometry();
    }
    if (watched == page_ && event->type() == QEvent::Show) {
        QTimer::singleShot(0, this, [this] {
            if (context_valid_()) {
                refresh_selection(false);
            }
        });
    }
    return QObject::eventFilter(watched, event);
}

void ProfileStoriesController::set_empty_album_visible(bool visible) {
    if (album_empty_) {
        album_empty_->setVisible(visible);
        if (auto* layout = qobject_cast<QVBoxLayout*>(section_->layout())) {
            layout->setContentsMargins(12, 24, 12, visible ? 24 : 0);
        }
        if (visible) {
            status_->hide();
        }
    }
    update_geometry();
}

void ProfileStoriesController::update_geometry() {
    const int grid_height = photos_.empty() ? 0 : grid_->heightForWidth(section_->width() - 24);
    const bool empty_visible = album_empty_ && !album_empty_->isHidden();
    int empty_height = 0;
    if (empty_visible) {
        auto* layout = album_empty_->layout();
        const int width = (std::max)(1, section_->width() - 24);
        empty_height = layout && layout->hasHeightForWidth()
            ? layout->totalHeightForWidth(width) : album_empty_->sizeHint().height();
    }
    section_->setMinimumHeight((std::max)(77, grid_height + 24 + empty_height
        + (empty_visible ? 24 : 0) + (status_->isHidden() ? 0 : status_->height())
        + (more_->isHidden() ? 0 : more_->sizeHint().height())));
    section_->updateGeometry();
}

void ProfileStoriesController::load(bool append) {
    if (!grid_ || pending_ || management_pending_ || !context_valid_() || (append && next_before_.empty())
        || (owner_ != actor_ && collection_ == Collection::Archive)) {
        return;
    }
    pending_ = true;
    set_empty_album_visible(false);
    refresh_selection();
    retry_append_ = append;
    more_->setEnabled(false);
    if (stories_.empty()) {
        status_->setText("Loading...");
        status_->show();
    }
    const auto cursor = append ? next_before_ : std::string();
    const auto loaded_count = stories_.size();
    const bool archive = collection_ == Collection::Archive;
    const auto previous_pin_limit = pin_limit_;
    const auto album_id = album_id_;
    const auto generation = source_generation_;
    // Placeholders are painted on the GUI thread; media decoding stays off it.
    const auto photo_fallback = story_placeholder(false);
    const auto video_fallback = story_placeholder(true);
    const auto owner = QPointer<ProfileStoriesController>(this);
    std::thread([owner, provider = provider_, actor = actor_, requested_owner = owner_, cursor, append,
                 photo_fallback, video_fallback, loaded_count, archive, previous_pin_limit, album_id, generation] {
        const auto section = archive ? "archive" : "profile";
        backend::StoryListResult result;
        if (album_id.empty()) {
            result = provider->list_stories(requested_owner, section, cursor);
        } else {
            const auto albums = provider->story_albums(requested_owner);
            result.error_code = albums.error_code;
            result.error_message = albums.error_message;
            if (albums.ok && albums.owner_user_id == requested_owner
                && (requested_owner != actor || albums.can_edit)) {
                const auto album = std::find_if(albums.albums.begin(), albums.albums.end(),
                    [&](const auto& value) { return value.id == album_id; });
                if (album != albums.albums.end()) {
                    result.ok = true;
                    result.stories = album->stories;
                } else {
                    result.error_code = "story_album_not_found";
                }
            }
        }
        std::set<std::string> cursors;
        while (!append && result.ok && result.stories.size() < loaded_count
            && !result.next_before.empty()) {
            if (!cursors.insert(result.next_before).second) {
                result.ok = false;
                break;
            }
            auto next = provider->list_stories(requested_owner, section, result.next_before);
            if (!next.ok) {
                result.ok = false;
                break;
            }
            result.stories.insert(result.stories.end(), next.stories.begin(), next.stories.end());
            result.next_before = std::move(next.next_before);
        }
        std::vector<QImage> photos;
        bool failed_media = false;
        bool failed_capability = false;
        auto pin_limit = archive ? previous_pin_limit : result.pin_limit;
        if (archive && !append && result.ok) {
            // The existing profile response negotiates this capability without
            // changing the archive contract understood by older Core clients.
            const auto profile = provider->list_stories(actor, "profile");
            failed_capability = !profile.ok;
            pin_limit = profile.ok ? profile.pin_limit : 0;
        }
        if (result.ok) {
            for (const auto& item : result.stories) {
                if (item.mime_type == "video/mp4") {
                    photos.push_back(video_fallback);
                    continue;
                }
                const auto media = provider->story_photo(item.id, false);
                auto image = media.ok ? decode_thumbnail(media.contents) : QImage();
                if (image.isNull()) {
                    failed_media = true;
                    image = photo_fallback;
                }
                photos.push_back(std::move(image));
            }
        }
        QMetaObject::invokeMethod(qApp, [owner, append, cursor, result = std::move(result),
                                       photos = std::move(photos), failed_media, failed_capability, pin_limit, generation]() mutable {
            if (!owner) {
                return;
            }
            owner->pending_ = false;
            if (!owner->context_valid_()) {
                owner->refresh_requested_ = false;
                return;
            }
            if (owner->refresh_requested_ || generation != owner->source_generation_) {
                owner->refresh_requested_ = false;
                owner->load(false);
                return;
            }
            std::set<std::string> ids;
            bool valid = result.ok && (result.next_before.empty() || result.next_before != cursor);
            for (const auto& story : result.stories) {
                valid = valid && !story.id.empty() && owner->belongs_to_collection(story)
                    && ids.insert(story.id).second;
            }
            if (!valid) {
                if (owner->owner_ != owner->actor_ || result.error_code == "story_album_not_found") {
                    owner->video_thumbnails_->cancel();
                    owner->stories_.clear();
                    owner->photos_.clear();
                    owner->video_durations_.clear();
                    owner->next_before_.clear();
                    owner->grid_->setPhotos({});
                    owner->grid_->hide();
                }
                owner->status_->setText("Stories could not be loaded.");
                owner->status_->show();
                owner->more_->setText("Retry");
                owner->more_->setEnabled(true);
                owner->more_->show();
                owner->update_geometry();
                owner->refresh_selection();
                return;
            }
            if (!append) {
                owner->stories_.clear();
                owner->photos_.clear();
            }
            owner->pin_limit_ = pin_limit;
            for (size_t index = 0; index < result.stories.size(); ++index) {
                const auto& story = result.stories[index];
                const auto existing = std::find_if(owner->stories_.begin(), owner->stories_.end(),
                    [&](const auto& item) { return item.id == story.id; });
                if (existing == owner->stories_.end()) {
                    owner->stories_.push_back(story);
                    owner->photos_.push_back(std::move(photos[index]));
                } else {
                    const auto position = static_cast<size_t>(existing - owner->stories_.begin());
                    *existing = story;
                    owner->photos_[position] = std::move(photos[index]);
                }
            }
            // Retry the failed page before advancing its pagination cursor.
            owner->next_before_ = failed_media && append ? cursor : result.next_before;
            ++owner->selection_revision_;
            owner->range_base_.reset();
            auto selected = owner->selected_ids_;
            owner->grid_->setPhotos(owner->photos_, std::vector<bool>(owner->photos_.size(), true));
            std::vector<bool> pinned;
            std::vector<bool> hidden;
            for (const auto& story : owner->stories_) {
                if (!owner->album_id_.empty() || owner->collection_ == Collection::Archive) {
                    hidden.push_back(!story.on_profile);
                } else {
                    pinned.push_back(story.pinned_to_top);
                }
            }
            owner->grid_->setDecorations(std::move(hidden), std::move(pinned));
            owner->set_selection(std::move(selected));
            owner->video_durations_.assign(owner->stories_.size(), std::nullopt);
            owner->video_thumbnails_->sync(owner->actor_ + ":" + owner->owner_ + ":" + owner->album_id_, owner->stories_,
                [owner](const std::string& id, const QImage& image, qint64 seconds) {
                    if (!owner || !owner->grid_ || !owner->context_valid_()) {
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
            owner->grid_->setVisible(!owner->photos_.empty());
            owner->section_->setProperty("nativeStoriesCountKnown", true);
            const auto empty_text = owner->owner_ != owner->actor_
                ? "No stories to show."
                : owner->album_id_.empty() ? "Your stories will be here."
                                         : "Add some of your stories to this album.";
            owner->status_->setText(owner->stories_.empty()
                ? empty_text
                : failed_media ? "Some previews could not be loaded."
                : failed_capability ? "Some Story actions could not be loaded." : QString());
            owner->status_->setVisible(owner->stories_.empty() || failed_media || failed_capability);
            owner->retry_append_ = failed_capability ? false : failed_media ? append : true;
            owner->more_->setText(failed_media || failed_capability ? "Retry" : "Show more");
            owner->more_->setEnabled(true);
            owner->more_->setVisible(failed_media || failed_capability || !owner->next_before_.empty());
            owner->set_empty_album_visible(owner->collection_ == Collection::Profile
                && owner->owner_ == owner->actor_ && !owner->album_id_.empty()
                && owner->stories_.empty());
        }, Qt::QueuedConnection);
    }).detach();
}

} // namespace telegram_like::client::app_desktop
