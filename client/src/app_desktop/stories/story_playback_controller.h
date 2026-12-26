#pragma once

#include "app_desktop/desktop_stories_viewer.h"
#include "backend/chat_backend.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>

#include <functional>
#include <map>
#include <memory>
#include <optional>

namespace telegram_like::client::app_desktop {
class StoryPlaybackController final : public QObject {
public:
    using Source = std::function<std::vector<backend::StoryItem>()>;
    enum class Order { Publication, Supplied };

    StoryPlaybackController(QWidget* parent, std::shared_ptr<backend::ChatBackend> provider,
                            std::string actor, std::vector<backend::StoryItem> items,
                            const std::string& selected, QImage avatar,
                            std::function<bool()> valid, Source source = {});
    StoryPlaybackController(QWidget* parent, std::shared_ptr<backend::ChatBackend> provider,
                            std::string actor, std::vector<backend::StoryItem> items,
                            const std::string& selected, QImage avatar,
                            std::function<bool()> valid, Source source, Order order);
    [[nodiscard]] NativeStoriesPhotoViewer* viewer() const { return viewer_; }
    [[nodiscard]] std::optional<backend::StoryItem> current_story() const;
    [[nodiscard]] QString error_message() const;
    void retry_current();
    void update_story(const backend::StoryItem& story);
    std::function<void()> changed;

private:
    struct Media {
        NativeStoryPhoto photo;
        QString error;
        std::uint64_t request = 0;
        bool pending = false;
    };
    struct Receipt {
        bool pending = false;
        bool wants_view = false;
        bool read = false;
        bool viewed = false;
        qint64 retry_at_ms = 0;
        QString error;
    };
    void poll();
    void selected();
    void publish();
    void load_media();
    void acknowledge(const std::string& id, bool record_view);
    void sync_source();
    [[nodiscard]] std::vector<backend::StoryItem> normalize_source(const std::vector<backend::StoryItem>& items) const;
    void notify();

    std::shared_ptr<backend::ChatBackend> provider_;
    std::string actor_;
    std::string owner_;
    std::function<bool()> valid_;
    Source source_;
    Order order_ = Order::Publication;
    std::vector<backend::StoryItem> items_;
    std::vector<backend::StoryItem> source_items_;
    std::map<std::string, Media> media_;
    std::map<std::string, Receipt> receipts_;
    QPointer<NativeStoriesPhotoViewer> viewer_;
    QElapsedTimer clock_;
    QTimer timer_;
    std::uint64_t request_ = 0;
    qint64 source_check_at_ms_ = 0;
    int media_requests_ = 0;
    bool publishing_ = false;
    bool receipts_supported_ = true;
    bool media_ready_ = false;
};
}  // namespace telegram_like::client::app_desktop
