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
class LinkSharingController : public QObject {
public:
    enum class Domain { StoryAlbum, BusinessChatLink, InvitationLink };

    struct Source {
        Domain domain;
        std::string owner;
        std::string id;
        std::string conversation_id;
        std::string token;
    };

    struct Recipient {
        std::string key;
        backend::TextSendTarget target;
        std::string user_id;
        std::string name;
        bool saved = false;
    };
    struct PhotoContent {
        std::string captured_url;
        std::string filename;
        std::string mime_type;
        long long size_bytes = 0;
    };
    struct Prepared : backend::AckResult {
        std::vector<Recipient> recipients;
        std::string text;
        backend::TextFormatting formatting;
        backend::MessageSendOptions options;
        bool photo = false;
        std::string caption;
    };

    LinkSharingController(QObject* parent, std::shared_ptr<backend::ChatBackend> provider,
        Domain domain, std::string owner, std::string source_id, std::function<bool()> context_valid);
    LinkSharingController(QObject* parent, std::shared_ptr<backend::ChatBackend> provider,
        Source source, std::function<bool()> context_valid);
    LinkSharingController(QObject* parent, std::shared_ptr<backend::ChatBackend> provider,
        Source source, std::function<bool()> context_valid, PhotoContent photo);
    ~LinkSharingController() override;
    void load();
    void search(std::string query);
    void prepare(std::vector<Recipient> recipients, std::string comment,
        backend::TextFormatting formatting, backend::MessageSendOptions options,
        std::function<void(Prepared)> complete);
    void confirm_copy(std::function<void(backend::AckResult)> complete);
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
    Source source_;
    std::optional<PhotoContent> photo_;
    std::string actor_, session_, url_;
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
