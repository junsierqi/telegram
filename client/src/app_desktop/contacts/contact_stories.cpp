#include "app_desktop/contacts/contact_stories.h"
#include "stories/story_state.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QLinearGradient>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPersistentModelIndex>

#include <algorithm>
#include <exception>
#include <thread>
#include <unordered_set>

namespace telegram_like::client::app_desktop {
namespace {
backend::StoryListResult load_feed(const ContactUpdateContext& context, std::uint64_t sequence) {
    backend::StoryListResult result;
    std::unordered_set<std::string> cursors;
    std::unordered_set<std::string> ids;
    std::string cursor;
    do {
        auto page = context.provider->list_stories("", "active", cursor);
        if (!page.ok) {
            return page;
        }
        if (context.provider->story_feed_change_sequence() != sequence) {
            result.error_code = "feed_changed";
            return result;
        }
        for (auto& story : page.stories) {
            if (story.id.empty() || story.owner_user_id.empty() || !ids.insert(story.id).second) {
                result.error_code = "bad_response";
                return result;
            }
            result.stories.push_back(std::move(story));
        }
        cursor = std::move(page.next_before);
        if (!cursor.empty() && (page.stories.empty() || !cursors.insert(cursor).second)) {
            result.error_code = "bad_response";
            return result;
        }
    } while (!cursor.empty());
    result.ok = true;
    return result;
}

class ContactStoryAvatarHandler final : public QObject {
public:
    ContactStoryAvatarHandler(QListWidget* list, std::function<QRect(const QListWidgetItem*)> row_rect,
                              std::function<bool(QListWidgetItem*)> available,
                              std::function<void(QListWidgetItem*)> activate)
        : QObject(list), list_(list), row_rect_(std::move(row_rect)), available_(std::move(available)),
          activate_(std::move(activate)) {
        list->viewport()->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (!list_ || watched != list_->viewport()) {
            return false;
        }
        const auto type = event->type();
        if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonDblClick &&
            type != QEvent::MouseButtonRelease) {
            return false;
        }
        auto* mouse = static_cast<QMouseEvent*>(event);
        const auto point = mouse->position().toPoint();
        auto* item = list_->itemAt(point);
        const bool avatar = item && available_(item) && row_rect_(item).contains(point) &&
                            point.x() < row_rect_(item).left() + 16 + 42;
        if (type != QEvent::MouseButtonRelease) {
            pressed_ = mouse->button() == Qt::LeftButton && mouse->modifiers() == Qt::NoModifier && avatar;
            index_ = pressed_ ? QPersistentModelIndex(list_->indexFromItem(item)) : QPersistentModelIndex();
            if (!pressed_) {
                return false;
            }
        } else {
            if (!pressed_ || mouse->button() != Qt::LeftButton) {
                return false;
            }
            const bool activate = avatar && index_.isValid() && index_ == list_->indexFromItem(item) &&
                                  mouse->modifiers() == Qt::NoModifier;
            pressed_ = false;
            index_ = QPersistentModelIndex();
            event->accept();
            if (activate) {
                const auto callback = activate_;
                callback(item);
            }
            return true;
        }
        event->accept();
        return true;
    }

private:
    QPointer<QListWidget> list_;
    std::function<QRect(const QListWidgetItem*)> row_rect_;
    std::function<bool(QListWidgetItem*)> available_;
    std::function<void(QListWidgetItem*)> activate_;
    QPersistentModelIndex index_;
    bool pressed_ = false;
};
}  // namespace

ContactStoriesController::ContactStoriesController(QObject* parent, Context context, Clock clock)
    : QObject(parent), context_(std::move(context)), clock_(std::move(clock)) {
    if (!clock_) {
        clock_ = [] { return QDateTime::currentMSecsSinceEpoch(); };
    }
    timer_.setInterval(200);
    retry_.setSingleShot(true);
    retry_.setInterval(1500);
    connect(&timer_, &QTimer::timeout, this, [this] { poll(); });
    connect(&retry_, &QTimer::timeout, this, [this] { poll(); });
    timer_.start();
}

void ContactStoriesController::update_context() {
    const auto next = context_();
    if (next == current_) {
        return;
    }
    current_ = next;
    ++request_;
    pending_ = false;
    retry_.stop();
    sequence_ = current_.provider ? current_.provider->story_feed_change_sequence() : 0;
    dirty_ = current_.provider && !current_.actor.empty();
    stories_.clear();
    if (changed) {
        changed();
    }
}

void ContactStoriesController::prune_expired() {
    const auto now = clock_();
    if (std::erase_if(stories_, [now](const auto& story) { return story.expires_at_ms <= now; }) && changed) {
        changed();
    }
}

void ContactStoriesController::request_refresh() {
    const QPointer<ContactStoriesController> guard(this);
    update_context();
    if (!guard) {
        return;
    }
    dirty_ = true;
    poll();
}

