#include "app_desktop/profile/profile_story_albums_controller.h"

#include "app_desktop/desktop_widgets.h"
#include "app_desktop/profile/profile_stories_controller.h"

#include <QApplication>
#include <QDialog>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <set>
#include <limits>
#include <thread>

namespace telegram_like::client::app_desktop {

namespace {

std::vector<std::string> album_ids(const backend::StoryAlbums& albums) {
    std::vector<std::string> ids;
    for (const auto& album : albums.albums) {
        ids.push_back(album.id);
    }
    return ids;
}

std::vector<std::string> member_ids(const backend::StoryAlbum& album) {
    std::vector<std::string> ids;
    for (const auto& story : album.stories) {
        ids.push_back(story.id);
    }
    return ids;
}

std::optional<std::string> confirmed_mutation(const backend::StoryAlbums& result,
    const backend::StoryAlbumMutation& mutation, std::vector<std::string> original) {
    if (mutation.revision == std::numeric_limits<long long>::max()
        || result.revision != mutation.revision + 1) {
        return {};
    }
    if (mutation.operation == backend::StoryAlbumOperation::Create) {
        if (result.albums.size() != original.size() + 1) {
            return {};
        }
        const auto& created = result.albums.back();
        auto confirmed = album_ids(result);
        confirmed.pop_back();
        if (confirmed != original || std::find(original.begin(), original.end(), created.id) != original.end()
            || created.title != mutation.title || member_ids(created) != mutation.story_ids) {
            return {};
        }
        return created.id;
    }
    if (mutation.operation == backend::StoryAlbumOperation::Delete) {
        const auto found = std::find(original.begin(), original.end(), mutation.id);
        if (found == original.end()) {
            return {};
        }
        original.erase(found);
        return album_ids(result) == original ? std::optional<std::string>(std::string{}) : std::nullopt;
    }
    const auto found = std::find_if(result.albums.begin(), result.albums.end(),
        [&](const auto& album) { return album.id == mutation.id; });
    if (album_ids(result) != original || found == result.albums.end()
        || found->title != mutation.title || member_ids(*found) != mutation.story_ids) {
        return {};
    }
    return mutation.id;
}

} // namespace

ProfileStoryAlbumsController::ProfileStoryAlbumsController(QDialog* page, ProfileStoriesController* grid,
    std::shared_ptr<backend::ChatBackend> provider, std::string actor,
    std::function<bool()> context_valid, std::function<bool()> interaction_valid, std::string owner,
    bool preserve_album_selection)
    : QObject(page), page_(page), grid_(grid), provider_(std::move(provider)), actor_(std::move(actor)),
      owner_(owner.empty() ? actor_ : std::move(owner)),
      context_valid_(std::move(context_valid)), interaction_valid_(std::move(interaction_valid)),
      preserve_album_selection_(preserve_album_selection) {
    setObjectName("projectStoryAlbumsController");
    tabs_ = dynamic_cast<NativeStoryAlbumTabs*>(page->findChild<QWidget*>("profileStoryAlbums"));
    if (!tabs_ || !grid_) {
        return;
    }
    auto* layout = qobject_cast<QVBoxLayout*>(tabs_->parentWidget()->layout());
    if (!layout) {
        return;
    }
    auto* feedback = new QWidget(tabs_->parentWidget());
    auto* feedback_layout = new QVBoxLayout(feedback);
    feedback_layout->setContentsMargins(22, 0, 22, 0);
    status_ = new QLabel(feedback);
    status_->setObjectName("profileStoryAlbumsStatus");
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    status_->hide();
    feedback_layout->addWidget(status_);
    retry_ = new QPushButton("Retry", feedback);
    retry_->setObjectName("profileStoryAlbumsRetry");
    retry_->setAutoDefault(false);
    retry_->hide();
    feedback_layout->addWidget(retry_, 0, Qt::AlignHCenter);
    layout->insertWidget(layout->indexOf(tabs_) + 1, feedback);
    connect(retry_, &QPushButton::clicked, this, [this] {
        if (valid() && interaction_valid_() && !pending_) {
            error_.clear();
            refresh();
        }
    });
    tabs_->activated = [this](const QString& id) {
        if (!valid() || !interaction_valid_() || pending_ || tabs_->reorderEnabled()
            || grid_->management_pending()) {
            return;
        }
        if (id == "add") {
            request_name({});
        } else if (id == "all") {
            grid_->select_album({});
        } else if (std::any_of(snapshot_.albums.begin(), snapshot_.albums.end(), [&](const auto& album) {
                return QString::fromStdString(album.id) == id;
            })) {
            grid_->select_album(id.toStdString());
        }
        render();
    };
    if (auto* button = page->findChild<QPushButton*>("storyAlbumEmptyAdd")) {
        connect(button, &QPushButton::clicked, this, [this, button = QPointer<QPushButton>(button)] {
            if (valid() && button && button->isVisible() && button->isEnabled()
                && !write_uncertain_ && error_.isEmpty()) {
                request_members(QString::fromStdString(grid_->selected_album()));
            }
        });
    }
    tabs_->contextMenuRequested = [this](const QString& id, QPoint point) { show_menu(id, point); };
    tabs_->reordered = [this](const QStringList& ids) {
        if (!valid() || !interaction_valid_() || pending_ || !tabs_->reorderEnabled()) {
            return;
        }
        std::vector<std::string> order;
        for (const auto& id : ids) {
            order.push_back(id.toStdString());
        }
        std::set<std::string> expected;
        for (const auto& album : snapshot_.albums) {
            expected.insert(album.id);
        }
        const std::set<std::string> supplied(order.begin(), order.end());
        if (supplied == expected && order.size() == expected.size()) {
            draft_ = std::move(order);
        }
    };
    // The shared widget also finishes on Escape/hide. Those paths discard a draft;
    // only the explicit Apply action below may issue a mutation.
    tabs_->reorderFinished = [this] {
        if (!resetting_) {
            cancel_draft();
        }
    };
    auto* timer = new QTimer(this);
    timer->setInterval(15000);
    connect(timer, &QTimer::timeout, this, [this, timer] {
        if (!valid()) {
            closed_ = true;
            snapshot_ = {};
            cancel_draft();
            timer->stop();
        } else if (page_->isVisible()) {
            refresh();
        }
    });
    connect(page, &QDialog::finished, this, [this, timer] {
        closed_ = true;
        snapshot_ = {};
        cancel_draft();
        timer->stop();
    });
    timer->start();
    QTimer::singleShot(0, this, [this] { refresh(); });
}

bool ProfileStoryAlbumsController::valid() const {
    return !closed_ && page_ && grid_ && tabs_ && provider_ && context_valid_();
}

backend::StoryAlbums ProfileStoryAlbumsController::snapshot() const {
    return valid() ? snapshot_ : backend::StoryAlbums{};
}

void ProfileStoryAlbumsController::refresh() {
    if (pending_) {
        refresh_requested_ = true;
    } else {
        load();
    }
}

void ProfileStoryAlbumsController::cancel_draft() {
    resetting_ = true;
    draft_.clear();
    if (tabs_) {
        tabs_->setReorderEnabled(false);
    }
    resetting_ = false;
    render();
}

void ProfileStoryAlbumsController::render() {
    if (!tabs_ || !status_ || !retry_) {
        return;
    }
    std::vector<NativeStoryAlbumTab> values;
    if (valid() && !snapshot_.albums.empty()) {
        values.push_back({"all", "All Stories", true});
        const auto add = [&](const backend::StoryAlbum& album) {
            values.push_back({QString::fromStdString(album.id), QString::fromStdString(album.title), false});
        };
        if (draft_.empty()) {
            for (const auto& album : snapshot_.albums) {
                add(album);
            }
        } else {
            for (const auto& id : draft_) {
                const auto found = std::find_if(snapshot_.albums.begin(), snapshot_.albums.end(),
                    [&](const auto& album) { return album.id == id; });
                if (found != snapshot_.albums.end()) {
                    add(*found);
                }
            }
        }
    }
    if (valid() && snapshot_.can_edit && snapshot_.has_own_stories) {
        values.push_back({"add", "+Add Album", true});
    }
    const bool visible = !values.empty();
    const auto active = grid_ && !grid_->selected_album().empty()
        ? QString::fromStdString(grid_->selected_album())
        : snapshot_.albums.empty() ? QString{} : QStringLiteral("all");
    tabs_->setTabs(std::move(values), active);
    tabs_->setVisible(valid() && visible);
    tabs_->setEnabled(valid() && !pending_);
    status_->setText(error_);
    status_->setVisible(valid() && !error_.isEmpty());
    retry_->setVisible(valid() && !error_.isEmpty());
    retry_->setEnabled(!pending_);
    if (auto* button = page_ ? page_->findChild<QPushButton*>("storyAlbumEmptyAdd") : nullptr) {
        const auto selected = grid_ ? grid_->selected_album() : std::string{};
        const bool exists = std::any_of(snapshot_.albums.begin(), snapshot_.albums.end(),
            [&](const auto& album) { return album.id == selected; });
        button->setEnabled(valid() && owner_ == actor_ && snapshot_.ok && snapshot_.can_edit
            && exists && !pending_ && !write_uncertain_ && error_.isEmpty()
            && !tabs_->reorderEnabled() && !grid_->management_pending());
    }
}

void ProfileStoryAlbumsController::show_menu(const QString& id, QPoint position) {
    if (!valid() || !interaction_valid_() || pending_ || grid_->management_pending()
        || std::none_of(snapshot_.albums.begin(), snapshot_.albums.end(), [&](const auto& album) {
            return QString::fromStdString(album.id) == id;
        })) {
        return;
    }
    auto* menu = new QMenu(page_);
    menu->setObjectName("projectStoryAlbumMenu");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    if (configure_menu) {
        configure_menu(menu);
    }
    const QPointer<ProfileStoryAlbumsController> owner(this);
    const auto revision = snapshot_.revision;
    const bool reordering = tabs_->reorderEnabled();
    const auto current = [owner, revision, reordering] {
        return owner && owner->valid() && owner->interaction_valid_() && !owner->pending_
            && owner->snapshot_.revision == revision && !owner->grid_->management_pending()
            && owner->tabs_->reorderEnabled() == reordering;
    };
    const auto add = [this, menu](const QString& text, const QString& icon, std::function<void()> action) {
        if (add_menu_action) {
            add_menu_action(menu, text, icon, std::move(action));
        } else {
            auto* item = menu->addAction(text);
            connect(item, &QAction::triggered, this, std::move(action));
        }
    };
    if (!reordering && snapshot_.can_share && share_album) {
        add("Share", "share", [owner, current, id] {
            if (current() && owner->snapshot_.can_share && owner->share_album) {
                owner->share_album(id.toStdString());
            }
        });
    }
    if (!reordering && snapshot_.can_edit) {
        add("Add Stories", "story_save", [owner, current, id] {
            if (current() && owner->snapshot_.can_edit) {
                owner->request_members(id);
            }
        });
        add("Edit Name", "edit", [owner, current, id] {
            if (current() && owner->snapshot_.can_edit) {
                owner->request_name(id);
            }
        });
        add("Delete Album", "delete", [owner, current, id] {
            if (current() && owner->snapshot_.can_edit) {
                owner->request_delete(id);
            }
        });
    }
    if (snapshot_.can_reorder && snapshot_.albums.size() >= 2) {
        add(reordering ? "Apply Reorder" : "Reorder Albums", "story_album_reorder", [owner, current, reordering] {
            if (!current() || !owner->snapshot_.can_reorder) {
                return;
            }
            if (reordering) {
                owner->apply_reorder();
            } else {
                owner->draft_.clear();
                owner->tabs_->setReorderEnabled(true);
            }
        });
    }
    if (menu->actions().empty()) {
        menu->deleteLater();
    } else {
        menu->popup(position);
    }
}

void ProfileStoryAlbumsController::request_name(const QString& id) {
    if (!valid() || !interaction_valid_() || pending_ || grid_->management_pending()
        || tabs_->reorderEnabled() || !snapshot_.can_edit || !show_name) {
        return;
    }
    const bool creating = id.isEmpty();
    const auto found = std::find_if(snapshot_.albums.begin(), snapshot_.albums.end(),
        [&](const auto& album) { return QString::fromStdString(album.id) == id; });
    if ((creating && !snapshot_.has_own_stories) || (!creating && found == snapshot_.albums.end())) {
        return;
    }
    const auto initial = creating ? QString{} : QString::fromStdString(found->title);
    backend::StoryAlbumMutation mutation;
    mutation.operation = creating ? backend::StoryAlbumOperation::Create : backend::StoryAlbumOperation::Update;
    mutation.revision = snapshot_.revision;
    mutation.id = id.toStdString();
    if (!creating) {
        mutation.story_ids = member_ids(*found);
    }
    const QPointer<ProfileStoryAlbumsController> owner(this);
    show_name(initial, creating, [owner, mutation, initial, creating](QString title, Completion complete) {
        const auto fail = [&](const QString& text) {
            if (complete) {
                complete(text);
            }
        };
        if (!owner || !owner->valid()) {
            fail("This profile is no longer active.");
            return;
        }
        if (owner->pending_ || owner->grid_->management_pending()) {
            fail("Story albums are loading. Try again.");
            return;
        }
        if (!owner->snapshot_.can_edit || owner->snapshot_.revision != mutation.revision
            || (creating && !owner->snapshot_.has_own_stories)) {
            fail("Story albums changed. Reopen the album to try again.");
            if (owner && owner->valid()) {
                owner->refresh();
            }
            return;
        }
        title = title.trimmed();
        if (!creating && title == initial) {
            if (complete) {
                complete({});
            }
            return;
        }
        if (title.isEmpty() || title.size() > 12) {
            fail("Choose an album name with up to 12 characters.");
            return;
        }
        auto request = mutation;
        request.title = title.toStdString();
        owner->error_.clear();
        owner->load({}, std::move(request), std::move(complete));
    });
}

void ProfileStoryAlbumsController::request_members(const QString& id) {
    if (!valid() || !interaction_valid_() || pending_ || grid_->management_pending()
        || tabs_->reorderEnabled() || !snapshot_.can_edit || !show_members) {
        return;
    }
    const auto found = std::find_if(snapshot_.albums.begin(), snapshot_.albums.end(),
        [&](const auto& album) { return QString::fromStdString(album.id) == id; });
    if (found == snapshot_.albums.end()) {
        return;
    }
    backend::StoryAlbumMutation mutation;
    mutation.operation = backend::StoryAlbumOperation::Update;
    mutation.id = found->id;
    mutation.revision = snapshot_.revision;
    mutation.title = found->title;
    const auto initial = member_ids(*found);
    const QPointer<ProfileStoryAlbumsController> owner(this);
    show_members(id, initial, [owner, mutation, initial](std::vector<std::string> ids, Completion complete) {
        const auto fail = [&](const QString& text) {
            if (complete) {
                complete(text);
            }
        };
        if (!owner || !owner->valid()) {
            fail("This profile is no longer active.");
            return;
        }
        if (owner->pending_ || owner->grid_->management_pending()) {
            fail("Story albums are loading. Try again.");
            return;
        }
        if (!owner->snapshot_.can_edit || owner->snapshot_.revision != mutation.revision) {
            fail("Story albums changed. Reopen the album to try again.");
            if (owner && owner->valid()) {
                owner->refresh();
            }
            return;
        }
        const std::set<std::string> unique(ids.begin(), ids.end());
        if (ids.size() > 100 || unique.size() != ids.size() || unique.contains(std::string{})) {
            fail("Choose up to 100 different stories.");
            return;
        }
        if (ids == initial) {
            fail({});
            return;
        }
        auto request = mutation;
        request.story_ids = std::move(ids);
        owner->error_.clear();
        owner->load({}, std::move(request), std::move(complete));
    });
}

void ProfileStoryAlbumsController::request_delete(const QString& id) {
    if (!valid() || !interaction_valid_() || pending_ || grid_->management_pending()
        || tabs_->reorderEnabled() || !snapshot_.can_edit || !confirm_delete) {
        return;
    }
    const auto found = std::find_if(snapshot_.albums.begin(), snapshot_.albums.end(),
        [&](const auto& album) { return QString::fromStdString(album.id) == id; });
    if (found == snapshot_.albums.end()) {
        return;
    }
    backend::StoryAlbumMutation mutation;
    mutation.operation = backend::StoryAlbumOperation::Delete;
    mutation.id = found->id;
    mutation.revision = snapshot_.revision;
    const QPointer<ProfileStoryAlbumsController> owner(this);
    confirm_delete(QString::fromStdString(found->title), [owner, mutation](Completion complete) {
        if (!owner || !owner->valid()) {
            if (complete) {
                complete("This profile is no longer active.");
            }
            return;
        }
        if (owner->pending_ || owner->grid_->management_pending() || !owner->snapshot_.can_edit
            || owner->snapshot_.revision != mutation.revision) {
            if (complete) {
                complete("Story albums changed. Reopen the album to try again.");
            }
            if (owner && owner->valid()) {
                owner->refresh();
            }
            return;
        }
        owner->error_.clear();
        owner->load({}, mutation, std::move(complete));
    });
}

void ProfileStoryAlbumsController::apply_reorder() {
    const auto order = draft_;
    cancel_draft();
    if (!order.empty()) {
        error_.clear();
        load(order);
    }
}

void ProfileStoryAlbumsController::load(std::optional<std::vector<std::string>> order,
    std::optional<backend::StoryAlbumMutation> mutation, Completion complete) {
    if (!valid() || pending_) {
        return;
    }
    if ((order || mutation) && (owner_ != actor_ || !snapshot_.can_edit
        || (order && !snapshot_.can_reorder))) {
        if (complete) {
            complete("These Story albums cannot be changed by this account.");
        }
        return;
    }
    const QPointer<ProfileStoryAlbumsController> owner(this);
    if (write_uncertain_ && (order || mutation)) {
        error_ = "The last album change is not confirmed. Reload before trying again.";
        render();
        if (complete) {
            complete(error_);
        }
        if (owner && owner->valid()) {
            owner->load();
        }
        return;
    }
    pending_ = true;
    render();
    const auto original = mutation ? album_ids(snapshot_) : std::vector<std::string>{};
    std::thread([owner, provider = provider_, actor = owner_, revision = snapshot_.revision,
                 order, mutation, original, complete = std::move(complete)]() mutable {
        auto result = mutation ? provider->story_albums(actor, *mutation)
            : order ? provider->reorder_story_albums(actor, revision, *order) : provider->story_albums(actor);
        QMetaObject::invokeMethod(qApp, [owner, result = std::move(result), write = order.has_value() || mutation.has_value(),
                                       mutation, original, complete = std::move(complete)]() mutable {
            if (!owner) {
                return;
            }
            owner->pending_ = false;
            if (!owner->valid()) {
                owner->snapshot_ = {};
                owner->cancel_draft();
                return;
            }
            std::optional<std::string> confirmed;
            if (result.ok && mutation) {
                confirmed = confirmed_mutation(result, *mutation, original);
                if (!confirmed) {
                    result.ok = false;
                    result.error_code = "bad_response";
                    result.error_message = "Story album changes could not be confirmed. Reload before trying again.";
                }
            }
            if (!result.ok || result.owner_user_id != owner->owner_
                || (owner->owner_ == owner->actor_ && !result.can_edit)
                || (owner->owner_ != owner->actor_ && (result.can_edit || result.can_reorder))) {
                if (write) {
                    owner->write_uncertain_ = true;
                }
                owner->error_ = result.error_message.empty()
                    ? QStringLiteral("Story albums could not be confirmed. Retry to reload.")
                    : QString::fromStdString(result.error_message);
                if (owner->owner_ != owner->actor_) {
                    owner->snapshot_ = {};
                    owner->cancel_draft();
                    owner->grid_->refresh();
                }
            } else {
                owner->write_uncertain_ = false;
                const bool changed = owner->snapshot_.ok && owner->snapshot_.revision != result.revision;
                if (changed && owner->tabs_->reorderEnabled()) {
                    owner->cancel_draft();
                    owner->error_ = "Story albums changed on another device. Reopen Reorder to try again.";
                }
                owner->snapshot_ = std::move(result);
                if (mutation && mutation->operation == backend::StoryAlbumOperation::Create) {
                    owner->grid_->select_album(*confirmed);
                } else {
                    const auto selected = owner->grid_->selected_album();
                    if (!selected.empty()) {
                        if (std::none_of(owner->snapshot_.albums.begin(), owner->snapshot_.albums.end(),
                                [&](const auto& album) { return album.id == selected; })) {
                            if (owner->owner_ == owner->actor_ && !owner->preserve_album_selection_) {
                                owner->grid_->select_album({});
                            } else {
                                // A revoked foreign album must not open another collection.
                                owner->grid_->refresh();
                            }
                        } else {
                            owner->grid_->refresh();
                        }
                    }
                }
            }
            owner->render();
            if (complete) {
                complete(owner->error_);
            }
            if (!owner || !owner->valid()) {
                return;
            }
            // A dropped write reply may already be durable. Read canonical data;
            // never replay the stale request or claim an unconfirmed success.
            if ((write && !owner->error_.isEmpty()) || owner->refresh_requested_) {
                owner->refresh_requested_ = false;
                owner->load();
            }
        }, Qt::QueuedConnection);
    }).detach();
}
} // namespace telegram_like::client::app_desktop
