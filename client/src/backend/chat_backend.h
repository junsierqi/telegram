#pragma once

#include "backend/backend_models.h"
#include "backend/favorite_reaction.h"
#include "net/proxy_settings.h"
#include "backend/stars_history.h"
#include "backend/push_subscriptions.h"
#include "privacy/account_inactivity.h"
#include "backend/message_send_options.h"
#include "backend/message_forward_options.h"
#include "backend/text_send_operation.h"
#include "media/gif_catalog.h"
#include "media/sticker_catalog.h"
#include <cstddef>
#include <functional>
#include <memory>
#include <string_view>

namespace telegram_like::client::backend {

struct BackendCapabilities {
    bool account_password {false};
    bool phone_login {false};
    bool qr_login {false};
    bool broadcast_channels {false};
    bool remote_control {false};
    bool document_media_upload {false};
    bool attachment_send_options {false};
    bool account_inactivity {false};
    bool message_batch_delete {false};
    bool unread_mark {false};
    bool message_forward_options {false};
    bool message_mentions {false};
    bool stars_history {false};
};

class ChatBackend {
public:
    using PushHandler = std::function<void(const std::string&, const std::string&)>;
    using ChunkedUploadProgressCallback = std::function<void(std::size_t, std::size_t)>;
    virtual ~ChatBackend() = default;
    virtual media::StickerPage sticker_catalog_query(const media::StickerRequest& request) {
        media::StickerPage result;
        result.request = request;
        return result;
    }
    virtual std::optional<media::StickerItem> sticker_catalog_item(
        const std::string&, const std::string&, std::uint64_t, const std::string&) {
        return {};
    }
    virtual media::StickerActionResult sticker_catalog_action(const media::StickerAction&) {
        return {};
    }
    [[nodiscard]] virtual std::uint64_t sticker_catalog_change_sequence() const noexcept { return 0; }
    virtual media::GifPage gif_catalog_query(const media::GifRequest& request) {
        media::GifPage result;
        result.request = request;
        return result;
    }
    virtual std::optional<media::GifItem> gif_catalog_item(
        const std::string&, const std::string&, std::uint64_t, const std::string&) {
        return {};
    }
    virtual bool gif_catalog_set_saved(const std::string&, const std::string&,
        std::uint64_t, const media::GifItem&, bool) {
        return false;
    }
    // Local invalidation sequences; durable server revisions remain in domain models.
    [[nodiscard]] virtual std::uint64_t contacts_change_sequence() const noexcept { return 0; }
    [[nodiscard]] virtual std::uint64_t story_feed_change_sequence() const noexcept { return 0; }
    [[nodiscard]] virtual std::uint64_t gif_catalog_change_sequence() const noexcept { return 0; }
    [[nodiscard]] virtual BackendCapabilities capabilities() const noexcept = 0;
    virtual AckResult configure_connection(const net::ConnectionOptions& options) {
        if (options == net::ConnectionOptions{}) {
            return {true, {}, {}};
        }
        return {false, "unsupported_provider", "Configured connection routing is unavailable."};
    }
    virtual bool connect(const std::string& host, unsigned short port) = 0;
    virtual bool connect_tls(const std::string& host, unsigned short port, bool insecure_skip_verify = false, const std::string& server_name = {}) = 0;
    virtual void disconnect() = 0;
    virtual bool is_connected() const noexcept = 0;
    virtual void set_push_handler(PushHandler handler) = 0;
    [[nodiscard]] virtual PushSubscription subscribe_push(PushHandler) { return {}; }
    virtual void start_heartbeat(unsigned interval_ms) = 0;
    virtual void set_timeout_ms(unsigned ms) = 0;
    virtual LoginResult resume_session(const std::string&, const std::string&) {
        LoginResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Restoring an account session is unavailable.";
        return result;
    }
    virtual AckResult request_current_session_end() {
        return {false, "unsupported_provider", "Requesting session termination is unavailable."};
    }
    virtual AckResult end_current_session() {
        return {false, "unsupported_provider", "Ending this session is unavailable."};
    }
    virtual LoginResult login(const std::string& username, const std::string& password, const std::string& device_id) = 0;
    virtual LoginResult login_with_two_factor(const std::string& username, const std::string& password,
                                                const std::string& device_id, const std::string& code) {
        if (code.empty()) return login(username, password, device_id);
        LoginResult result;
        result.error_code = "unsupported";
        return result;
    }
    virtual RegisterResult register_user(const std::string& username, const std::string& password, const std::string& display_name, const std::string& device_id) = 0;
    virtual AckResult request_email_registration_code(const std::string&) {
        return {false, "unsupported", "Email registration is unavailable."};
    }
    virtual AckResult request_email_password_reset_code(const std::string&) {
        return {false, "unsupported", "Email password reset is unavailable."};
    }
    virtual AckResult reset_email_password(const std::string&, const std::string&, const std::string&, const std::string&) {
        return {false, "unsupported", "Email password reset is unavailable."};
    }
    virtual AckResult request_email_address_update_code(const std::string&) {
        return {false, "unsupported", "Changing your email is unavailable."};
    }
    virtual AckResult update_email_address(const std::string&, const std::string&, const std::string&, const std::string&) {
        return {false, "unsupported", "Changing your email is unavailable."};
    }
    virtual RegisterResult register_email(const std::string&, const std::string&, const std::string&,
                                          const std::string&, const std::string&) {
        RegisterResult result;
        result.error_code = "unsupported";
        result.error_message = "Email registration is unavailable.";
        return result;
    }
    virtual ProfileResult profile_get() = 0;
    virtual UserAvatarResult user_avatar(const std::string&) {
        UserAvatarResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "User avatars are unavailable.";
        return result;
    }
    virtual ProfileResult profile_update(const std::string& display_name) = 0;
    virtual ProfileResult profile_bio_update(const std::string&) {
        ProfileResult result;
        result.error_code = "unsupported";
        result.error_message = "Changing the bio is unavailable.";
        return result;
    }
    virtual ProfileUsernameCheckResult profile_username_check(const std::string&) {
        return {{false, "unsupported", "Username checks are unavailable."}, {}};
    }
    virtual ProfileResult profile_username_update(const std::string&) {
        ProfileResult result;
        result.error_code = "unsupported";
        result.error_message = "Changing the username is unavailable.";
        return result;
    }
    virtual UserSearchResult search_users(const std::string& query, int limit = 20) = 0;
    virtual MessagePinsResult message_pins(const MessagePinsQuery&) {
        MessagePinsResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual MessagePinsClearResult clear_message_pins(const std::string&, const std::string&, int) {
        MessagePinsClearResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual MessagePinResult set_message_pin_notify(const std::string&, const std::string&, bool) {
        MessagePinResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual MessageSearchResult search_messages(const std::string& query, const std::string& conversation_id = {}, int limit = 50, int offset = 0) = 0;
    virtual SavedMessageGroupsResult saved_message_groups(const std::string& = {}, int = 50) {
        SavedMessageGroupsResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Saved message groups are unavailable.";
        return result;
    }
    virtual SavedMessageGroupHistoryResult saved_message_group_history(
        const std::string&, const std::string& = {}, int = 50) {
        SavedMessageGroupHistoryResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Saved message group history is unavailable.";
        return result;
    }
    virtual SyncResult conversation_sync() = 0;
    virtual SyncResult conversation_sync_since(const std::vector<SyncCursor>& cursors) = 0;
    virtual SyncResult conversation_history_page(const std::string& conversation_id, const std::string& before_message_id = {}, int limit = 50) = 0;
    virtual MessageResult send_message(const std::string& conversation_id, const std::string& text, bool silent = false, long long scheduled_at_ms = 0) = 0;
    virtual MessageResult send_formatted_message(const std::string&, const std::string&, const std::string&,
                                                 const TextFormatting&, bool, long long) {
        MessageResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    // Optional durable text contract. Unsupported providers must never send a
    // replacement unkeyed message after an uncertain acknowledgement.
    virtual MessageResult send_text_once(const std::string&, const std::string&, const std::string&,
                                         const MessageSendOptions& = {}, const TextFormatting& = {}) {
        MessageResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Reliable text sending is unavailable with this provider.";
        return result;
    }
    virtual TextSendPreflight preflight_text_send(const std::vector<TextSendTarget>&, const std::string&,
        const MessageSendOptions& = {}, const TextFormatting& = {}) {
        TextSendPreflight result;
        result.error_code = "unsupported_provider";
        result.error_message = "Checking these message recipients is unavailable with this provider.";
        return result;
    }
    virtual TextSendPreflight preflight_photo_send(const PhotoSendPreflightRequest&) {
        TextSendPreflight result;
        result.error_code = "unsupported_provider";
        result.error_message = "Checking these photo recipients is unavailable with this provider.";
        return result;
    }
    virtual MessageResult send_contact_card(const std::string&, const std::string&) {
        MessageResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual MessageResult send_contact_card_once(const std::string&, const ContactCard&, const std::string&) {
        MessageResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Reliable contact sending is unavailable with this provider.";
        return result;
    }
    virtual MessageResult service_command(const std::string& conversation_id, const std::string& command) = 0;
    virtual MessageResult reply_message(const std::string& conversation_id, const std::string& reply_to_message_id, const std::string& text, bool silent = false, long long scheduled_at_ms = 0) = 0;
    virtual MessageResult forward_message(const std::string& source_conversation_id, const std::string& source_message_id, const std::string& target_conversation_id) = 0;
    virtual MessageResult forward_message_with_options(
            const std::string& source_conversation_id, const std::string& source_message_id,
            const std::string& target_conversation_id, const MessageForwardOptions& options) {
        if (options.is_default()) {
            return forward_message(source_conversation_id, source_message_id, target_conversation_id);
        }
        MessageResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Forwarding options are unavailable for this provider.";
        return result;
    }

    virtual MessageReactionResult toggle_reaction(const std::string& conversation_id, const std::string& message_id, const std::string& emoji) = 0;
    virtual MessagePinResult set_message_pin(const std::string& conversation_id, const std::string& message_id, bool pinned) = 0;
    virtual MessagePinResult set_message_pin_scoped(
        const std::string&, const std::string&, bool, MessagePinScope) {
        MessagePinResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual MessageResult send_attachment(const std::string& conversation_id, const std::string& caption, const std::string& filename, const std::string& mime_type, const std::string& content) = 0;
    virtual MessageResult send_attachment_chunked(const std::string& conversation_id, const std::string& caption, const std::string& filename, const std::string& mime_type, const std::string& content, ChunkedUploadProgressCallback progress = {}, std::size_t chunk_size = 256 * 1024) = 0;
    virtual MessageResult send_configured_attachment(const std::string& conversation_id, const std::string& caption,
        const std::string& filename, const std::string& mime_type, const std::string& content,
        const MessageSendOptions& options, const TextFormatting& formatting,
        ChunkedUploadProgressCallback progress = {}, std::size_t chunk_size = 256 * 1024,
        const media::DocumentMedia* attributes = nullptr) {
        if (!options.clear_draft || options.media_clear_draft.has_value()) {
            return send_options_error(options);
        }
        if (options.is_default() && formatting.empty()) {
            if (attributes) {
                return send_attachment_chunked_with_document_media(
                    conversation_id, caption, filename, mime_type, content, *attributes, progress, chunk_size);
            }
            return send_attachment_chunked(conversation_id, caption, filename, mime_type, content, progress, chunk_size);
        }
        MessageResult result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    // Optional capability. Existing providers keep their ordinary upload API;
    // an advertising provider must preserve attributes in ACK/sync/persistence.
    virtual MessageResult send_attachment_with_document_media(
        const std::string&, const std::string&, const std::string&, const std::string&,
        const std::string&, const media::DocumentMedia& attributes) {
        return document_media_error(attributes);
    }
    virtual MessageResult send_attachment_chunked_with_document_media(
        const std::string&, const std::string&, const std::string&, const std::string&,
        const std::string&, const media::DocumentMedia& attributes,
        ChunkedUploadProgressCallback = {}, std::size_t = 256 * 1024) {
        return document_media_error(attributes);
    }
    // Optional provider-neutral contract. Legacy providers never silently drop options.
    virtual MessageResult send_attachment_with_options(
        const std::string& peer, const std::string& caption, const std::string& filename,
        const std::string& mime, const std::string& content, const MessageSendOptions& options,
        std::optional<media::DocumentMedia> attributes = std::nullopt) {
        if (!options.is_default()) {
            return send_attachment_chunked_with_options(peer, caption, filename, mime, content,
                                                        options, std::move(attributes));
        }
        return attributes
            ? send_attachment_with_document_media(peer, caption, filename, mime, content, *attributes)
            : send_attachment(peer, caption, filename, mime, content);
    }
    virtual MessageResult send_attachment_chunked_with_options(
        const std::string& peer, const std::string& caption, const std::string& filename,
        const std::string& mime, const std::string& content, const MessageSendOptions& options,
        std::optional<media::DocumentMedia> attributes = std::nullopt,
        ChunkedUploadProgressCallback progress = {}, std::size_t chunk_size = 256 * 1024) {
        if (!valid_message_send_options(options) || !options.clear_draft
            || (!options.is_default() && !capabilities().attachment_send_options)) {
            return send_options_error(options);
        }
        return send_configured_attachment(peer, caption, filename, mime, content, options, {},
                                          std::move(progress), chunk_size, attributes ? &*attributes : nullptr);
    }
    virtual AttachmentFetchResult fetch_attachment(const std::string& attachment_id) = 0;
    virtual AckResult mark_read(const std::string& conversation_id, const std::string& message_id) = 0;
    virtual MessageMediaReadResult mark_message_media_read(const MessageMediaReadTarget&) {
        MessageMediaReadResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual MessageMentionsResult mark_message_mentions_read(
            const std::string&, const std::vector<std::string>&) {
        MessageMentionsResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConversationReadResult mark_read_with_state(
            const std::string& conversation_id, const std::string& message_id) {
        ConversationReadResult result;
        static_cast<AckResult&>(result) = mark_read(conversation_id, message_id);
        result.conversation_id = conversation_id;
        result.last_read_message_id = message_id;
        return result;
    }
    virtual AckResult send_typing_pulse(const std::string& conversation_id, bool is_typing) = 0;
    virtual MessageResult edit_message(const std::string& conversation_id, const std::string& message_id, const std::string& new_text) = 0;
    virtual MessageResult edit_formatted_message(const std::string&, const std::string&, const std::string&,
                                                 const TextFormatting&) {
        MessageResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual AckResult delete_message(const std::string& conversation_id, const std::string& message_id) = 0;
    virtual ContactListResult list_contacts() = 0;
    virtual ContactListResult add_contact(const std::string& target_user_id) = 0;
    virtual ContactListResult remove_contact(const std::string& target_user_id) = 0;
    virtual ContactListResult remove_contacts(const std::vector<std::string>&) {
        return {false, {}, "unsupported_provider", "Removing selected contacts is unavailable for this provider."};
    }
    virtual ContactListResult edit_contact(const std::string& target_user_id, const std::string& display_name) = 0;
    virtual ContactListResult add_contact_with_alias(const std::string& target_user_id, const std::string& display_name) {
        auto result = add_contact(target_user_id);
        if (result.ok && !display_name.empty()) return edit_contact(target_user_id, display_name);
        return result;
    }
    virtual ContactShareResult share_contact(const std::string& target_user_id) = 0;
    virtual ContactListResult save_contact_with_note(const std::string&, const std::string&,
                                                     const ContactNote&, bool) {
        return {false, {}, "unsupported_provider", {}};
    }
    virtual AccountSettingsResult account_settings_get() = 0;
    virtual AccountSettingsResult set_group_invite_privacy(const std::string&,
        const std::optional<GroupInviteExceptions>& = std::nullopt) {
        AccountSettingsResult result;
        result.error_code = "unsupported";
        result.error_message = "Group invitation privacy is unavailable.";
        return result;
    }
    virtual AccountSettingsResult account_settings_update(bool notifications_enabled, bool message_preview_enabled, const std::string& who_can_add_to_groups, const std::string& phone_number_visibility, bool two_step_verification_enabled, bool passcode_lock_enabled, const std::string& proxy_mode, const std::string& proxy_host, int proxy_port, const std::string& proxy_secret) = 0;
    virtual StarsHistoryResult stars_history_get(const StarsHistoryRequest&) {
        StarsHistoryResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Transaction history is unavailable.";
        return result;
    }
    virtual StarsReceiptResult stars_receipt_get(const std::string&) {
        StarsReceiptResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Transaction details are unavailable.";
        return result;
    }
    virtual AccountFeaturesResult account_features_get() = 0;
    virtual AccountFeaturesResult account_features_update(const std::string& emoji_status, const std::string& story_title, const std::string& story_text, const std::string& gift_title, const std::string& gift_recipient_user_id) = 0;
    virtual ConversationActionResult create_conversation(const std::vector<std::string>& participant_user_ids, const std::string& title) = 0;
    virtual ConversationActionResult create_group(const std::vector<std::string>& participants, const std::string& title,
                                                   std::optional<int> auto_delete_seconds) {
        if (auto_delete_seconds) return {false, {}, "unsupported_provider", {}};
        return create_conversation(participants, title);
    }
    virtual ConversationActionResult open_direct_conversation(const std::string&) {
        return {false, {}, "unsupported_provider", {}};
    }
    virtual ConversationActionResult open_support_conversation() {
        return {false, {}, "unsupported_provider", "Support chat is unavailable for this provider."};
    }
    virtual ConversationActionResult create_channel(const std::string&, const std::string&, const std::string&) {
        return {false, {}, "unsupported", "Channel creation is unavailable."};
    }
    virtual ConversationActionResult create_group_with_avatar(const std::vector<std::string>&,
        const std::string&, std::optional<int>, const std::string&) {
        return {false, {}, "unsupported_provider", {}};
    }
    virtual ConversationActionResult create_channel_with_avatar(const std::string&, const std::string&,
        const std::string&, const std::string&) {
        return {false, {}, "unsupported_provider", {}};
    }
    virtual GroupPolicyResult group_policy(const std::string&, const std::optional<GroupPolicy>& = std::nullopt) {
        return {false, {}, "unsupported_provider", {}};
    }
    virtual GroupMemberTags group_member_tags(const std::string&, const std::optional<GroupMemberTagUpdate>& = {}) {
        return {};
    }
    virtual ConversationActionResult update_channel_profile(const std::string&, const std::string&, const std::string&, const std::string&) {
        return {false, {}, "unsupported", "Channel editing is unavailable."};
    }
    virtual ConversationActionResult update_group_profile(const std::string&, const std::string&, const std::string&, int) {
        return {false, {}, "unsupported", "Group editing is unavailable."};
    }
    virtual ConversationActionResult transfer_channel_ownership(const std::string&, const std::string&) {
        return {false, {}, "unsupported", "Channel ownership transfer is unavailable."};
    }
    virtual ChannelLookupResult lookup_channel(const std::string&) {
        ChannelLookupResult result;
        result.error_message = "Channel search is unavailable.";
        return result;
    }
    virtual ConversationActionResult join_channel(const std::string&) {
        return {false, {}, "unsupported", "Joining channels is unavailable."};
    }
    virtual ConversationInviteSourceResult conversation_invite_source(
        const std::string& conversation_id, const std::string& invite_id, const std::string& token) {
        ConversationInviteSourceResult result;
        result.error_code = "unsupported";
        result.error_message = "Invitation sharing is unavailable.";
        return result;
    }

    virtual CreateConversationInviteResult ensure_primary_conversation_invite(const std::string&) {
        return {{false, "unsupported", "Primary invitations are unavailable."}, {}, {}};
    }
    virtual CreateConversationInviteResult create_conversation_invite(const std::string&, bool, long long) {
        return {{false, "unsupported", "Invitations are unavailable."}, {}, {}};
    }
    virtual ConversationInvitesResult conversation_invites(const std::string&) {
        return {{false, "unsupported", "Invitations are unavailable."}, {}};
    }
    virtual AckResult revoke_conversation_invite(const std::string&, const std::string&) {
        return {false, "unsupported", "Invitations are unavailable."};
    }
    virtual RedeemConversationInviteResult redeem_conversation_invite(const std::string&) {
        return {{false, "unsupported", "Invitations are unavailable."}, false, {}};
    }
    virtual ConversationJoinRequestsResult conversation_join_requests(const std::string&) {
        return {{false, "unsupported", "Join requests are unavailable."}, {}};
    }
    virtual AckResult resolve_conversation_join_request(const std::string&, const std::string&, bool) {
        return {false, "unsupported", "Join requests are unavailable."};
    }
    virtual ConversationActionResult add_conversation_participant(const std::string& conversation_id, const std::string& user_id) = 0;
    virtual ConversationActionResult remove_conversation_participant(const std::string& conversation_id, const std::string& user_id) = 0;
    virtual ConversationActionResult leave_conversation(const std::string& conversation_id, bool confirmed) = 0;
    virtual AckResult report_conversation(const std::string& conversation_id, const std::string& reason, const std::string& comment = {}) = 0;
    virtual AckResult report_messages(const std::string&, const std::vector<std::string>&,
                                      const std::string&, const std::string& = {}) {
        return {false,"unsupported_provider",{}};
    }
    virtual SharedMediaPageResult shared_media_page(const std::string& conversation_id, const std::string& kind, int offset = 0, int limit = 30) = 0;
    virtual SessionCallSettingsResult session_call_settings(std::optional<bool> = {}) {
        SessionCallSettingsResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual LanguageDirectoryResult available_languages() {
        LanguageDirectoryResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual LanguagePackResult language_pack(const std::string&) {
        LanguagePackResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual LanguagePackDifferenceResult language_pack_difference(const std::string&, std::uint32_t) {
        LanguagePackDifferenceResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual DeviceListResult list_devices() = 0;
    virtual DeviceListResult revoke_device(const std::string& device_id) = 0;
    virtual DeviceListResult update_device_trust(const std::string& device_id, bool trusted) = 0;
    virtual PresenceResult presence_query(const std::vector<std::string>& user_ids) = 0;
    virtual AckResult heartbeat_ping() = 0;
    virtual AckResult phone_otp_request(const std::string& phone_number) = 0;
    virtual PhoneOtpChallengeResult phone_otp_challenge(const std::string&) {
        PhoneOtpChallengeResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Phone sign-in is unavailable for this provider.";
        return result;
    }
    virtual LoginResult phone_otp_verify(const std::string& phone_number, const std::string& code, const std::string& device_id, const std::string& display_name = {}) = 0;
    virtual LoginResult phone_otp_verify_with_two_factor(const std::string& phone_number, const std::string& code,
                                                        const std::string& device_id, const std::string& display_name,
                                                        const std::string& factor) {
        if (factor.empty()) return phone_otp_verify(phone_number, code, device_id, display_name);
        LoginResult result;
        result.error_code = "unsupported";
        return result;
    }
    virtual LoginResult phone_otp_sign_in(const PhoneOtpSignInRequest&) {
        LoginResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Phone signup is unavailable for this provider.";
        return result;
    }
    virtual TwoFaStatusResult two_fa_status() {
        return {false, false, "Authenticator codes are unavailable for this account service."};
    }
    virtual TwoFaSetupResult two_fa_begin_enable() = 0;
    virtual AckResult two_fa_confirm_enable(const std::string& code) = 0;
    virtual AckResult two_fa_disable(const std::string& code) = 0;
    virtual privacy::AccountInactivityResult account_inactivity_get() {
        return privacy::account_inactivity_unavailable();
    }
    virtual privacy::AccountInactivityResult account_inactivity_update(const privacy::AccountInactivitySnapshot&, int) {
        return privacy::account_inactivity_unavailable();
    }
    virtual AccountExportResult account_export() = 0;
    virtual AccountArchiveIndex account_archive_index(const std::string&, bool, const std::vector<std::string>&) {
        AccountArchiveIndex result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    virtual StoryResult mark_story_read(const std::string&, bool = true) {
        StoryResult result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    virtual StoryResult publish_story(const StoryOptions&, const std::string&) {
        StoryResult result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    virtual StoryListResult list_stories(const std::string&, const std::string&, const std::string& = {}) {
        StoryListResult result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    virtual StoryMediaResult story_media(const std::string& id, bool mark_viewed) {
        StoryMediaResult result;
        static_cast<StoryPhotoResult&>(result) = story_photo(id, mark_viewed);
        return result;
    }
    virtual StoryPhotoResult story_photo(const std::string&, bool) {
        StoryPhotoResult result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    virtual StoryResult manage_story(const std::string&, const std::string&) {
        StoryResult result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    virtual AckResult manage_stories(const std::vector<std::string>&, StoryManageOperation) {
        return {false, "unsupported_message_type", "Story management is unavailable for this provider."};
    }
    virtual StoryResult set_story_like(const std::string&, bool) { return {}; }
    virtual StoryResult story_details(const std::string&) { return {}; }
    virtual StoryAlbums story_albums(const std::string&, const std::optional<StoryAlbumMutation>& = {}) { return {}; }
    virtual StoryAlbumLink story_album_link(const std::string&, const std::string&) { return {}; }
    virtual StoryAlbumLink resolve_story_album_link(const std::string&) { return {}; }
    virtual StoryAlbums reorder_story_albums(const std::string&, long long, const std::vector<std::string>&) { return {}; }
    virtual MessageResult send_story_reply(const std::string&, const std::string&, const std::string&,
        const TextFormatting& = {}) { return {}; }
    virtual StoryViewers story_viewers(const std::string&, bool, const std::string& = {}) { return {}; }
    virtual NotificationToneCatalog notification_tones() {
        NotificationToneCatalog result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual NotificationToneResult upload_notification_tone(const std::string&, const std::string&, const std::string&) {
        NotificationToneResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual NotificationToneResult notification_tone(const std::string&) {
        NotificationToneResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual NotificationToneCatalog remove_notification_tone(const std::string&) {
        NotificationToneCatalog result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual NotificationToneResult save_notification_tone(const std::string&, const std::string&) {
        NotificationToneResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual NotificationActivityPage notification_activity(const std::string& = {}, int = 100) {
        NotificationActivityPage result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual NotificationActivityPage notification_activity_event(
        const std::string&, const std::string&, const std::string&) {
        NotificationActivityPage result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual NotificationActivityPage read_notification_activity(
        const std::string&, const std::string&, const std::vector<std::string>&) {
        NotificationActivityPage result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual FavoriteReactionSettings favorite_reaction_settings(
        const std::optional<FavoriteReactionSettingsUpdate>& = std::nullopt) {
        FavoriteReactionSettings result;
        result.error_code = "unsupported_provider";
        result.error_message = "Favorite reaction preferences are unavailable.";
        return result;
    }
    virtual ReactionNotificationSettings reaction_notification_settings(
        const std::optional<ReactionNotificationSettingsUpdate>& = {}) {
        ReactionNotificationSettings result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual NotificationActorPolicyResult notification_actor_policy(const std::string&) {
        NotificationActorPolicyResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual NotificationRules notification_rules(const std::optional<NotificationRulesUpdate>& = {}) {
        NotificationRules result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    virtual BusinessHours business_hours(const std::optional<BusinessHoursUpdate>& = {}) { return {}; }
    virtual BusinessAutomation business_automation(const std::string&,
        const std::optional<BusinessAutomationRule>& = {}) { return {}; }
    virtual BusinessLinks business_links(const std::optional<BusinessLinkMutation>& = {}) { return {}; }
    virtual BusinessLinkResolution resolve_business_link(const std::string&) { return {}; }
    virtual BusinessBots business_bot_settings(const std::optional<BusinessBotsUpdate>& = {}) {
        BusinessBots result;
        result.error_code = "unsupported_provider";
        result.error_message = "Business bot settings are unavailable.";
        return result;
    }
    virtual BusinessBotChat business_bot_chat(const std::string&,
        const std::optional<BusinessBotChatUpdate>& = {}) {
        BusinessBotChat result;
        result.error_code = "unsupported_provider";
        result.error_message = "Business bot chat controls are unavailable.";
        return result;
    }
    virtual BusinessBotConnections business_bot_connections(const BusinessBotConnectionsQuery& = {}) {
        BusinessBotConnections result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot message connections are unavailable.";
        return result;
    }
    virtual BusinessBotEvents business_bot_events(const BusinessBotEventsQuery&) {
        BusinessBotEvents result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot text events are unavailable.";
        return result;
    }
    virtual BusinessBotDeletion business_bot_delete_messages(const BusinessBotDeleteRequest&) {
        BusinessBotDeletion result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot sent-message deletion is unavailable.";
        return result;
    }
    virtual BusinessBotRead business_bot_mark_read(const BusinessBotReadRequest&) {
        BusinessBotRead result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot mark-read is unavailable.";
        return result;
    }
    virtual BusinessBotReply business_bot_reply(const BusinessBotTextReply&) {
        BusinessBotReply result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot text replies are unavailable.";
        return result;
    }
    virtual BusinessBotLookup lookup_business_bots(const std::string&) {
        BusinessBotLookup result;
        result.error_code = "unsupported_provider";
        result.error_message = "Business bot lookup is unavailable.";
        return result;
    }
    virtual BusinessIntro business_intro(const std::optional<BusinessIntroUpdate>& = {}) { return {}; }
    virtual BusinessLocation business_location(const std::optional<BusinessLocationUpdate>& = {}) { return {}; }
    virtual BirthdaySettings birthday(const std::optional<BirthdayUpdate>& = {}) { return {}; }
    virtual BusinessTimezones business_timezones() { return {}; }
    virtual PeerBusinessHours peer_business_hours(const std::string&) { return {}; }
    virtual PeerProfileDetails peer_profile_details(const std::string&) { return {}; }
    virtual QuickReplies list_quick_replies() { return {}; }
    virtual QuickReply quick_reply(const std::string&, const std::optional<QuickReplyUpdate>& = {}) { return {}; }
    virtual QuickReplyPhotoUploadResult upload_quick_reply_photo(
        const std::string&, const QuickReplyUpdate&, const std::string&, const std::string&, const std::string&,
        ChunkedUploadProgressCallback = {}, std::size_t = 256 * 1024) {
        QuickReplyPhotoUploadResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Photo templates are unavailable for this account service.";
        return result;
    }
    virtual QuickReplyPhotoBatchUploadResult upload_quick_reply_photos(
        const std::string&, const QuickReplyUpdate&, const std::vector<QuickReplyPhotoUploadPart>&,
        const std::string&, ChunkedUploadProgressCallback = {}, std::size_t = 256 * 1024) {
        QuickReplyPhotoBatchUploadResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Saving multiple template photos is unavailable for this account service.";
        return result;
    }
    virtual QuickReplyPhotoBatchUploadResult upload_quick_reply_photo_album(
        const std::string&, const QuickReplyUpdate&, const std::vector<QuickReplyPhotoUploadPart>&,
        const std::string&, ChunkedUploadProgressCallback = {}, std::size_t = 256 * 1024) {
        QuickReplyPhotoBatchUploadResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Saving template photo albums is unavailable for this account service.";
        return result;
    }
    virtual QuickReplySendResult send_quick_reply(const std::string&, const std::string&, long long, const std::string&) { return {}; }
    virtual QuickReplyMediaUploadResult upload_quick_reply_file(
        const std::string&, const QuickReplyUpdate&, const std::string&, const std::string&,
        const std::string&, const std::string&, ChunkedUploadProgressCallback = {},
        std::size_t = 256 * 1024) {
        QuickReplyMediaUploadResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "File templates are unavailable for this account service.";
        return result;
    }
    virtual QuickReplyMediaUploadResult upload_quick_reply_voice(
        const std::string&, const QuickReplyUpdate&, const std::string&, const std::string&,
        const std::string&, ChunkedUploadProgressCallback = {}, std::size_t = 256 * 1024) {
        QuickReplyMediaUploadResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Voice templates are unavailable for this account service.";
        return result;
    }
    virtual QuickReplyMediaUploadResult upload_quick_reply_video_note(
        const std::string&, const QuickReplyUpdate&, const std::string&, const std::string&,
        const std::string&, ChunkedUploadProgressCallback = {}, std::size_t = 256 * 1024) {
        QuickReplyMediaUploadResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Video message templates are unavailable for this account service.";
        return result;
    }
    virtual EmojiStatus emoji_status(const std::optional<EmojiStatusUpdate>& = {}) {
        EmojiStatus status;
        status.error_code = "unsupported_message_type";
        return status;
    }
    virtual EmojiStatusCatalog emoji_status_catalog(const std::string&) {
        EmojiStatusCatalog result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    [[nodiscard]] virtual std::uint64_t emoji_status_catalog_change_sequence() const noexcept {
        return sticker_catalog_change_sequence();
    }
    virtual VoicePrivacy voice_privacy(const std::optional<VoicePrivacyUpdate>& = {}) { return {}; }
    virtual PresencePrivacy presence_privacy(const std::optional<PeoplePrivacyRule>& = {}) { return {}; }
    virtual PrivateReadTime private_read_time(const std::string&, const std::string&) { return {}; }
    virtual PeoplePrivacy call_privacy(const std::optional<PeoplePrivacyRule>& = {}) { return {}; }
    virtual PeoplePrivacy forward_privacy(const std::optional<PeoplePrivacyRule>& = {}) { return {}; }
    virtual PeoplePrivacy profile_photo_privacy(const std::optional<PeoplePrivacyRule>& = {}) { return {}; }
    virtual PeoplePrivacy profile_bio_privacy(const std::optional<PeoplePrivacyRule>& = {}) { return {}; }
    virtual MessagePrivacy message_privacy(const std::optional<MessagePrivacyUpdate>& = {}) { return {}; }
    virtual AckResult account_delete(const std::string& password, const std::string& two_fa_code = {}) = 0;
    virtual BlockedUsersResult list_blocked_users() {
        return {false, {}, "unsupported", "Blocked users are unavailable for this account service."};
    }
    virtual AckResult block_user(const std::string& target_user_id) = 0;
    virtual AckResult unblock_user(const std::string& target_user_id) = 0;
    virtual AckResult set_conversation_mute(const std::string& conversation_id, long long muted_until_ms) = 0;
    virtual DraftListResult list_drafts() { return {false, {}, "unsupported"}; }
    virtual AckResult save_draft(const std::string& conversation_id, const std::string& text, const std::string& reply_to_message_id = {}) = 0;
    virtual AckResult save_formatted_draft(const ConversationDraft&) {
        return {false,"unsupported_provider",{}};
    }
    virtual AckResult clear_draft(const std::string& conversation_id) = 0;
    virtual AckResult set_conversation_pinned(const std::string& conversation_id, bool pinned) = 0;
    virtual AckResult set_conversation_archived(const std::string& conversation_id, bool archived) = 0;
    virtual AckResult set_conversation_unread_mark(const std::string&, bool) {
        AckResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual AckResult update_profile_avatar(const std::string& attachment_id) = 0;
    virtual PersonalChannelResult personal_channel() {
        PersonalChannelResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual PersonalChannelResult update_personal_channel(const std::string&, long long) {
        PersonalChannelResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ProfilePhotosResult profile_photos() {
        ProfilePhotosResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ProfilePhotosResult delete_profile_photo(const std::string&, long long) {
        ProfilePhotosResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual AckResult update_conversation_avatar(const std::string& conversation_id, const std::string& attachment_id) = 0;
    virtual AvatarUploadResult upload_avatar(const std::string&, const std::string&) {
        return {{false, "unsupported", "Uploading photos is unavailable."}, {}};
    }
    virtual PollActionResult create_poll(const std::string& conversation_id, const std::string& question, const std::vector<std::string>& options, bool multiple_choice = false) = 0;
    virtual PollActionResult create_configured_poll(const std::string&, const std::string&,
        const std::vector<std::string>&, bool, const PollSettings&) {
        PollActionResult result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    virtual PollActionResult get_poll(const std::string&, const std::string&) {
        PollActionResult result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    virtual PollVotersResult poll_voters(const std::string&, const std::string&, int, int, int) { return {}; }
    virtual PollActionResult add_poll_option(const std::string&, const std::string&, const std::string&) {
        return {};
    }
    virtual MessageResult create_checklist(const std::string&, const std::string&,
        const std::vector<std::string>&, bool, bool, bool, long long) {
        MessageResult result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    virtual MessageResult checklist(const std::string&, const std::string&,
        const std::optional<ChecklistUpdate>& = {}) {
        MessageResult result;
        result.error_code = "unsupported_message_type";
        return result;
    }
    virtual PollActionResult vote_poll(const std::string& conversation_id, const std::string& message_id, const std::vector<int>& option_indices) = 0;
    virtual PollActionResult close_poll(const std::string& conversation_id, const std::string& message_id) = 0;
    virtual RemoteSessionStateResult remote_invite(const std::string& requester_device_id, const std::string& target_device_id) = 0;
    virtual RemoteRelayAssignmentResult remote_approve(const std::string& remote_session_id) = 0;
    virtual RemoteSessionTerminatedResult remote_reject(const std::string& remote_session_id) = 0;
    virtual RemoteSessionTerminatedResult remote_cancel(const std::string& remote_session_id) = 0;
    virtual RemoteSessionTerminatedResult remote_terminate(const std::string& remote_session_id) = 0;
    virtual RemoteSessionTerminatedResult remote_disconnect(const std::string& remote_session_id, const std::string& reason = "peer_disconnected") = 0;
    virtual RemoteRendezvousResult remote_rendezvous_request(const std::string& remote_session_id) = 0;
    virtual CallStateResult call_invite(const std::string& callee_user_id, const std::string& callee_device_id, const std::string& kind) = 0;
    virtual CallStateResult call_accept(const std::string& call_id) = 0;
    virtual CallStateResult call_invite_with_options(const std::string& user, const std::string& device,
                                                   const std::string& kind, const CallOptions& options) {
        if (!options.membership_lease && options.request_id.empty()) {
            return call_invite(user, device, kind);
        }
        CallStateResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual CallStateResult call_accept_with_options(const std::string& id, const CallOptions& options) {
        if (!options.membership_lease) {
            return call_accept(id);
        }
        CallStateResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual CallStateResult call_heartbeat(const std::string&) {
        CallStateResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual CallStateResult get_call(const std::string&) {
        CallStateResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual CallStateResult get_call_request(const std::string&) {
        CallStateResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual PendingCallsResult pending_calls() {
        PendingCallsResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual CallStateResult call_decline(const std::string& call_id) = 0;
    virtual CallStateResult call_decline_with_reason(const std::string& call_id, const std::string& reason) {
        if (reason == "declined") {
            return call_decline(call_id);
        }
        CallStateResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual CallStateResult call_end(const std::string& call_id) = 0;
    virtual CallRendezvousResult call_media_rendezvous(const std::string&) {
        CallRendezvousResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    [[nodiscard]] virtual std::uint64_t conversation_calls_change_sequence() const noexcept { return 0; }
    virtual ConversationCallsResult list_conversation_calls(const std::string& = {}) {
        ConversationCallsResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConversationCallResult get_conversation_call(const std::string&) {
        ConversationCallResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConversationCallResult start_conversation_call(const std::string&, const std::string&) {
        ConversationCallResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConversationCallResult join_conversation_call(const std::string&, const std::string&) {
        ConversationCallResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConversationCallResult end_conversation_call(const std::string&, const std::string&, long long) {
        ConversationCallResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceResult create_conference(const std::string&, const std::vector<std::string>&) {
        ConferenceResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceResult create_conference_with_options(
            const std::string& title, const std::vector<std::string>& invited,
            const std::vector<std::string>& video_users) {
        if (video_users.empty()) {
            return create_conference(title, invited);
        }
        ConferenceResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceInvitationsResult pending_conference_invitations() {
        ConferenceInvitationsResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceCallInvitation get_conference_invitation(const std::string&) {
        ConferenceCallInvitation result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceCallInvitation decline_conference_invitation(const std::string&, const std::string&) {
        ConferenceCallInvitation result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceResult accept_conference_invitation(const std::string&) {
        ConferenceResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceResult join_conference(const std::string&, const std::string&) {
        ConferenceResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferencePreview preview_conference(const std::string&, const std::string&) {
        ConferencePreview result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceResult create_conference_link(const std::string&) {
        ConferenceResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceResult rotate_conference_link(const std::string&, long long) {
        ConferenceResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceMembershipResult get_conference_membership(const std::string&) {
        ConferenceMembershipResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceResult get_conference(const std::string&) {
        ConferenceResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceResult update_conference_media_state(const std::string&, long long, bool, bool) {
        ConferenceResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceMediaResult conference_media_rendezvous(const std::string&, bool = false) {
        ConferenceMediaResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceResult leave_conference(const std::string&) {
        ConferenceResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual AckResult release_conference_membership(const std::string&, std::uint64_t) {
        return {false, "unsupported_provider", {}};
    }
    virtual ConferenceResult end_conference(const std::string&, long long) {
        ConferenceResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConferenceResult revoke_conference_link(const std::string&, long long) {
        ConferenceResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual CallHistoryResult list_call_history(const std::string&, int) {
        return {false, {}, {}, "unsupported_provider", {}};
    }
    virtual AckResult delete_call_history(const std::string&, bool, bool) {
        return {false, "unsupported_provider", {}};
    }
    virtual AckResult delete_call_history_entries(const std::vector<std::string>&, bool) {
        return {false, "unsupported_provider", {}};
    }
    virtual ChatFoldersResult get_chat_folders() {
        return {false, 0, {}, "unsupported_provider", {}};
    }
    virtual ChatFoldersResult set_chat_folders(long long, const std::vector<ChatFolder>&) {
        return {false, 0, {}, "unsupported_provider", {}};
    }
    virtual ArchiveSettingsResult get_archive_settings() {
        return {{false, "unsupported_provider", {}}, 0, {}, false};
    }
    virtual ArchiveSettingsResult set_archive_settings(long long, const std::string&, bool) {
        return {{false, "unsupported_provider", {}}, 0, {}, false};
    }
    virtual ScheduledMessagesResult list_scheduled_messages(const std::string&) {
        return {{false, "unsupported_provider", {}}, {}, {}, 0};
    }
    virtual MessageResult reschedule_pending_message(const std::string&, const std::string&, long long) {
        MessageResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual MessageResult reschedule_pending_message(const std::string& conversation_id,
                                                     const std::string& message_id, long long due_at_ms,
                                                     std::optional<int> schedule_repeat_period) {
        if (!schedule_repeat_period) {
            return reschedule_pending_message(conversation_id, message_id, due_at_ms);
        }
        MessageResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Changing the repeat interval is unavailable with this provider.";
        return result;
    }
    virtual MessageResult send_pending_message_now(const std::string&, const std::string&) {
        MessageResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual ConversationHistoryResult clear_saved_messages(const std::string&, bool) {
        return {{false, "unsupported_provider", {}}, {}, false, std::nullopt};
    }
    virtual ConversationHistoryResult update_conversation_history(const std::string&, bool, bool) {
        return {{false, "unsupported_provider", {}}, {}, false, std::nullopt};
    }
    virtual ConversationHistoryResult delete_channel(const std::string&) {
        return {{false, "unsupported_provider", {}}, {}, false, std::nullopt};
    }
    virtual AutoDeleteResult auto_delete(const std::string&, std::optional<int> = std::nullopt) {
        return {{false, "unsupported_provider", {}}, 0};
    }
    virtual AutoDeleteResult apply_default_auto_delete(const std::vector<std::string>&) {
        return {{false, "unsupported_provider", {}}, 0};
    }
    virtual RemoteInputAckResult remote_input_event(const std::string& remote_session_id, const std::string& kind, const std::string& data_json) = 0;
    virtual const std::string& session_id() const noexcept = 0;
    virtual const std::string& user_id() const noexcept = 0;
    virtual AckResult delete_messages(const std::string&, const std::vector<std::string>&, bool) {
        return {false, "unsupported_provider", "Message batch deletion is unavailable for this provider."};
    }
    virtual MessageSearchResult search_archived_messages(const std::string&, int = 50, int = 0) {
        MessageSearchResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Archived message search is unavailable for this provider.";
        return result;
    }
    virtual AttachmentChunkResult fetch_attachment_chunk(const std::string&, long long,
                                                         std::size_t = attachment_chunk_max_bytes) {
        AttachmentChunkResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Chunked attachment downloads are unavailable for this provider.";
        return result;
    }
    virtual MessageResult send_attachment_once(
        const std::string&, const std::string&, const std::string&, const std::string&,
        const std::string&, const std::string&, const MessageSendOptions& = {},
        const TextFormatting& = {}, ChunkedUploadProgressCallback = {},
        std::size_t = 256 * 1024, const media::DocumentMedia* = nullptr) {
        MessageResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Reliable media sends are unavailable for this provider.";
        return result;
    }
    virtual BusinessBotDeletion business_bot_delete_received_messages(const BusinessBotDeleteRequest&) {
        BusinessBotDeletion result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot received-message deletion is unavailable.";
        return result;
    }
    virtual ProfileResult profile_update_name_parts(const ProfileNameParts&) {
        ProfileResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Structured profile names are unavailable for this provider.";
        return result;
    }
    virtual BusinessBotUsername business_bot_set_username(const BusinessBotUsernameRequest&) {
        BusinessBotUsername result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot profile username editing is unavailable.";
        return result;
    }
    virtual BusinessBotPhoto business_bot_set_photo(const BusinessBotPhotoRequest&) {
        BusinessBotPhoto result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual BusinessBotBio business_bot_set_bio(const BusinessBotBioRequest&) {
        BusinessBotBio result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot profile bio editing is unavailable.";
        return result;
    }
    virtual BusinessBotName business_bot_set_name(const BusinessBotNameRequest&) {
        BusinessBotName result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot profile name editing is unavailable.";
        return result;
    }
    virtual BusinessBotEvents business_bot_photo_events(const BusinessBotEventsQuery&) {
        BusinessBotEvents result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot photo events are unavailable.";
        return result;
    }
    virtual BusinessBotPhotoChunk business_bot_photo_chunk(const BusinessBotPhotoChunkRequest&) {
        BusinessBotPhotoChunk result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot photo reads are unavailable.";
        return result;
    }
    virtual BusinessBotEvents business_bot_file_events(const BusinessBotEventsQuery&) {
        BusinessBotEvents result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot file events are unavailable.";
        return result;
    }
    virtual BusinessBotAttachmentChunk business_bot_file_chunk(const BusinessBotAttachmentChunkRequest&) {
        BusinessBotAttachmentChunk result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot file reads are unavailable.";
        return result;
    }
    virtual BusinessBotEvents business_bot_voice_events(const BusinessBotEventsQuery&) {
        BusinessBotEvents result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot voice events are unavailable.";
        return result;
    }
    virtual BusinessBotAttachmentChunk business_bot_voice_chunk(const BusinessBotAttachmentChunkRequest&) {
        BusinessBotAttachmentChunk result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot voice reads are unavailable.";
        return result;
    }
    virtual BusinessBotEvents business_bot_music_events(const BusinessBotEventsQuery&) {
        BusinessBotEvents result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot music events are unavailable.";
        return result;
    }
    virtual BusinessBotAttachmentChunk business_bot_music_chunk(const BusinessBotAttachmentChunkRequest&) {
        BusinessBotAttachmentChunk result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot music reads are unavailable.";
        return result;
    }
    virtual BusinessBotEvents business_bot_video_events(const BusinessBotEventsQuery&) {
        BusinessBotEvents result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot video events are unavailable.";
        return result;
    }
    virtual BusinessBotEvents business_bot_video_note_events(const BusinessBotEventsQuery&) {
        BusinessBotEvents result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot video_note events are unavailable.";
        return result;
    }
    virtual BusinessBotEvents business_bot_animation_events(const BusinessBotEventsQuery&) {
        BusinessBotEvents result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot animation events are unavailable.";
        return result;
    }
    virtual BusinessBotAttachmentChunk business_bot_video_chunk(const BusinessBotAttachmentChunkRequest&) {
        BusinessBotAttachmentChunk result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot video reads are unavailable.";
        return result;
    }
    virtual BusinessBotAttachmentChunk business_bot_video_note_chunk(const BusinessBotAttachmentChunkRequest&) {
        BusinessBotAttachmentChunk result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot video_note reads are unavailable.";
        return result;
    }
    virtual BusinessBotAttachmentChunk business_bot_animation_chunk(const BusinessBotAttachmentChunkRequest&) {
        BusinessBotAttachmentChunk result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot animation reads are unavailable.";
        return result;
    }
    virtual BusinessBotEvents business_bot_sticker_events(const BusinessBotEventsQuery&) {
        BusinessBotEvents result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot sticker events are unavailable.";
        return result;
    }
    virtual BusinessBotAttachmentChunk business_bot_sticker_chunk(const BusinessBotAttachmentChunkRequest&) {
        BusinessBotAttachmentChunk result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot sticker reads are unavailable.";
        return result;
    }
    virtual BusinessBotEvents business_bot_edit_events(const BusinessBotEventsQuery&) {
        BusinessBotEvents result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot message edit events are unavailable.";
        return result;
    }
    virtual BusinessBotDeletionEvents business_bot_deletion_events(const BusinessBotEventsQuery&) {
        BusinessBotDeletionEvents result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot message deletion events are unavailable.";
        return result;
    }
    virtual BusinessBotDeletionEvents business_bot_media_deletion_events(const BusinessBotEventsQuery&) {
        BusinessBotDeletionEvents result;
        result.error_code = "unsupported_provider";
        result.error_message = "Bot media deletion events are unavailable.";
        return result;
    }
    virtual PhotoAlbumSendResult send_photo_album_once(
            const std::string&, const std::vector<PhotoAlbumUploadPart>&, const std::string&,
            const MessageSendOptions& = {}, ChunkedUploadProgressCallback = {},
            std::size_t = 256 * 1024) {
        PhotoAlbumSendResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Sending photo albums is unavailable for this provider.";
        return result;
    }
    virtual PhotoAlbumSendResult send_media_album_once(
            const std::string&, const std::vector<PhotoAlbumUploadPart>&, const std::string&,
            const MessageSendOptions& = {}, ChunkedUploadProgressCallback = {},
            std::size_t = 256 * 1024) {
        PhotoAlbumSendResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Sending media albums is unavailable for this provider.";
        return result;
    }
    virtual PhotoAlbumForwardResult forward_photo_album_once(
            const std::string&, const std::vector<std::string>&, const std::string&,
            const std::string&, const MessageForwardOptions& = {}) {
        PhotoAlbumForwardResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Forwarding photo albums is unavailable for this provider.";
        return result;
    }
    virtual PhotoAlbumForwardResult forward_media_album_once(
            const std::string&, const std::vector<std::string>&, const std::string&,
            const std::string&, const MessageForwardOptions& = {}) {
        PhotoAlbumForwardResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Forwarding media albums is unavailable for this provider.";
        return result;
    }
    virtual MessageResult forward_message_once(
            const std::string&, const std::string&, const std::string&,
            const std::string&, const MessageForwardOptions& = {}) {
        MessageResult result;
        result.error_code = "unsupported_provider";
        result.error_message = "Reliable message forwarding is unavailable for this provider.";
        return result;
    }
    // Additive prelogin reads; existing account-scoped methods retain their authorization.
    virtual LanguageDirectoryResult public_languages() {
        LanguageDirectoryResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual LanguagePackResult public_language_pack(const std::string&) {
        LanguagePackResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
    virtual LanguageDirectoryResult public_language_suggestion() {
        LanguageDirectoryResult result;
        result.error_code = "unsupported_provider";
        return result;
    }
private:
    static MessageResult send_options_error(const MessageSendOptions& options) {
        MessageResult result;
        const bool valid = valid_message_send_options(options);
        if (valid && (!options.clear_draft || options.media_clear_draft.has_value())) {
            result.error_code = "unsupported_provider";
            result.error_message = "Explicit media draft policy isn't supported by this provider.";
            return result;
        }
        result.error_code = valid ? "attachment_send_options_unavailable" : "invalid_send_options";
        result.error_message = valid ? "Media send options are unavailable for this provider."
                                     : "Invalid media send options.";
        return result;
    }
    static MessageResult document_media_error(const media::DocumentMedia& attributes) {
        MessageResult result;
        const bool valid = media::valid_document_media(attributes);
        result.error_code = valid ? "document_media_upload_unavailable" : "invalid_document_media";
        result.error_message = valid ? "Document media attributes are unavailable for this provider."
                                     : "Invalid document media attributes.";
        return result;
    }
};

[[nodiscard]] std::shared_ptr<ChatBackend> make_backend(std::string_view provider = "project");

}