void ContactStoriesController::poll() {
    const QPointer<ContactStoriesController> guard(this);
    update_context();
    if (!guard) {
        return;
    }
    prune_expired();
    if (!guard || !current_.provider || current_.actor.empty()) {
        return;
    }
    const auto sequence = current_.provider->story_feed_change_sequence();
    dirty_ = dirty_ || sequence != sequence_;
    if (!dirty_ || pending_ || retry_.isActive()) {
        return;
    }
    pending_ = true;
    dirty_ = false;
    const auto context = current_;
    const auto request = ++request_;
    std::thread([guard, context, sequence, request] {
        backend::StoryListResult result;
        try {
            result = load_feed(context, sequence);
        } catch (const std::exception&) {
            result.error_code = "transport_error";
        }
        QMetaObject::invokeMethod(QCoreApplication::instance(), [guard, context, sequence, request, result] {
            if (!guard) {
                return;
            }
            guard->update_context();
            if (!guard || guard->current_ != context || guard->request_ != request) {
                return;
            }
            guard->pending_ = false;
            if (context.provider->story_feed_change_sequence() != sequence) {
                guard->dirty_ = true;
                guard->poll();
                return;
            }
            if (!result.ok) {
                guard->sequence_ = sequence;
                guard->dirty_ = result.error_code != "unsupported_message_type";
                if (guard->dirty_) {
                    guard->retry_.start();
                }
                return;
            }
            guard->sequence_ = sequence;
            guard->stories_ = result.stories;
            guard->prune_expired();
            if (!guard) {
                return;
            }
            if (guard->changed) {
                guard->changed();
            }
            if (guard) {
                guard->poll();
            }
        }, Qt::QueuedConnection);
    }).detach();
}

ContactStoryCounts ContactStoriesController::counts(const std::string& owner) const {
    ContactStoryCounts result;
    const auto now = clock_();
    for (const auto& story : stories_) {
        if (story.owner_user_id == owner && story.expires_at_ms > now) {
            ++result.count;
            result.unread += !stories::story_is_read(story);
        }
    }
    return result;
}

std::vector<backend::StoryItem> ContactStoriesController::owner_stories(const std::string& owner) const {
    auto result = stories::ordered_owner_stories(stories_, owner);
    const auto now = clock_();
    std::erase_if(result, [now](const auto& story) { return story.expires_at_ms <= now; });
    return result;
}

std::optional<backend::StoryItem> ContactStoriesController::first_story(const std::string& owner) const {
    const auto items = owner_stories(owner);
    if (const auto index = stories::first_story_to_open(items)) {
        return items[*index];
    }
    return std::nullopt;
}

void ContactStoriesController::apply_to(QListWidget* list) const {
    if (!list) {
        return;
    }
    for (int row = 0; row < list->count(); ++row) {
        auto* item = list->item(row);
        const auto state = counts(item->data(Qt::UserRole).toString().toStdString());
        item->setData(contact_story_count_role, state.count);
        item->setData(contact_story_unread_role, state.unread);
    }
    list->viewport()->update();
}

void paint_contact_story_outline(QPainter& painter, QRectF avatar, ContactStoryCounts counts,
                                 const QColor& unread_start, const QColor& unread_end, const QColor& read) {
    if (counts.count <= 0) {
        return;
    }
    counts.unread = std::clamp(counts.unread, 0, counts.count);
    const auto count = std::min(counts.count, 50);
    QLinearGradient gradient(avatar.topRight(), avatar.bottomLeft());
    gradient.setStops({{0., unread_start}, {1., unread_end}});
    const auto brush = [&](int index) {
        return index >= counts.count - counts.unread ? QBrush(gradient) : QBrush(read);
    };
    const auto width = [&](int index) { return index >= counts.count - counts.unread ? 2. : 1.; };
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(Qt::NoBrush);
    if (count == 1) {
        painter.setPen(QPen(brush(0), width(0)));
        painter.drawEllipse(avatar);
    } else {
        constexpr auto full = 360 * 16;
        const auto separator = full > 1.1 * 160 * count ? 160. : full / (count * 1.1);
        const auto length = (full - separator * count) / count;
        auto start = 90 * 16 + separator / 2.;
        for (int index = count - 1; index >= 0; --index) {
            painter.setPen(QPen(brush(index), width(index), Qt::SolidLine, Qt::RoundCap));
            painter.drawArc(avatar, qRound(start), qRound(start + length) - qRound(start));
            start += length + separator;
        }
    }
    painter.restore();
}

void install_contact_story_avatar_handler(
    QListWidget* list, std::function<QRect(const QListWidgetItem*)> row_rect,
    std::function<bool(QListWidgetItem*)> available, std::function<void(QListWidgetItem*)> activate) {
    new ContactStoryAvatarHandler(list, std::move(row_rect), std::move(available), std::move(activate));
}
}  // namespace telegram_like::client::app_desktop
