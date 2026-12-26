#pragma once

#include "app_desktop/profile/profile_story_albums_controller.h"

#include <QImage>
#include <QPointer>
#include <optional>
#include <set>

namespace telegram_like::client::app_desktop {
class NativeStoriesPhotoGrid;
class ProfileStoryVideoThumbnails;

class ProfileStoryAlbumMembersController final : public QObject {
public:
    ProfileStoryAlbumMembersController(QDialog* dialog, NativeStoriesPhotoGrid* grid,
        QLabel* empty, QLabel* error, QPushButton* more, QPushButton* save,
        std::shared_ptr<backend::ChatBackend> provider, std::string actor,
        std::vector<std::string> initial, std::function<bool()> context_valid,
        std::function<bool()> interaction_valid, ProfileStoryAlbumsController::SaveMembers submit);
    void refresh();
    [[nodiscard]] bool pending() const;

private:
    [[nodiscard]] bool valid() const;
    void load();
    void render();
    void select(std::set<std::string> ids);
    void submit();
    [[nodiscard]] std::vector<std::string> ordered_selection() const;

    QPointer<QDialog> dialog_;
    QPointer<NativeStoriesPhotoGrid> grid_;
    QPointer<ProfileStoryVideoThumbnails> video_thumbnails_;
    QPointer<QLabel> empty_;
    QPointer<QLabel> error_;
    QPointer<QPushButton> more_;
    QPointer<QPushButton> save_;
    std::shared_ptr<backend::ChatBackend> provider_;
    std::string actor_;
    std::vector<std::string> initial_;
    std::set<std::string> selected_;
    std::optional<std::set<std::string>> range_base_;
    std::vector<backend::StoryItem> stories_;
    std::vector<QImage> photos_;
    std::vector<std::optional<qint64>> video_durations_;
    std::set<std::string> cursors_;
    std::string next_before_;
    std::function<bool()> context_valid_;
    std::function<bool()> interaction_valid_;
    ProfileStoryAlbumsController::SaveMembers submit_;
    QString message_;
    bool pending_ = false;
    bool submitting_ = false;
    bool loaded_ = false;
    bool failed_ = false;
    bool closed_ = false;
};

} // namespace telegram_like::client::app_desktop
