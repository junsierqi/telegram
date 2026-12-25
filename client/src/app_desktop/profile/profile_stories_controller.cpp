#include "app_desktop/profile/profile_stories_controller.h"

#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_profile_header.h"
#include "app_desktop/desktop_widgets.h"

#include <QApplication>
#include <QBuffer>
#include <QDialog>
#include <QEvent>
#include <QImageReader>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <iterator>
#include <set>
#include <thread>

namespace telegram_like::client::app_desktop {
namespace {

QImage story_placeholder(bool video) {
    QImage image(120, 175, QImage::Format_RGB32);
    image.fill(native_theme_color("windowBgOver", QColor("#eeeeee")));
    if (video) {
        QPainter painter(&image);
        const auto icon = desktop_assets::native_mask_image("story_grid_video_play", 1,
            native_theme_color("windowSubTextFg", Qt::gray));
        painter.drawImage((image.width() - icon.width()) / 2, (image.height() - icon.height()) / 2, icon);
    }
    return image;
}

QImage decode_thumbnail(const std::string& contents) {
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
    reader.setScaledSize(size.scaled(240, 350, Qt::KeepAspectRatio));
    return reader.read();
}

} // namespace

ProfileStoriesController::ProfileStoriesController(QDialog* page,
    std::shared_ptr<backend::ChatBackend> provider, std::string actor,
    std::function<bool()> context_valid)
    : QObject(page), page_(page), provider_(std::move(provider)), actor_(std::move(actor)),
      context_valid_(std::move(context_valid)) {
    setObjectName("projectProfileStoriesController");
    section_ = page->findChild<QWidget*>("profileModalStories");
    grid_ = dynamic_cast<NativeStoriesPhotoGrid*>(page->findChild<QWidget*>("profileModalStoriesGrid"));
    status_ = page->findChild<QLabel*>("profileModalStoriesEmpty");
    if (!section_ || !grid_ || !status_) {
        return;
    }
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
    if (auto* cover = page->findChild<QWidget*>("profileModalHero")) {
        selection_bar_ = new NativeStorySelectionBar(false, cover);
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
            } else if (action == NativeStorySelectionAction::Delete || action == NativeStorySelectionAction::Archive) {
                request_management(action == NativeStorySelectionAction::Delete
                    ? backend::StoryManageOperation::Delete : backend::StoryManageOperation::RemoveFromProfile,
                    std::vector<std::string>(selected_ids_.begin(), selected_ids_.end()));
            }
        };
    }
    grid_->setSelectionInteractionEnabled(true);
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

void ProfileStoriesController::refresh() {
    if (pending_ || management_pending_) {
        refresh_requested_ = true;
        return;
    }
    load(false);
}

bool ProfileStoriesController::can_manage() const {
    return page_ && grid_ && selection_bar_ && context_valid_() && page_->isVisible()
        && !pending_ && !management_pending_ && static_cast<bool>(manage_stories);
}

void ProfileStoriesController::set_selection(std::set<std::string> ids) {
    std::erase_if(ids, [this](const auto& id) {
        return std::none_of(stories_.begin(), stories_.end(), [&](const auto& item) {
            return item.id == id && item.owner_user_id == actor_ && item.on_profile;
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
    state.can_toggle_pin = pin_limit_ > 0;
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
        if (pin_limit_ > 0) {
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
        add_menu_action(menu, over_selected ? "Archive" : "Archive Story", "archive", [owner, current, targets] {
            if (current()) {
                owner->request_management(backend::StoryManageOperation::RemoveFromProfile, targets);
            }
        });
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
                return item.id == id && item.owner_user_id == actor_ && item.on_profile;
            });
        })) {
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
            if (auto* scroll = owner->page_->findChild<QScrollArea*>("profileModalScroll")) {
                scroll->ensureWidgetVisible(owner->status_, 0, 8);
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

void ProfileStoriesController::update_geometry() {
    const int grid_height = photos_.empty() ? 0 : grid_->heightForWidth(section_->width() - 24);
    section_->setMinimumHeight((std::max)(77, grid_height + 24
        + (status_->isHidden() ? 0 : status_->height())
        + (more_->isHidden() ? 0 : more_->sizeHint().height())));
    section_->updateGeometry();
}

void ProfileStoriesController::load(bool append) {
    if (!grid_ || pending_ || management_pending_ || !context_valid_() || (append && next_before_.empty())) {
        return;
    }
    pending_ = true;
    refresh_selection();
    retry_append_ = append;
    more_->setEnabled(false);
    if (stories_.empty()) {
        status_->setText("Loading...");
        status_->show();
    }
    const auto cursor = append ? next_before_ : std::string();
    const auto loaded_count = stories_.size();
    // Placeholders are painted on the GUI thread; media decoding stays off it.
    const auto photo_fallback = story_placeholder(false);
    const auto video_fallback = story_placeholder(true);
    const auto owner = QPointer<ProfileStoriesController>(this);
    std::thread([owner, provider = provider_, actor = actor_, cursor, append,
                 photo_fallback, video_fallback, loaded_count] {
        auto result = provider->list_stories(actor, "profile", cursor);
        std::set<std::string> cursors;
        while (!append && result.ok && result.stories.size() < loaded_count
            && !result.next_before.empty()) {
            if (!cursors.insert(result.next_before).second) {
                result.ok = false;
                break;
            }
            auto next = provider->list_stories(actor, "profile", result.next_before);
            if (!next.ok) {
                result.ok = false;
                break;
            }
            result.stories.insert(result.stories.end(), next.stories.begin(), next.stories.end());
            result.next_before = std::move(next.next_before);
        }
        std::vector<QImage> photos;
        bool failed_media = false;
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
                                       photos = std::move(photos), failed_media]() mutable {
            if (!owner) {
                return;
            }
            owner->pending_ = false;
            if (!owner->context_valid_()) {
                owner->refresh_requested_ = false;
                return;
            }
            if (owner->refresh_requested_) {
                owner->refresh_requested_ = false;
                owner->load(false);
                return;
            }
            std::set<std::string> ids;
            bool valid = result.ok && (result.next_before.empty() || result.next_before != cursor);
            for (const auto& story : result.stories) {
                valid = valid && !story.id.empty() && story.owner_user_id == owner->actor_
                    && story.on_profile && ids.insert(story.id).second;
            }
            if (!valid) {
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
            owner->pin_limit_ = result.pin_limit;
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
            for (const auto& story : owner->stories_) {
                pinned.push_back(story.pinned_to_top);
            }
            owner->grid_->setDecorations({}, std::move(pinned));
            owner->set_selection(std::move(selected));
            owner->grid_->setVisible(!owner->photos_.empty());
            owner->section_->setProperty("nativeStoriesCountKnown", true);
            owner->status_->setText(owner->stories_.empty() ? "Your stories will be here."
                : failed_media ? "Some previews could not be loaded." : QString());
            owner->status_->setVisible(owner->stories_.empty() || failed_media);
            owner->retry_append_ = failed_media ? append : true;
            owner->more_->setText(failed_media ? "Retry" : "Show more");
            owner->more_->setEnabled(true);
            owner->more_->setVisible(failed_media || !owner->next_before_.empty());
            owner->update_geometry();
        }, Qt::QueuedConnection);
    }).detach();
}

} // namespace telegram_like::client::app_desktop
