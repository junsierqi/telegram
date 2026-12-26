#pragma once

#include "async/qt_request_context.h"
#include "backend/chat_backend.h"

#include <QImage>
#include <QObject>
#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace telegram_like::client::app_desktop {

// Presentation only: immutable media stays under the backend's permission checks.
class ProfileStoryVideoThumbnails final : public QObject {
public:
    using Publish = std::function<void(const std::string&, const QImage&, qint64)>;

    ProfileStoryVideoThumbnails(QObject* parent, std::shared_ptr<backend::ChatBackend> provider,
        std::function<bool()> context_valid);
    ~ProfileStoryVideoThumbnails() override;
    void sync(std::string source, const std::vector<backend::StoryItem>& stories, Publish publish);
    void cancel();
    [[nodiscard]] bool pending() const { return active_ != 0 || !pending_.empty(); }

private:
    struct Preview {
        QImage image;
        qint64 seconds = 0;
    };
    void pump();
    void remember(const std::string& id, Preview preview);

    std::shared_ptr<backend::ChatBackend> provider_;
    std::function<bool()> context_valid_;
    async::QtRequestContext requests_;
    std::shared_ptr<std::atomic<bool>> cancelled_;
    std::string source_;
    std::deque<std::string> pending_;
    std::map<std::string, Preview> cache_;
    std::deque<std::string> cache_order_;
    Publish publish_;
    int active_ = 0;
};

} // namespace telegram_like::client::app_desktop
