#pragma once

#include "backend/chat_backend.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace telegram_like::client::app_desktop {

struct PreviewReportAttempt { std::string conversation_id,reason,comment; bool accepted=false; };
// Isolated preview request trace; production providers always return an empty list.
[[nodiscard]] std::vector<PreviewReportAttempt> preview_report_attempts(const backend::ChatBackend& backend);

struct PreviewGroupPermissions {
    unsigned allowed=0x3fff; // text, nine media types, add members, pin, tags, info
    int slowmode_seconds=0;
};

struct PreviewInviteLink {
    std::string id,url,title;
    long long created_at_ms=0,expires_at_ms=0;
    int usage_limit=0,usage=0,requests=0;
    bool request_approval=false,permanent=false,revoked=false;
};
struct PreviewInviteLinkResult : backend::AckResult { PreviewInviteLink link; };

// Catalog data is explicit preview capability; real providers return no catalog.
enum class PreviewGiftKind { Premium, Stars };
struct PreviewGiftOffer {
    std::string id,title,price_label;
    PreviewGiftKind kind=PreviewGiftKind::Stars;
    int months=0;
    long long stars=0;
    bool sold_out=false;
    std::string artwork_attachment_id;
    long long converted_stars=0;
};
struct PreviewGiftCatalog {
    std::string recipient_id,sender_name;
    std::vector<PreviewGiftOffer> offers;
    long long stars_balance=0;
    bool can_send=false;
};
struct PreviewGiftAttempt {
    std::string recipient_id,offer_id,message;
    bool anonymous=false,accepted=false;
};
[[nodiscard]] std::optional<PreviewGiftCatalog> preview_gift_catalog(const backend::ChatBackend&,const std::string& recipient);
[[nodiscard]] backend::AckResult preview_send_gift(backend::ChatBackend&,const std::string& actor,const std::string& recipient,const std::string& offer,const std::string& message,bool anonymous);
[[nodiscard]] std::vector<PreviewGiftAttempt> preview_gift_attempts(const backend::ChatBackend&);

struct PreviewJoinRequest {
    std::string id,user_id,display_name,invite_link_id;
    long long requested_at_ms=0;
};

struct PreviewPeerDetails {
    std::string user_id;
    std::string username;
    std::string phone;
    std::string bio;
    std::string last_seen;
    bool online {false};
    bool contact {false};
    // UI-preview capability; absent for production providers until mapped.
    std::optional<bool> can_send;
    std::optional<bool> can_manage_ttl;
    std::optional<bool> can_manage;
    // Ownership is separate from generic administrative permissions.
    std::optional<bool> is_creator;
    std::optional<PreviewGroupPermissions> group_permissions;
    std::optional<std::vector<PreviewInviteLink>> invite_links;
    std::optional<std::vector<PreviewJoinRequest>> join_requests;
    std::optional<int> pending_requests_count;
    int auto_delete_seconds {0};
    std::optional<bool> sharing_disabled;
    bool sharing_disabled_by_peer=false,sharing_request_pending=false;
};

[[nodiscard]] std::shared_ptr<backend::ChatBackend> make_preview_backend(
    backend::SyncResult initial_state = {},
    std::string current_user = "alice");

[[nodiscard]] bool is_preview_backend(const backend::ChatBackend& backend);

// One-shot local UI-test outcome; returns false for every production provider.
[[nodiscard]] bool preview_plan_profile_update(backend::ChatBackend& backend,
    std::string error_code={},std::string error_message={},int delay_ms=0);

[[nodiscard]] backend::ConversationActionResult preview_create_channel(
    backend::ChatBackend& backend,
    const std::string& title,
    const std::string& description = {});

[[nodiscard]] PreviewInviteLinkResult preview_save_invite_link(backend::ChatBackend& backend,
    const std::string& conversation_id,const std::string& link_id,const std::string& title,
    long long expires_at_ms,int usage_limit,bool request_approval);
// Isolated creator-only request directory/actions; formal providers remain unavailable.
[[nodiscard]] bool preview_seed_join_requests(backend::ChatBackend&,const std::string& peer,std::vector<PreviewJoinRequest>);
[[nodiscard]] backend::ConversationActionResult preview_review_join_request(backend::ChatBackend&,const std::string& peer,const std::string& request,bool accept);

// Isolated scene setup only; never changes messages or runs a real service call.
[[nodiscard]] bool preview_seed_invite_activity(backend::ChatBackend& backend,
    const std::string& conversation_id,const std::string& link_id,
    int usage,int requests,long long created_at_ms,long long expires_at_ms);
[[nodiscard]] backend::AckResult preview_revoke_invite_link(backend::ChatBackend& backend,const std::string& conversation_id,const std::string& link_id);
[[nodiscard]] backend::AckResult preview_delete_invite_link(backend::ChatBackend& backend,const std::string& conversation_id,const std::string& link_id);

[[nodiscard]] backend::ConversationActionResult preview_set_group_permissions(backend::ChatBackend& backend,
    const std::string& conversation_id,PreviewGroupPermissions permissions);

// Local creator-only metadata editing; production providers return preview_required.
[[nodiscard]] backend::ConversationActionResult preview_edit_peer(backend::ChatBackend& backend,
    const std::string& conversation_id,const std::string& title,const std::string& description);

[[nodiscard]] backend::ConversationActionResult preview_set_auto_delete(
    backend::ChatBackend& backend,
    const std::string& conversation_id,
    int seconds);

// Isolated account-view simulation only. Cross-participant revocation is not
// modeled and returns an explicit error; production providers never execute it.
[[nodiscard]] backend::AckResult preview_remove_history(
    backend::ChatBackend& backend,
    const std::string& conversation_id,
    bool delete_chat,
    bool revoke_for_other);

// Scoped local default for future preview groups; never changes a formal
// provider or pretends that a server expires messages.
[[nodiscard]] int preview_default_history_ttl(const backend::ChatBackend& backend);
[[nodiscard]] backend::AckResult preview_set_default_history_ttl(backend::ChatBackend& backend,int seconds);
[[nodiscard]] backend::AckResult preview_apply_default_history_ttl(backend::ChatBackend& backend,const std::vector<std::string>& conversations);

// In-memory UI simulation only; production providers return preview_required.
[[nodiscard]] backend::AckResult preview_set_sharing_disabled(backend::ChatBackend& backend,const std::string& conversation_id,bool disabled,bool by_peer=false);

[[nodiscard]] PreviewPeerDetails preview_peer_details(
    const backend::ChatBackend& backend,
    const std::string& conversation_id);

[[nodiscard]] std::vector<backend::ContactEntry> preview_blocked_users(
    const backend::ChatBackend& backend);

}
