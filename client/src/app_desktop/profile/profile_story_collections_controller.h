#pragma once

#include "backend/chat_backend.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

class QDialog;
class QLabel;
class QPushButton;
class QWidget;

namespace telegram_like::client::app_desktop {
class NativeCachedVideoPlayer;
class NativeSettingsRow;
class NativeStoryRecentThumbnails;

class ProfileStoryCollectionsController final : public QObject {
public:
    ProfileStoryCollectionsController(QDialog* page, std::shared_ptr<backend::ChatBackend> provider,
        std::string actor, std::function<bool()> context_valid);
    ~ProfileStoryCollectionsController() override;
    void refresh();
    void open_recent();
    [[nodiscard]] std::vector<backend::StoryItem> recent_snapshot() const;
    [[nodiscard]] bool pending() const { return pending_; }
    std::function<void(const backend::StoryItem&)> open_story;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Thumbnail {
        std::string id;
        QImage image;
        std::string video;
        bool ready = false;
    };
    [[nodiscard]] bool current() const;
    void accept(std::uint64_t generation, backend::StoryListResult archive,
        backend::StoryListResult active, std::vector<Thumbnail> thumbnails, bool failed_previews);
    void render_previews();
    void update_status();
    void start_video_previews();

    QPointer<QDialog> page_;
    QPointer<NativeSettingsRow> archive_;
    QPointer<NativeSettingsRow> recent_;
    QPointer<NativeStoryRecentThumbnails> strip_;
    QPointer<QWidget> errors_;
    QPointer<QLabel> status_;
    QPointer<QPushButton> retry_;
    std::shared_ptr<backend::ChatBackend> provider_;
    std::string actor_;
    std::function<bool()> context_valid_;
    std::shared_ptr<std::atomic_bool> cancelled_ = std::make_shared<std::atomic_bool>(false);
    QTimer refresh_timer_;
    std::vector<backend::StoryItem> items_;
    std::vector<Thumbnail> thumbnails_;
    std::map<std::string, QImage> thumbnail_cache_;
    std::map<std::string, std::unique_ptr<NativeCachedVideoPlayer>> video_previews_;
    std::set<std::string> ready_videos_;
    QString archive_error_;
    QString recent_error_;
    std::uint64_t generation_ = 0;
    bool pending_ = false;
    bool refresh_requested_ = false;
    bool failed_previews_ = false;
};
} // namespace telegram_like::client::app_desktop
