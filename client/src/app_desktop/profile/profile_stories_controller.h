#pragma once

#include "backend/chat_backend.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <vector>

class QDialog;
class QLabel;
class QMenu;
class QPushButton;
class QScrollArea;
class QWidget;

namespace telegram_like::client::app_desktop {

class NativeStoriesPhotoGrid;
class NativeStorySelectionBar;
class ProfileStoryVideoThumbnails;
enum class NativeStoryGridRangePhase;

// Authenticated Story projections. Preview metadata remains in the preview provider.
class ProfileStoriesController final : public QObject {
public:
    enum class Collection { Profile, Archive };

    ProfileStoriesController(QDialog* page, std::shared_ptr<backend::ChatBackend> provider,
        std::string actor, std::function<bool()> context_valid);
    ProfileStoriesController(QDialog* page, std::shared_ptr<backend::ChatBackend> provider,
        std::string actor, std::function<bool()> context_valid, Collection collection,
        std::string owner = {});
    void refresh();
    void select_album(std::string album_id);
    [[nodiscard]] const std::string& selected_album() const { return album_id_; }
    void show_management_error(const std::string& message);
    [[nodiscard]] std::vector<backend::StoryItem> stories_snapshot() const;
    [[nodiscard]] bool management_pending() const { return management_pending_; }
    std::function<void(const backend::StoryItem&)> open_story;
    std::function<void(QMenu*)> configure_menu;
    std::function<void(QMenu*, const QString&, const QString&, std::function<void()>)> add_menu_action;
    std::function<void(backend::StoryManageOperation, std::vector<std::string>, std::function<void(bool)>)> manage_stories;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void load(bool append);
    void set_empty_album_visible(bool visible);
    void update_geometry();
    [[nodiscard]] bool can_manage() const;
    [[nodiscard]] bool belongs_to_collection(const backend::StoryItem& item) const;
    void show_menu(int index, QPoint position);
    void set_selection(std::set<std::string> ids);
    void refresh_selection(bool animated = true);
    void select_range(int from, int to, bool selected, NativeStoryGridRangePhase phase);
    void request_management(backend::StoryManageOperation operation, std::vector<std::string> ids);
    void complete_management(bool applied);

    QPointer<QDialog> page_;
    QPointer<QWidget> section_;
    QPointer<QWidget> album_empty_;
    QPointer<NativeStoriesPhotoGrid> grid_;
    QPointer<NativeStorySelectionBar> selection_bar_;
    QPointer<QLabel> status_;
    QPointer<QPushButton> more_;
    QPointer<QScrollArea> scroll_;
    QPointer<ProfileStoryVideoThumbnails> video_thumbnails_;
    std::shared_ptr<backend::ChatBackend> provider_;
    std::string actor_;
    std::string owner_;
    std::function<bool()> context_valid_;
    Collection collection_ = Collection::Profile;
    std::string album_id_;
    std::uint64_t source_generation_ = 0;
    std::vector<backend::StoryItem> stories_;
    std::vector<QImage> photos_;
    std::vector<std::optional<qint64>> video_durations_;
    std::string next_before_;
    int pin_limit_ = 0;
    std::set<std::string> selected_ids_;
    std::optional<std::set<std::string>> range_base_;
    std::uint64_t selection_revision_ = 0;
    bool pending_ = false;
    bool management_pending_ = false;
    bool refresh_requested_ = false;
    bool retry_append_ = false;
};

} // namespace telegram_like::client::app_desktop
