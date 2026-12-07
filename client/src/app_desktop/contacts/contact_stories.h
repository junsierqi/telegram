#pragma once

#include "app_desktop/contacts/contact_updates_controller.h"

#include <QColor>
#include <QRect>

#include <functional>
#include <optional>

class QListWidget;
class QListWidgetItem;
class QPainter;

namespace telegram_like::client::app_desktop {
inline constexpr int contact_story_count_role = Qt::UserRole + 52;
inline constexpr int contact_story_unread_role = Qt::UserRole + 53;

struct ContactStoryCounts {
    int count = 0;
    int unread = 0;
};

class ContactStoriesController final : public QObject {
public:
    using Context = std::function<ContactUpdateContext()>;
    using Clock = std::function<qint64()>;

    ContactStoriesController(QObject* parent, Context context, Clock clock = {});
    void request_refresh();
    void poll();
    [[nodiscard]] ContactStoryCounts counts(const std::string& owner) const;
    [[nodiscard]] std::optional<backend::StoryItem> first_story(const std::string& owner) const;
    [[nodiscard]] std::vector<backend::StoryItem> owner_stories(const std::string& owner) const;
    void apply_to(QListWidget* list) const;
    std::function<void()> changed;

private:
    void prune_expired();
    void update_context();
    Context context_;
    Clock clock_;
    ContactUpdateContext current_;
    std::vector<backend::StoryItem> stories_;
    QTimer timer_;
    QTimer retry_;
    std::uint64_t sequence_ = 0;
    std::uint64_t request_ = 0;
    bool pending_ = false;
    bool dirty_ = false;
};

void paint_contact_story_outline(QPainter& painter, QRectF avatar, ContactStoryCounts counts,
                                 const QColor& unread_start, const QColor& unread_end, const QColor& read);
void install_contact_story_avatar_handler(
    QListWidget* list, std::function<QRect(const QListWidgetItem*)> row_rect,
    std::function<bool(QListWidgetItem*)> available, std::function<void(QListWidgetItem*)> activate);
}  // namespace telegram_like::client::app_desktop
