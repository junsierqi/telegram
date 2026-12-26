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
#include <thread>

namespace telegram_like::client::app_desktop {

ProfileStoryAlbumsController::ProfileStoryAlbumsController(QDialog* page, ProfileStoriesController* grid,
    std::shared_ptr<backend::ChatBackend> provider, std::string actor,
    std::function<bool()> context_valid, std::function<bool()> interaction_valid)
    : QObject(page), page_(page), grid_(grid), provider_(std::move(provider)), actor_(std::move(actor)),
      context_valid_(std::move(context_valid)), interaction_valid_(std::move(interaction_valid)) {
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
        if (id == "all") {
            grid_->select_album({});
        } else if (std::any_of(snapshot_.albums.begin(), snapshot_.albums.end(), [&](const auto& album) {
                return QString::fromStdString(album.id) == id;
            })) {
            grid_->select_album(id.toStdString());
        }
        render();
    };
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
    tabs_->setTabs(std::move(values), grid_ && !grid_->selected_album().empty()
        ? QString::fromStdString(grid_->selected_album()) : QStringLiteral("all"));
    tabs_->setVisible(valid() && !snapshot_.albums.empty());
    tabs_->setEnabled(valid() && !pending_);
    status_->setText(error_);
    status_->setVisible(valid() && !error_.isEmpty());
    retry_->setVisible(valid() && !error_.isEmpty());
    retry_->setEnabled(!pending_);
}

void ProfileStoryAlbumsController::show_menu(const QString& id, QPoint position) {
    if (!valid() || !interaction_valid_() || pending_ || grid_->management_pending()
        || !snapshot_.can_reorder || snapshot_.albums.size() < 2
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
    const auto revision = snapshot_.revision;
    const bool reordering = tabs_->reorderEnabled();
    auto* action = menu->addAction(reordering ? "Apply Reorder" : "Reorder Albums");
    connect(action, &QAction::triggered, this, [this, revision, reordering] {
        if (!valid() || !interaction_valid_() || pending_ || snapshot_.revision != revision
            || !snapshot_.can_reorder || grid_->management_pending()
            || tabs_->reorderEnabled() != reordering) {
            return;
        }
        if (reordering) {
            apply_reorder();
        } else {
            draft_.clear();
            tabs_->setReorderEnabled(true);
        }
    });
    menu->popup(position);
}

void ProfileStoryAlbumsController::apply_reorder() {
    const auto order = draft_;
    cancel_draft();
    if (!order.empty()) {
        error_.clear();
        load(order);
    }
}

void ProfileStoryAlbumsController::load(std::optional<std::vector<std::string>> order) {
    if (!valid() || pending_) {
        return;
    }
    pending_ = true;
    render();
    const QPointer<ProfileStoryAlbumsController> owner(this);
    std::thread([owner, provider = provider_, actor = actor_, revision = snapshot_.revision, order] {
        auto result = order ? provider->reorder_story_albums(actor, revision, *order) : provider->story_albums(actor);
        QMetaObject::invokeMethod(qApp, [owner, result = std::move(result), mutation = order.has_value()]() mutable {
            if (!owner) {
                return;
            }
            owner->pending_ = false;
            if (!owner->valid()) {
                owner->snapshot_ = {};
                owner->cancel_draft();
                return;
            }
            if (!result.ok || result.owner_user_id != owner->actor_ || !result.can_edit) {
                owner->error_ = result.error_message.empty()
                    ? QStringLiteral("Story albums could not be confirmed. Retry to reload.")
                    : QString::fromStdString(result.error_message);
            } else {
                const bool changed = owner->snapshot_.ok && owner->snapshot_.revision != result.revision;
                if (changed && owner->tabs_->reorderEnabled()) {
                    owner->cancel_draft();
                    owner->error_ = "Story albums changed on another device. Reopen Reorder to try again.";
                }
                owner->snapshot_ = std::move(result);
                const auto selected = owner->grid_->selected_album();
                if (!selected.empty()) {
                    if (std::none_of(owner->snapshot_.albums.begin(), owner->snapshot_.albums.end(),
                            [&](const auto& album) { return album.id == selected; })) {
                        owner->grid_->select_album({});
                    } else {
                        owner->grid_->refresh();
                    }
                }
            }
            owner->render();
            // A dropped mutation reply may already be durable. Reconcile with a
            // read instead of replaying a stale write or claiming success.
            if ((mutation && !owner->error_.isEmpty()) || owner->refresh_requested_) {
                owner->refresh_requested_ = false;
                owner->load();
            }
        }, Qt::QueuedConnection);
    }).detach();
}
} // namespace telegram_like::client::app_desktop
