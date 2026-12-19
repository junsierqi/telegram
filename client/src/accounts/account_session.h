#pragma once

#include "backend/chat_backend.h"
#include "chat/chat_store.h"

#include <memory>
#include <string>

namespace telegram_like::client::accounts {

// Portable accepted-session lifetime. Adapters serialize access and marshal
// pushes onto their owner thread; neither a view nor a cache grants authority.
class AccountSession final {
public:
    static std::shared_ptr<AccountSession> adopt(std::string key,
        std::shared_ptr<backend::ChatBackend> provider, backend::LoginResult authentication,
        chat::ChatStore canonical_view);
    ~AccountSession();
    AccountSession(const AccountSession&) = delete;
    AccountSession& operator=(const AccountSession&) = delete;

    const std::string& key() const noexcept { return key_; }
    const std::shared_ptr<backend::ChatBackend>& provider() const noexcept { return provider_; }
    const backend::LoginResult& authentication() const noexcept { return authentication_; }
    chat::ChatStore& store() noexcept { return store_; }
    const chat::ChatStore& store() const noexcept { return store_; }
    chat::ChatStore fork_view();
    // Visibility belongs to the frontend; these helpers retain account ownership.
    bool inbox_tail_loaded(const std::string& conversation_id) const;
    std::string read_target(const std::string& conversation_id) const;
    bool settle_read(const std::string& scope, const std::string& conversation_id,
                     const backend::ConversationReadResult& result);
    bool settle_mentions(const std::string& scope, const backend::MessageMentionsResult& result);
    bool settle_preferences(const std::string& scope, const std::string& conversation_id,
                            const backend::AckResult& result);
    bool settle_text_send(const std::string& scope, const chat::PendingTextSend& intent,
                          const backend::MessageResult& result);
    bool settle_attachment_send(const std::string& scope, const chat::PendingAttachmentSend& intent,
                                const backend::MessageResult& result);
    bool settle_photo_album_send(const std::string& scope, const chat::PendingPhotoAlbumSend& intent,
                                 const backend::PhotoAlbumSendResult& result);
    bool settle_photo_album_forward(const std::string& scope, const chat::PendingPhotoAlbumForward& intent,
                                    const backend::PhotoAlbumForwardResult& result);
    bool settle_photo_album_forward_comment(const std::string& scope, const chat::PendingPhotoAlbumForward& intent,
                                            const backend::MessageResult& result);
    bool settle_message_forward(const std::string& scope, const chat::PendingMessageForward& intent,
                                const backend::MessageResult& result);
    bool settle_message_forward_comment(const std::string& scope, const chat::PendingMessageForward& intent,
                                        const backend::MessageResult& result);
    // Accepted capability metadata can stage local recovery while disconnected;
    // the provider/service must authenticate and authorize any later network send.
    const backend::AccountFeaturesResult* account_features() const;
    bool settle_account_features(const std::string& scope, const backend::AccountFeaturesResult& features);
    bool owns_local_identity() const;
    // Last accepted metadata may outlive a transient connection loss, never its identity.
    bool owns_identity() const;
    const backend::NotificationRules* notification_rules() const;
    bool settle_notification_rules(const std::string& scope, const backend::NotificationRules& rules);
    bool valid() const;
    bool accepts_push(const std::string& type, const std::string& envelope) const;
    void apply_background_push(const std::string& type, const std::string& envelope);
    // Local transport retirement only, never authoritative server logout.
    bool retire() noexcept;

private:
    template <typename Intent>
    bool settle_send(const std::string& scope, const Intent& intent,
                     const backend::MessageResult& result, bool allow_disconnected);
    AccountSession(std::string key, std::shared_ptr<backend::ChatBackend> provider,
                   backend::LoginResult authentication, chat::ChatStore canonical_view);
    bool binding_matches() const;
    std::string key_;
    std::shared_ptr<backend::ChatBackend> provider_;
    backend::LoginResult authentication_;
    chat::ChatStore store_;
    backend::NotificationRules notification_rules_;
    std::string notification_rules_scope_;
    backend::AccountFeaturesResult account_features_;
    std::string account_features_scope_;
    bool retired_ = false;
};

} // namespace telegram_like::client::accounts
