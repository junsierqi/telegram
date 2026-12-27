#pragma once

#include "async/qt_request_context.h"
#include "backend/chat_backend.h"

#include <QObject>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace telegram_like::client::app_desktop {

// The view owns selection and presentation; Python remains the policy authority.
class StoryAlbumSharingController final : public QObject {
public:
    struct Recipient {
        std::string key;
        backend::TextSendTarget target;
        std::string user_id;
        std::string name;
        bool saved = false;
    };
    struct Prepared : backend::AckResult {
        std::vector<Recipient> recipients;
        std::string text;
        backend::TextFormatting formatting;
        backend::MessageSendOptions options;
    };

    StoryAlbumSharingController(QObject* parent, std::shared_ptr<backend::ChatBackend> provider,
        std::string owner, std::string album, std::function<bool()> context_valid);
    ~StoryAlbumSharingController() override;
    void load();
    void search(std::string query);
    void prepare(std::vector<Recipient> recipients, std::string comment,
        backend::TextFormatting formatting, backend::MessageSendOptions options,
        std::function<void(Prepared)> complete);
    void cancel();
    [[nodiscard]] const std::string& url() const { return url_; }
    [[nodiscard]] bool busy() const { return busy_; }
    std::function<void(std::vector<Recipient>, std::string)> loaded;
    std::function<void(bool)> busy_changed;

private:
    void begin_search();
    [[nodiscard]] bool valid() const;
    void set_busy(bool value);

    std::shared_ptr<backend::ChatBackend> provider_;
    std::string actor_, session_, owner_, album_, url_;
    std::function<bool()> context_valid_;
    async::QtRequestContext requests_;
    std::shared_ptr<std::atomic<bool>> cancelled_;
    std::vector<Recipient> recipients_;
    std::vector<std::string> blocked_;
    std::string query_;
    std::uint64_t query_revision_ = 0;
    bool busy_ = false;
    bool search_pending_ = false;
};

} // namespace telegram_like::client::app_desktop
