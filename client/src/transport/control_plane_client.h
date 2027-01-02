#pragma once

// High-level typed control-plane client.
//
// Wraps TcpLineClient with one-method-per-RPC ergonomics. Every request
// gets a fresh client-side correlation_id ("rpc_<n>") and blocks on the
// matching response. Unsolicited server pushes (correlation_id starts
// with "push_") are delivered out-of-band to an application callback.
//
// Parsing of response bodies is deliberately narrow — we only extract
// the fields the chat demo needs. Higher layers can parse the raw JSON
// line directly if they need more.

#include "net/tcp_line_client.h"
#include "backend/chat_backend.h"
#include "transport/json_value.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace telegram_like::client::transport {

class MutationRequestCache;

[[nodiscard]] CallStateResult parse_call_state_event(const std::string& envelope);
[[nodiscard]] backend::ConferenceResult parse_conference_state_event(const std::string& envelope);
[[nodiscard]] backend::ConferenceCallInvitation parse_conference_invitation_event(const std::string& envelope);
[[nodiscard]] std::optional<backend::PresenceUser> parse_presence_event(const std::string& envelope);
[[nodiscard]] std::optional<backend::NotificationRules> parse_notification_rules_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id);
[[nodiscard]] std::optional<backend::NotificationActivityPage> parse_notification_activity_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id);
[[nodiscard]] std::optional<backend::FavoriteReactionSettings> parse_favorite_reaction_settings_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id);
[[nodiscard]] std::optional<backend::ReactionNotificationSettings> parse_reaction_notification_settings_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id);
[[nodiscard]] std::optional<backend::NotificationToneCatalog> parse_notification_tones_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id);
[[nodiscard]] bool is_story_feed_changed_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id);
[[nodiscard]] bool is_conversation_calls_changed_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id);
[[nodiscard]] bool is_contacts_changed_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id);

enum class SessionEndReason { DeviceRevoked, PasswordReset, AccountDeleted };
[[nodiscard]] std::optional<SessionEndReason> parse_session_end_event(
    const std::string& envelope, const std::string& session_id, const std::string& user_id);
[[nodiscard]] backend::ChatFoldersResult parse_chat_folders_event(const std::string& envelope);
[[nodiscard]] backend::ArchiveSettingsResult parse_archive_settings_event(const std::string& envelope);
[[nodiscard]] backend::ScheduledMessagesResult parse_scheduled_messages_event(const std::string& envelope);
[[nodiscard]] backend::ConversationHistoryResult parse_conversation_history_event(const std::string& envelope);

class ControlPlaneClient : public backend::ChatBackend {
public:
    using PushHandler = std::function<void(const std::string& type, const std::string& envelope_json)>;

    ControlPlaneClient();
    ~ControlPlaneClient() override;
    media::StickerPage sticker_catalog_query(const media::StickerRequest& request) override;
    std::optional<media::StickerItem> sticker_catalog_item(const std::string& actor, const std::string& scope,
        std::uint64_t revision, const std::string& id) override;
    media::StickerActionResult sticker_catalog_action(const media::StickerAction& action) override;
    [[nodiscard]] std::uint64_t sticker_catalog_change_sequence() const noexcept override {
        return sticker_catalog_change_sequence_.load();
    }
    media::GifPage gif_catalog_query(const media::GifRequest& request) override;
    std::optional<media::GifItem> gif_catalog_item(const std::string& actor, const std::string& scope,
        std::uint64_t revision, const std::string& id) override;
    bool gif_catalog_set_saved(const std::string& actor, const std::string& scope,
        std::uint64_t revision, const media::GifItem& item, bool saved) override;
    [[nodiscard]] std::uint64_t gif_catalog_change_sequence() const noexcept override {
        return gif_catalog_change_sequence_.load();
    }
    [[nodiscard]] std::uint64_t story_feed_change_sequence() const noexcept override {
        return story_feed_change_sequence_.load();
    }
    [[nodiscard]] std::uint64_t conversation_calls_change_sequence() const noexcept override {
        return conversation_calls_change_sequence_.load();
    }
    [[nodiscard]] std::uint64_t contacts_change_sequence() const noexcept override {
        return contacts_change_sequence_.load();
    }
    [[nodiscard]] backend::BackendCapabilities capabilities() const noexcept override {
        return {
            .account_password = true,
            .phone_login = true,
            .broadcast_channels = true,
            .remote_control = true,
            .document_media_upload = true,
            .attachment_send_options = true,
            .account_inactivity = true,
            .message_batch_delete = true,
            .unread_mark = true,
            .message_forward_options = true,
            .message_mentions = true,
            .stars_history = true,
        };
    }

    ControlPlaneClient(const ControlPlaneClient&) = delete;
    ControlPlaneClient& operator=(const ControlPlaneClient&) = delete;

    [[nodiscard]] AckResult configure_connection(const net::ConnectionOptions& options) override;

    [[nodiscard]] bool connect(const std::string& host, unsigned short port);
    [[nodiscard]] bool connect_tls(const std::string& host,
                                   unsigned short port,
                                   bool insecure_skip_verify = false,
                                   const std::string& server_name = {});
    void disconnect();
    [[nodiscard]] bool is_connected() const noexcept;

    void set_push_handler(PushHandler handler);
    [[nodiscard]] backend::PushSubscription subscribe_push(PushHandler handler) override;

    // Optional: start a background heartbeat. interval_ms=0 to disable.
    void start_heartbeat(unsigned interval_ms);

    // RPCs — each sends a request and blocks until the matching response
    // arrives (or timeout). 2s default timeout; override via set_timeout.
    void set_timeout_ms(unsigned ms) { rpc_timeout_ms_ = ms; }

    [[nodiscard]] LoginResult login(const std::string& username,
                                    const std::string& password,
                                    const std::string& device_id);
    [[nodiscard]] LoginResult login_with_two_factor(const std::string& username, const std::string& password,
                                                    const std::string& device_id, const std::string& code) override;
    [[nodiscard]] RegisterResult register_user(const std::string& username,
                                               const std::string& password,
                                               const std::string& display_name,
                                               const std::string& device_id);
    [[nodiscard]] LoginResult resume_session(const std::string& session_id, const std::string& expected_user_id) override;
    [[nodiscard]] AckResult request_current_session_end() override;
    [[nodiscard]] AckResult end_current_session() override;
    [[nodiscard]] AckResult request_email_registration_code(const std::string& email) override;
    [[nodiscard]] AckResult request_email_password_reset_code(const std::string& email) override;
    [[nodiscard]] AckResult reset_email_password(const std::string& email, const std::string& verification_code,
                                                  const std::string& password, const std::string& factor) override;
    [[nodiscard]] AckResult request_email_address_update_code(const std::string& email) override;
    [[nodiscard]] AckResult update_email_address(const std::string& email, const std::string& verification_code,
                                                 const std::string& password, const std::string& factor) override;
    [[nodiscard]] RegisterResult register_email(const std::string& email, const std::string& password,
                                                const std::string& display_name, const std::string& device_id,
                                                const std::string& code) override;
    [[nodiscard]] ProfileResult profile_get();
    [[nodiscard]] backend::UserAvatarResult user_avatar(const std::string& user_id) override;
    [[nodiscard]] ProfileResult profile_update(const std::string& display_name);
    [[nodiscard]] ProfileResult profile_update_name_parts(const backend::ProfileNameParts& parts) override;
    [[nodiscard]] ProfileResult profile_bio_update(const std::string& bio) override;
    [[nodiscard]] backend::ProfileUsernameCheckResult profile_username_check(const std::string& username) override;
    [[nodiscard]] ProfileResult profile_username_update(const std::string& username) override;
    [[nodiscard]] UserSearchResult search_users(const std::string& query, int limit = 20);
    [[nodiscard]] MessageSearchResult search_messages(const std::string& query,
                                                      const std::string& conversation_id = {},
                                                      int limit = 50,
                                                      int offset = 0);
    [[nodiscard]] MessageSearchResult search_archived_messages(const std::string& query, int limit = 50,
                                                               int offset = 0) override;
    [[nodiscard]] SyncResult conversation_sync();
    [[nodiscard]] SyncResult conversation_sync_since(const std::vector<SyncCursor>& cursors);
    [[nodiscard]] SyncResult conversation_history_page(const std::string& conversation_id,
                                                       const std::string& before_message_id = {},
                                                       int limit = 50);
    [[nodiscard]] MessageResult send_message(const std::string& conversation_id,
                                             const std::string& text,
                                             bool silent = false,
                                             long long scheduled_at_ms = 0);
    [[nodiscard]] MessageResult send_text_once(const std::string& conversation_id, const std::string& text,
        const std::string& request_id, const backend::MessageSendOptions& options = {},
        const backend::TextFormatting& formatting = {}) override;
    [[nodiscard]] backend::TextSendPreflight preflight_text_send(
        const std::vector<backend::TextSendTarget>& targets, const std::string& text,
        const backend::MessageSendOptions& options = {}, const backend::TextFormatting& formatting = {}) override;
    [[nodiscard]] backend::TextSendPreflight preflight_photo_send(
        const backend::PhotoSendPreflightRequest& request) override;
    [[nodiscard]] MessageResult send_contact_card(const std::string& conversation_id, const std::string& target_user_id) override;
    [[nodiscard]] MessageResult send_formatted_message(const std::string& conversation_id, const std::string& reply_to,
        const std::string& text, const backend::TextFormatting& formatting, bool silent, long long scheduled_at_ms) override;
    [[nodiscard]] MessageResult send_contact_card_once(const std::string& conversation_id,
        const backend::ContactCard& card, const std::string& request_id) override;
    [[nodiscard]] MessageResult service_command(const std::string& conversation_id,
                                                const std::string& command);
    [[nodiscard]] MessageResult reply_message(const std::string& conversation_id,
                                              const std::string& reply_to_message_id,
                                              const std::string& text,
                                              bool silent = false,
                                              long long scheduled_at_ms = 0);
    [[nodiscard]] MessageResult forward_message(const std::string& source_conversation_id,
                                                const std::string& source_message_id,
                                                const std::string& target_conversation_id);
    [[nodiscard]] MessageResult forward_message_with_options(
        const std::string& source_conversation_id, const std::string& source_message_id,
        const std::string& target_conversation_id, const backend::MessageForwardOptions& options) override;
    [[nodiscard]] MessageResult forward_message_once(
        const std::string& source_conversation_id, const std::string& source_message_id,
        const std::string& target_conversation_id, const std::string& request_id,
        const backend::MessageForwardOptions& options = {}) override;

    [[nodiscard]] MessageReactionResult toggle_reaction(const std::string& conversation_id,
                                                        const std::string& message_id,
                                                        const std::string& emoji);
    [[nodiscard]] MessagePinResult set_message_pin(const std::string& conversation_id,
                                                   const std::string& message_id,
                                                   bool pinned);
    [[nodiscard]] MessagePinResult set_message_pin_scoped(
        const std::string& conversation_id, const std::string& message_id,
        bool pinned, backend::MessagePinScope scope) override;
    [[nodiscard]] backend::MessagePinsResult message_pins(const backend::MessagePinsQuery& query) override;
    [[nodiscard]] backend::MessagePinsClearResult clear_message_pins(
        const std::string& conversation_id, const std::string& expected_token, int expected_count) override;
    [[nodiscard]] MessagePinResult set_message_pin_notify(
        const std::string& conversation_id, const std::string& message_id, bool notify_members) override;
    [[nodiscard]] MessageResult send_attachment(const std::string& conversation_id,
                                                const std::string& caption,
                                                const std::string& filename,
                                                const std::string& mime_type,
                                                const std::string& content);

    // M126: chunked upload for files larger than ~1 MB. Calls
    // ATTACHMENT_UPLOAD_INIT/CHUNK/COMPLETE in sequence; the optional
    // `progress` callback is invoked after each successful chunk ack with
    // (bytes_uploaded, bytes_total) so the desktop UI can drive a real
    // byte-level progress bar instead of stage labels.
    using ChunkedUploadProgressCallback =
        std::function<void(std::size_t bytes_uploaded, std::size_t bytes_total)>;
    [[nodiscard]] MessageResult send_attachment_chunked(
        const std::string& conversation_id,
        const std::string& caption,
        const std::string& filename,
        const std::string& mime_type,
        const std::string& content,
        ChunkedUploadProgressCallback progress = {},
        std::size_t chunk_size = 256 * 1024);
    [[nodiscard]] AttachmentFetchResult fetch_attachment(const std::string& attachment_id);
    [[nodiscard]] backend::AttachmentChunkResult fetch_attachment_chunk(
        const std::string& attachment_id, long long offset_bytes,
        std::size_t limit_bytes = backend::attachment_chunk_max_bytes) override;
    [[nodiscard]] MessageResult send_configured_attachment(const std::string& conversation_id, const std::string& caption,
        const std::string& filename, const std::string& mime_type, const std::string& content,
        const backend::MessageSendOptions& options, const backend::TextFormatting& formatting,
        ChunkedUploadProgressCallback progress = {}, std::size_t chunk_size = 256 * 1024,
        const media::DocumentMedia* attributes = nullptr) override;
    [[nodiscard]] MessageResult send_attachment_once(
        const std::string& conversation_id, const std::string& caption, const std::string& filename,
        const std::string& mime_type, const std::string& content, const std::string& request_id,
        const backend::MessageSendOptions& options = {}, const backend::TextFormatting& formatting = {},
        ChunkedUploadProgressCallback progress = {}, std::size_t chunk_size = 256 * 1024,
        const media::DocumentMedia* attributes = nullptr) override;
    MessageResult send_attachment_with_document_media(
        const std::string& conversation_id, const std::string& caption, const std::string& filename,
        const std::string& mime_type, const std::string& content,
        const media::DocumentMedia& attributes) override;
    MessageResult send_attachment_chunked_with_document_media(
        const std::string& conversation_id, const std::string& caption, const std::string& filename,
        const std::string& mime_type, const std::string& content, const media::DocumentMedia& attributes,
        ChunkedUploadProgressCallback progress, std::size_t chunk_size) override;
    [[nodiscard]] AckResult mark_read(const std::string& conversation_id,
                                      const std::string& message_id);
    [[nodiscard]] backend::MessageMediaReadResult mark_message_media_read(
        const backend::MessageMediaReadTarget& target) override;
    [[nodiscard]] backend::MessageMentionsResult mark_message_mentions_read(
        const std::string& conversation_id, const std::vector<std::string>& message_ids) override;
    [[nodiscard]] backend::ConversationReadResult mark_read_with_state(
        const std::string& conversation_id, const std::string& message_id) override;
    // M147: client-side typing pulse. Returns AckResult so callers can
    // surface server-side rejection (e.g. CONVERSATION_ACCESS_DENIED) but
    // most callers fire-and-forget — typing is an opportunistic UX
    // signal and clients decay locally after ~5s.
    [[nodiscard]] AckResult send_typing_pulse(const std::string& conversation_id,
                                              bool is_typing);
    [[nodiscard]] MessageResult edit_message(const std::string& conversation_id,
                                             const std::string& message_id,
                                             const std::string& new_text);
    [[nodiscard]] MessageResult edit_formatted_message(const std::string& conversation_id, const std::string& message_id,
        const std::string& text, const backend::TextFormatting& formatting) override;
    [[nodiscard]] AckResult delete_message(const std::string& conversation_id,
                                           const std::string& message_id);
    [[nodiscard]] AckResult delete_messages(const std::string& conversation_id,
                                            const std::vector<std::string>& message_ids,
                                            bool for_everyone) override;
    [[nodiscard]] ContactListResult list_contacts();
    [[nodiscard]] ContactListResult add_contact(const std::string& target_user_id);
    [[nodiscard]] ContactListResult add_contact_with_alias(const std::string& target_user_id, const std::string& display_name) override;
    [[nodiscard]] ContactListResult save_contact_with_note(const std::string& target_user_id, const std::string& display_name,
                                                         const backend::ContactNote& note, bool editing) override;
    [[nodiscard]] ContactListResult remove_contact(const std::string& target_user_id);
    [[nodiscard]] ContactListResult remove_contacts(const std::vector<std::string>& target_user_ids) override;
    [[nodiscard]] ContactListResult edit_contact(const std::string& target_user_id,
                                                 const std::string& display_name);
    [[nodiscard]] ContactShareResult share_contact(const std::string& target_user_id);
    [[nodiscard]] AccountSettingsResult account_settings_get();
    [[nodiscard]] AccountSettingsResult set_group_invite_privacy(const std::string& audience,
        const std::optional<backend::GroupInviteExceptions>& exceptions = std::nullopt) override;
    [[nodiscard]] AccountSettingsResult account_settings_update(
        bool notifications_enabled,
        bool message_preview_enabled,
        const std::string& who_can_add_to_groups,
        const std::string& phone_number_visibility,
        bool two_step_verification_enabled,
        bool passcode_lock_enabled,
        const std::string& proxy_mode,
        const std::string& proxy_host,
        int proxy_port,
        const std::string& proxy_secret);
    [[nodiscard]] backend::StarsHistoryResult stars_history_get(
        const backend::StarsHistoryRequest& request) override;
    [[nodiscard]] backend::StarsReceiptResult stars_receipt_get(const std::string& id) override;
    [[nodiscard]] AccountFeaturesResult account_features_get();
    [[nodiscard]] AccountFeaturesResult account_features_update(
        const std::string& emoji_status,
        const std::string& story_title,
        const std::string& story_text,
        const std::string& gift_title,
        const std::string& gift_recipient_user_id);
    [[nodiscard]] ConversationActionResult create_conversation(
        const std::vector<std::string>& participant_user_ids,
        const std::string& title);
    [[nodiscard]] ConversationActionResult create_group(const std::vector<std::string>& participants, const std::string& title,
                                                        std::optional<int> auto_delete_seconds) override;
    [[nodiscard]] ConversationActionResult add_conversation_participant(
        const std::string& conversation_id,
        const std::string& user_id);
    [[nodiscard]] ConversationActionResult create_channel(const std::string& title, const std::string& description,
                                                            const std::string& username) override;
    [[nodiscard]] ConversationActionResult create_group_with_avatar(const std::vector<std::string>& participants,
        const std::string& title, std::optional<int> auto_delete_seconds, const std::string& photo_png) override;
    [[nodiscard]] ConversationActionResult create_channel_with_avatar(const std::string& title,
        const std::string& description, const std::string& username, const std::string& photo_png) override;
    [[nodiscard]] backend::GroupPolicyResult group_policy(const std::string& conversation_id,
        const std::optional<backend::GroupPolicy>& update = std::nullopt) override;
    [[nodiscard]] backend::GroupMemberTags group_member_tags(const std::string& conversation_id,
        const std::optional<backend::GroupMemberTagUpdate>& update = {}) override;
    [[nodiscard]] ConversationActionResult update_channel_profile(const std::string& conversation_id,
        const std::string& title, const std::string& description, const std::string& username) override;
    [[nodiscard]] ConversationActionResult update_group_profile(const std::string& conversation_id,
        const std::string& title, const std::string& description, int version) override;
    [[nodiscard]] ConversationActionResult transfer_channel_ownership(const std::string& conversation_id,
        const std::string& target_user_id) override;
    [[nodiscard]] backend::ChannelLookupResult lookup_channel(const std::string& username) override;
    [[nodiscard]] ConversationActionResult join_channel(const std::string& username) override;
    [[nodiscard]] ConversationActionResult open_direct_conversation(const std::string& target_user_id) override;
    [[nodiscard]] ConversationActionResult open_support_conversation() override;
    backend::ConversationInviteSourceResult conversation_invite_source(
        const std::string& conversation_id, const std::string& invite_id, const std::string& token) override;
    [[nodiscard]] backend::CreateConversationInviteResult ensure_primary_conversation_invite(
        const std::string& conversation_id) override;
    [[nodiscard]] backend::CreateConversationInviteResult create_conversation_invite(
        const std::string& conversation_id, bool approval_required, long long expires_at_ms) override;
    [[nodiscard]] backend::ConversationInvitesResult conversation_invites(const std::string& conversation_id) override;
    [[nodiscard]] AckResult revoke_conversation_invite(const std::string& conversation_id, const std::string& invite_id) override;
    [[nodiscard]] backend::RedeemConversationInviteResult redeem_conversation_invite(const std::string& token) override;
    [[nodiscard]] backend::ConversationJoinRequestsResult conversation_join_requests(const std::string& conversation_id) override;
    [[nodiscard]] AckResult resolve_conversation_join_request(const std::string& conversation_id,
        const std::string& user_id, bool approved) override;
    [[nodiscard]] ConversationActionResult remove_conversation_participant(
        const std::string& conversation_id,
        const std::string& user_id);
    [[nodiscard]] ConversationActionResult leave_conversation(const std::string& conversation_id,
                                                              bool confirmed);
    [[nodiscard]] AckResult report_conversation(const std::string& conversation_id,
                                                const std::string& reason,
                                                const std::string& comment = {});
    [[nodiscard]] AckResult report_messages(const std::string& conversation_id,
        const std::vector<std::string>& message_ids, const std::string& reason, const std::string& comment = {}) override;
    [[nodiscard]] SharedMediaPageResult shared_media_page(const std::string& conversation_id,
                                                          const std::string& kind,
                                                          int offset = 0,
                                                          int limit = 30);
    [[nodiscard]] backend::SessionCallSettingsResult session_call_settings(
        std::optional<bool> calls_disabled = {}) override;
    [[nodiscard]] backend::LanguageDirectoryResult available_languages() override;
    [[nodiscard]] backend::LanguageDirectoryResult public_languages() override;
    [[nodiscard]] backend::LanguageDirectoryResult public_language_suggestion() override;
    [[nodiscard]] backend::LanguagePackResult public_language_pack(const std::string& language_code) override;
    [[nodiscard]] backend::LanguagePackResult language_pack(const std::string& language_code) override;
    [[nodiscard]] backend::LanguagePackDifferenceResult language_pack_difference(
        const std::string& language_code, std::uint32_t from_version) override;
    [[nodiscard]] DeviceListResult list_devices();
    [[nodiscard]] DeviceListResult revoke_device(const std::string& device_id);
    [[nodiscard]] DeviceListResult update_device_trust(const std::string& device_id, bool trusted);
    [[nodiscard]] backend::SavedMessageGroupsResult saved_message_groups(
        const std::string& before = {}, int limit = 50) override;
    [[nodiscard]] backend::SavedMessageGroupHistoryResult saved_message_group_history(
        const std::string& group_id, const std::string& before_message_id = {}, int limit = 50) override;
    [[nodiscard]] PresenceResult presence_query(const std::vector<std::string>& user_ids);
    [[nodiscard]] AckResult heartbeat_ping();

    // RC-005: server-backed account, privacy, draft, chat-state, avatar,
    // OTP/2FA and poll primitives exposed for desktop wrappers.
    [[nodiscard]] AckResult phone_otp_request(const std::string& phone_number);
    [[nodiscard]] backend::PhoneOtpChallengeResult phone_otp_challenge(
        const std::string& phone_number) override;
    [[nodiscard]] LoginResult phone_otp_verify(const std::string& phone_number,
                                               const std::string& code,
                                               const std::string& device_id,
                                               const std::string& display_name = {});
    [[nodiscard]] LoginResult phone_otp_verify_with_two_factor(const std::string& phone_number, const std::string& code,
                                                            const std::string& device_id, const std::string& display_name,
                                                            const std::string& factor) override;
    [[nodiscard]] LoginResult phone_otp_sign_in(const backend::PhoneOtpSignInRequest& request) override;
    [[nodiscard]] backend::TwoFaStatusResult two_fa_status() override;
    [[nodiscard]] TwoFaSetupResult two_fa_begin_enable();
    [[nodiscard]] AckResult two_fa_confirm_enable(const std::string& code);
    [[nodiscard]] AckResult two_fa_disable(const std::string& code);
    [[nodiscard]] AccountExportResult account_export();
    [[nodiscard]] privacy::AccountInactivityResult account_inactivity_get() override;
    [[nodiscard]] privacy::AccountInactivityResult account_inactivity_update(
        const privacy::AccountInactivitySnapshot& expected, int days) override;
    [[nodiscard]] backend::AccountArchiveIndex account_archive_index(const std::string& after_chat_id,
        bool include_chats, const std::vector<std::string>& sections) override;
    [[nodiscard]] backend::StoryResult mark_story_read(const std::string& id, bool record_view = true) override;
    [[nodiscard]] backend::StoryResult publish_story(const backend::StoryOptions& options, const std::string& png) override;
    [[nodiscard]] backend::StoryListResult list_stories(const std::string& owner, const std::string& section,
        const std::string& before = {}) override;
    [[nodiscard]] backend::StoryPhotoResult story_photo(const std::string& id, bool mark_viewed) override;
    [[nodiscard]] backend::StoryMediaResult story_media(const std::string& id, bool mark_viewed) override;
    [[nodiscard]] backend::StoryResult story_details(const std::string& id) override;
    [[nodiscard]] backend::StoryAlbums story_albums(const std::string& owner,
        const std::optional<backend::StoryAlbumMutation>& update = {}) override;
    [[nodiscard]] backend::StoryAlbums reorder_story_albums(const std::string& owner, long long revision,
        const std::vector<std::string>& album_ids) override;
    [[nodiscard]] backend::StoryAlbumLink story_album_link(
        const std::string& owner, const std::string& album_id) override;
    [[nodiscard]] backend::StoryAlbumLink resolve_story_album_link(const std::string& url) override;
    [[nodiscard]] backend::MessageResult send_story_reply(const std::string& id, const std::string& text,
        const std::string& send_key, const backend::TextFormatting& formatting = {}) override;
    [[nodiscard]] backend::StoryResult manage_story(const std::string& id, const std::string& operation) override;
    [[nodiscard]] backend::AckResult manage_stories(const std::vector<std::string>& ids,
        backend::StoryManageOperation operation) override;
    [[nodiscard]] backend::StoryResult set_story_like(const std::string& id, bool liked) override;
    [[nodiscard]] backend::StoryViewers story_viewers(const std::string& id, bool liked_only,
                                                       const std::string& before = {}) override;
    [[nodiscard]] backend::NotificationActivityPage notification_activity(
        const std::string& cursor = {}, int limit = 100) override;
    [[nodiscard]] backend::NotificationActivityPage notification_activity_event(
        const std::string& conversation_id, const std::string& message_id, const std::string& event_id) override;
    [[nodiscard]] backend::NotificationActivityPage read_notification_activity(
        const std::string& conversation_id, const std::string& message_id,
        const std::vector<std::string>& event_ids) override;
    [[nodiscard]] backend::FavoriteReactionSettings favorite_reaction_settings(
        const std::optional<backend::FavoriteReactionSettingsUpdate>& update = std::nullopt) override;
    [[nodiscard]] backend::ReactionNotificationSettings reaction_notification_settings(
        const std::optional<backend::ReactionNotificationSettingsUpdate>& update = {}) override;
    [[nodiscard]] backend::NotificationToneCatalog notification_tones() override;
    [[nodiscard]] backend::NotificationToneResult upload_notification_tone(
        const std::string& file_name, const std::string& mime_type, const std::string& contents) override;
    [[nodiscard]] backend::NotificationToneResult notification_tone(const std::string& tone_id) override;
    [[nodiscard]] backend::NotificationToneCatalog remove_notification_tone(const std::string& tone_id) override;
    [[nodiscard]] backend::NotificationToneResult save_notification_tone(
        const std::string& conversation_id, const std::string& message_id) override;
    [[nodiscard]] backend::NotificationActorPolicyResult notification_actor_policy(
        const std::string& sender_user_id) override;
    [[nodiscard]] backend::NotificationRules notification_rules(
        const std::optional<backend::NotificationRulesUpdate>& update = {}) override;
    [[nodiscard]] backend::BusinessHours business_hours(const std::optional<backend::BusinessHoursUpdate>& update = {}) override;
    [[nodiscard]] backend::BusinessAutomation business_automation(const std::string& kind,
        const std::optional<backend::BusinessAutomationRule>& update = {}) override;
    [[nodiscard]] backend::BusinessLinks business_links(const std::optional<backend::BusinessLinkMutation>& update = {}) override;
    [[nodiscard]] backend::BusinessLinkResolution resolve_business_link(const std::string& id) override;
    [[nodiscard]] backend::BusinessBots business_bot_settings(
        const std::optional<backend::BusinessBotsUpdate>& update = {}) override;
    [[nodiscard]] backend::BusinessBotConnections business_bot_connections(
        const backend::BusinessBotConnectionsQuery& query = {}) override;
    [[nodiscard]] backend::BusinessBotEvents business_bot_events(const backend::BusinessBotEventsQuery& query) override;
    [[nodiscard]] backend::BusinessBotEvents business_bot_photo_events(const backend::BusinessBotEventsQuery& query) override;
    [[nodiscard]] backend::BusinessBotPhotoChunk business_bot_photo_chunk(const backend::BusinessBotPhotoChunkRequest& request) override;
    [[nodiscard]] backend::BusinessBotEvents business_bot_file_events(const backend::BusinessBotEventsQuery& query) override;
    [[nodiscard]] backend::BusinessBotAttachmentChunk business_bot_file_chunk(const backend::BusinessBotAttachmentChunkRequest& request) override;
    [[nodiscard]] backend::BusinessBotEvents business_bot_voice_events(const backend::BusinessBotEventsQuery& query) override;
    [[nodiscard]] backend::BusinessBotAttachmentChunk business_bot_voice_chunk(const backend::BusinessBotAttachmentChunkRequest& request) override;
    [[nodiscard]] backend::BusinessBotEvents business_bot_music_events(const backend::BusinessBotEventsQuery& query) override;
    [[nodiscard]] backend::BusinessBotAttachmentChunk business_bot_music_chunk(const backend::BusinessBotAttachmentChunkRequest& request) override;
    [[nodiscard]] backend::BusinessBotEvents business_bot_video_events(const backend::BusinessBotEventsQuery& query) override;
    [[nodiscard]] backend::BusinessBotEvents business_bot_video_note_events(const backend::BusinessBotEventsQuery& query) override;
    [[nodiscard]] backend::BusinessBotEvents business_bot_animation_events(const backend::BusinessBotEventsQuery& query) override;
    [[nodiscard]] backend::BusinessBotEvents business_bot_sticker_events(const backend::BusinessBotEventsQuery& query) override;
    [[nodiscard]] backend::BusinessBotAttachmentChunk business_bot_video_chunk(const backend::BusinessBotAttachmentChunkRequest& request) override;
    [[nodiscard]] backend::BusinessBotAttachmentChunk business_bot_video_note_chunk(const backend::BusinessBotAttachmentChunkRequest& request) override;
    [[nodiscard]] backend::BusinessBotAttachmentChunk business_bot_animation_chunk(const backend::BusinessBotAttachmentChunkRequest& request) override;
    [[nodiscard]] backend::BusinessBotAttachmentChunk business_bot_sticker_chunk(const backend::BusinessBotAttachmentChunkRequest& request) override;
    [[nodiscard]] backend::BusinessBotDeletion business_bot_delete_messages(const backend::BusinessBotDeleteRequest& request) override;
    [[nodiscard]] backend::BusinessBotDeletion business_bot_delete_received_messages(const backend::BusinessBotDeleteRequest& request) override;
    [[nodiscard]] backend::BusinessBotUsername business_bot_set_username(const backend::BusinessBotUsernameRequest& request) override;
    [[nodiscard]] backend::BusinessBotPhoto business_bot_set_photo(const backend::BusinessBotPhotoRequest& request) override;
    [[nodiscard]] backend::BusinessBotBio business_bot_set_bio(const backend::BusinessBotBioRequest& request) override;
    [[nodiscard]] backend::BusinessBotName business_bot_set_name(const backend::BusinessBotNameRequest& request) override;
    [[nodiscard]] backend::BusinessBotRead business_bot_mark_read(const backend::BusinessBotReadRequest& request) override;
    [[nodiscard]] backend::BusinessBotReply business_bot_reply(const backend::BusinessBotTextReply& reply) override;
    [[nodiscard]] backend::BusinessBotLookup lookup_business_bots(const std::string& query) override;
    [[nodiscard]] backend::BusinessBotChat business_bot_chat(const std::string& conversation_id,
        const std::optional<backend::BusinessBotChatUpdate>& update = {}) override;
    [[nodiscard]] backend::BusinessIntro business_intro(const std::optional<backend::BusinessIntroUpdate>& update = {}) override;
    [[nodiscard]] backend::BusinessLocation business_location(const std::optional<backend::BusinessLocationUpdate>& update = {}) override;
    [[nodiscard]] backend::BirthdaySettings birthday(const std::optional<backend::BirthdayUpdate>& update = {}) override;
    [[nodiscard]] backend::BusinessTimezones business_timezones() override;
    [[nodiscard]] backend::PeerBusinessHours peer_business_hours(const std::string& conversation_id) override;
    [[nodiscard]] backend::PeerProfileDetails peer_profile_details(const std::string& conversation_id) override;
    [[nodiscard]] backend::QuickReplies list_quick_replies() override;
    [[nodiscard]] backend::QuickReply quick_reply(const std::string& id, const std::optional<backend::QuickReplyUpdate>& update = {}) override;
    [[nodiscard]] backend::QuickReplyPhotoUploadResult upload_quick_reply_photo(
        const std::string& id, const backend::QuickReplyUpdate& update, const std::string& filename,
        const std::string& content, const std::string& request_id, ChunkedUploadProgressCallback progress = {},
        std::size_t chunk_size = 256 * 1024) override;
    [[nodiscard]] backend::QuickReplyPhotoBatchUploadResult upload_quick_reply_photos(
        const std::string& id, const backend::QuickReplyUpdate& update,
        const std::vector<backend::QuickReplyPhotoUploadPart>& photos, const std::string& request_id,
        ChunkedUploadProgressCallback progress = {}, std::size_t chunk_size = 256 * 1024) override;
    [[nodiscard]] backend::QuickReplyPhotoBatchUploadResult upload_quick_reply_photo_album(
        const std::string& id, const backend::QuickReplyUpdate& update,
        const std::vector<backend::QuickReplyPhotoUploadPart>& photos, const std::string& request_id,
        ChunkedUploadProgressCallback progress = {}, std::size_t chunk_size = 256 * 1024) override;
    [[nodiscard]] backend::QuickReplySendResult send_quick_reply(const std::string& conversation, const std::string& id,
                                                                long long revision, const std::string& send_key) override;
    [[nodiscard]] backend::QuickReplyMediaUploadResult upload_quick_reply_file(
        const std::string& id, const backend::QuickReplyUpdate& update, const std::string& filename,
        const std::string& mime_type, const std::string& content, const std::string& request_id,
        ChunkedUploadProgressCallback progress = {}, std::size_t chunk_size = 256 * 1024) override;
    [[nodiscard]] backend::QuickReplyMediaUploadResult upload_quick_reply_voice(
        const std::string& id, const backend::QuickReplyUpdate& update, const std::string& filename,
        const std::string& content, const std::string& request_id,
        ChunkedUploadProgressCallback progress = {}, std::size_t chunk_size = 256 * 1024) override;
    [[nodiscard]] backend::QuickReplyMediaUploadResult upload_quick_reply_video_note(
        const std::string& id, const backend::QuickReplyUpdate& update, const std::string& filename,
        const std::string& content, const std::string& request_id,
        ChunkedUploadProgressCallback progress = {}, std::size_t chunk_size = 256 * 1024) override;
    [[nodiscard]] backend::EmojiStatus emoji_status(const std::optional<backend::EmojiStatusUpdate>& update = {}) override;
    [[nodiscard]] backend::EmojiStatusCatalog emoji_status_catalog(const std::string& actor) override;
    [[nodiscard]] std::uint64_t emoji_status_catalog_change_sequence() const noexcept override {
        return sticker_catalog_change_sequence() + emoji_status_change_sequence_.load();
    }
    [[nodiscard]] backend::VoicePrivacy voice_privacy(const std::optional<backend::VoicePrivacyUpdate>& update = {}) override;
    [[nodiscard]] backend::PresencePrivacy presence_privacy(const std::optional<backend::PeoplePrivacyRule>& update = {}) override;
    [[nodiscard]] backend::PrivateReadTime private_read_time(const std::string& conversation, const std::string& message) override;
    [[nodiscard]] backend::PeoplePrivacy call_privacy(const std::optional<backend::PeoplePrivacyRule>& update = {}) override;
    [[nodiscard]] backend::PeoplePrivacy forward_privacy(const std::optional<backend::PeoplePrivacyRule>& update = {}) override;
    [[nodiscard]] backend::PeoplePrivacy profile_photo_privacy(const std::optional<backend::PeoplePrivacyRule>& update = {}) override;
    [[nodiscard]] backend::PeoplePrivacy profile_bio_privacy(const std::optional<backend::PeoplePrivacyRule>& update = {}) override;
    [[nodiscard]] backend::MessagePrivacy message_privacy(const std::optional<backend::MessagePrivacyUpdate>& update = {}) override;
    [[nodiscard]] AckResult account_delete(const std::string& password,
                                           const std::string& two_fa_code = {});
    [[nodiscard]] backend::BlockedUsersResult list_blocked_users() override;
    [[nodiscard]] AckResult block_user(const std::string& target_user_id);
    [[nodiscard]] AckResult unblock_user(const std::string& target_user_id);
    [[nodiscard]] AckResult set_conversation_mute(const std::string& conversation_id,
                                                  long long muted_until_ms);
    [[nodiscard]] backend::DraftListResult list_drafts() override;
    [[nodiscard]] AckResult save_draft(const std::string& conversation_id,
                                       const std::string& text,
                                       const std::string& reply_to_message_id = {});
    [[nodiscard]] AckResult save_formatted_draft(const backend::ConversationDraft& draft) override;
    [[nodiscard]] AckResult clear_draft(const std::string& conversation_id);
    [[nodiscard]] AckResult set_conversation_pinned(const std::string& conversation_id,
                                                    bool pinned);
    [[nodiscard]] AckResult set_conversation_archived(const std::string& conversation_id,
                                                      bool archived);
    [[nodiscard]] AckResult set_conversation_unread_mark(const std::string& conversation_id, bool unread_mark) override;
    [[nodiscard]] AckResult update_profile_avatar(const std::string& attachment_id);
    [[nodiscard]] backend::PersonalChannelResult personal_channel() override;
    [[nodiscard]] backend::PersonalChannelResult update_personal_channel(const std::string& conversation_id,
        long long revision) override;
    [[nodiscard]] backend::ProfilePhotosResult profile_photos() override;
    [[nodiscard]] backend::ProfilePhotosResult delete_profile_photo(const std::string& photo_id, long long revision) override;
    [[nodiscard]] AckResult update_conversation_avatar(const std::string& conversation_id,
                                                       const std::string& attachment_id);
    [[nodiscard]] backend::AvatarUploadResult upload_avatar(const std::string& conversation_id, const std::string& png_bytes) override;
    [[nodiscard]] PollActionResult create_poll(const std::string& conversation_id,
                                               const std::string& question,
                                               const std::vector<std::string>& options,
                                               bool multiple_choice = false);
    [[nodiscard]] PollActionResult get_poll(const std::string& conversation_id, const std::string& message_id) override;
    [[nodiscard]] backend::PollVotersResult poll_voters(const std::string& conversation_id, const std::string& message_id,
                                                        int option, int offset, int revision) override;
    [[nodiscard]] PollActionResult add_poll_option(const std::string& conversation_id, const std::string& message_id,
                                                   const std::string& text) override;
    [[nodiscard]] PollActionResult create_configured_poll(const std::string& conversation_id, const std::string& question,
        const std::vector<std::string>& options, bool multiple_choice, const backend::PollSettings& settings) override;
    [[nodiscard]] MessageResult create_checklist(const std::string& conversation_id, const std::string& title,
        const std::vector<std::string>& tasks, bool allow_add, bool allow_mark, bool silent, long long scheduled_at_ms) override;
    [[nodiscard]] MessageResult checklist(const std::string& conversation_id, const std::string& message_id,
        const std::optional<backend::ChecklistUpdate>& update = {}) override;
    [[nodiscard]] PollActionResult vote_poll(const std::string& conversation_id,
                                             const std::string& message_id,
                                             const std::vector<int>& option_indices);
    [[nodiscard]] PollActionResult close_poll(const std::string& conversation_id,
                                              const std::string& message_id);

    // Remote-control RPCs (modern client). The legacy session_gateway_client
    // covers the same surface for the scripted app_shell demo.
    [[nodiscard]] RemoteSessionStateResult remote_invite(
        const std::string& requester_device_id,
        const std::string& target_device_id);
    [[nodiscard]] RemoteRelayAssignmentResult remote_approve(
        const std::string& remote_session_id);
    [[nodiscard]] RemoteSessionTerminatedResult remote_reject(
        const std::string& remote_session_id);
    [[nodiscard]] RemoteSessionTerminatedResult remote_cancel(
        const std::string& remote_session_id);
    [[nodiscard]] RemoteSessionTerminatedResult remote_terminate(
        const std::string& remote_session_id);
    [[nodiscard]] RemoteSessionTerminatedResult remote_disconnect(
        const std::string& remote_session_id,
        const std::string& reason = "peer_disconnected");
    [[nodiscard]] RemoteRendezvousResult remote_rendezvous_request(
        const std::string& remote_session_id);

    // M122: voice/video calls
    [[nodiscard]] CallStateResult call_invite(const std::string& callee_user_id,
                                              const std::string& callee_device_id,
                                              const std::string& kind);
    [[nodiscard]] CallStateResult call_accept(const std::string& call_id);
    [[nodiscard]] CallStateResult call_invite_with_options(
        const std::string& user, const std::string& device, const std::string& kind,
        const backend::CallOptions& options) override;
    [[nodiscard]] CallStateResult call_accept_with_options(
        const std::string& id, const backend::CallOptions& options) override;
    [[nodiscard]] CallStateResult call_heartbeat(const std::string& id) override;
    [[nodiscard]] CallStateResult get_call(const std::string& id) override;
    [[nodiscard]] CallStateResult get_call_request(const std::string& request_id) override;
    [[nodiscard]] backend::PendingCallsResult pending_calls() override;
    [[nodiscard]] CallStateResult call_decline(const std::string& call_id);
    [[nodiscard]] CallStateResult call_decline_with_reason(
        const std::string& call_id, const std::string& reason) override;
    [[nodiscard]] CallStateResult call_end(const std::string& call_id);
    [[nodiscard]] backend::CallRendezvousResult call_media_rendezvous(const std::string& call_id) override;
    [[nodiscard]] backend::CallHistoryResult list_call_history(const std::string& before, int limit) override;
    [[nodiscard]] backend::ConferenceResult create_conference(
        const std::string& title, const std::vector<std::string>& invited_user_ids) override;
    [[nodiscard]] backend::ConversationCallsResult list_conversation_calls(const std::string& before = {}) override;
    [[nodiscard]] backend::ConversationCallResult get_conversation_call(const std::string& conversation_id) override;
    [[nodiscard]] backend::ConversationCallResult start_conversation_call(
        const std::string& conversation_id, const std::string& send_key) override;
    [[nodiscard]] backend::ConversationCallResult join_conversation_call(
        const std::string& conversation_id, const std::string& conference_id) override;
    [[nodiscard]] backend::ConversationCallResult end_conversation_call(
        const std::string& conversation_id, const std::string& conference_id, long long revision) override;
    [[nodiscard]] backend::ConferenceResult join_conference(
        const std::string& conference_id, const std::string& link_token) override;
    [[nodiscard]] backend::ConferenceResult create_conference_with_options(
        const std::string& title, const std::vector<std::string>& invited,
        const std::vector<std::string>& video_users) override;
    [[nodiscard]] backend::ConferenceInvitationsResult pending_conference_invitations() override;
    [[nodiscard]] backend::ConferenceCallInvitation get_conference_invitation(const std::string& id) override;
    [[nodiscard]] backend::ConferenceCallInvitation decline_conference_invitation(
        const std::string& id, const std::string& reason) override;
    [[nodiscard]] backend::ConferenceResult accept_conference_invitation(const std::string& id) override;
    [[nodiscard]] backend::ConferenceResult create_conference_link(const std::string& title) override;
    [[nodiscard]] backend::ConferencePreview preview_conference(
        const std::string& conference_id, const std::string& link_token) override;
    [[nodiscard]] backend::AckResult release_conference_membership(
        const std::string& conference_id, std::uint64_t local_membership_id) override;
    [[nodiscard]] backend::ConferenceResult rotate_conference_link(
        const std::string& conference_id, long long revision) override;
    [[nodiscard]] backend::ConferenceResult get_conference(const std::string& conference_id) override;
    [[nodiscard]] backend::ConferenceMembershipResult get_conference_membership(
        const std::string& conference_id) override;
    [[nodiscard]] backend::ConferenceResult update_conference_media_state(
        const std::string& conference_id, long long media_sequence, bool muted, bool camera_enabled) override;
    [[nodiscard]] backend::ConferenceMediaResult conference_media_rendezvous(
        const std::string& conference_id, bool restart_media = false) override;
    [[nodiscard]] backend::ConferenceResult leave_conference(const std::string& conference_id) override;
    [[nodiscard]] backend::ConferenceResult end_conference(
        const std::string& conference_id, long long revision) override;
    [[nodiscard]] backend::ConferenceResult revoke_conference_link(
        const std::string& conference_id, long long revision) override;
    [[nodiscard]] AckResult delete_call_history(const std::string& call_id, bool delete_all, bool for_everyone) override;
    [[nodiscard]] AckResult delete_call_history_entries(
        const std::vector<std::string>& call_ids, bool for_everyone) override;
    [[nodiscard]] backend::ChatFoldersResult get_chat_folders() override;
    [[nodiscard]] backend::ChatFoldersResult set_chat_folders(long long revision, const std::vector<backend::ChatFolder>& folders) override;
    [[nodiscard]] backend::ArchiveSettingsResult get_archive_settings() override;
    [[nodiscard]] backend::ArchiveSettingsResult set_archive_settings(long long revision, const std::string& policy, bool archive_and_mute) override;
    [[nodiscard]] backend::ScheduledMessagesResult list_scheduled_messages(const std::string& conversation_id) override;
    [[nodiscard]] MessageResult reschedule_pending_message(const std::string& conversation_id, const std::string& message_id,
                                                           long long due_at_ms) override;
    [[nodiscard]] MessageResult reschedule_pending_message(const std::string& conversation_id,
                                                           const std::string& message_id, long long due_at_ms,
                                                           std::optional<int> schedule_repeat_period) override;
    [[nodiscard]] MessageResult send_pending_message_now(const std::string& conversation_id, const std::string& message_id) override;
    [[nodiscard]] backend::ConversationHistoryResult clear_saved_messages(const std::string& conversation_id, bool remove) override;
    [[nodiscard]] backend::ConversationHistoryResult update_conversation_history(const std::string& conversation_id,
                                                                                bool remove, bool for_everyone) override;
    [[nodiscard]] backend::ConversationHistoryResult delete_channel(const std::string& conversation_id) override;
    [[nodiscard]] backend::AutoDeleteResult auto_delete(const std::string& conversation_id,
                                                       std::optional<int> seconds = std::nullopt) override;
    [[nodiscard]] backend::AutoDeleteResult apply_default_auto_delete(const std::vector<std::string>& conversation_ids) override;
    // data_json must be a JSON object literal like '{"key":"a"}'
    [[nodiscard]] RemoteInputAckResult remote_input_event(
        const std::string& remote_session_id,
        const std::string& kind,
        const std::string& data_json);

    [[nodiscard]] const std::string& session_id() const noexcept { return session_id_; }
    [[nodiscard]] const std::string& user_id() const noexcept { return user_id_; }

    [[nodiscard]] backend::BusinessBotEvents business_bot_edit_events(
        const backend::BusinessBotEventsQuery& query) override;
    [[nodiscard]] backend::BusinessBotDeletionEvents business_bot_deletion_events(
        const backend::BusinessBotEventsQuery& query) override;
    [[nodiscard]] backend::BusinessBotDeletionEvents business_bot_media_deletion_events(
        const backend::BusinessBotEventsQuery& query) override;

    [[nodiscard]] backend::PhotoAlbumSendResult send_photo_album_once(
        const std::string& conversation_id, const std::vector<backend::PhotoAlbumUploadPart>& photos,
        const std::string& request_id, const backend::MessageSendOptions& options = {},
        ChunkedUploadProgressCallback progress = {}, std::size_t chunk_size = 256 * 1024) override;

    [[nodiscard]] backend::PhotoAlbumSendResult send_media_album_once(
        const std::string& conversation_id, const std::vector<backend::PhotoAlbumUploadPart>& parts,
        const std::string& request_id, const backend::MessageSendOptions& options = {},
        ChunkedUploadProgressCallback progress = {}, std::size_t chunk_size = 256 * 1024) override;

    [[nodiscard]] backend::PhotoAlbumForwardResult forward_photo_album_once(
        const std::string& source_conversation_id, const std::vector<std::string>& source_message_ids,
        const std::string& target_conversation_id, const std::string& request_id,
        const backend::MessageForwardOptions& options = {}) override;

    [[nodiscard]] backend::PhotoAlbumForwardResult forward_media_album_once(
        const std::string& source_conversation_id, const std::vector<std::string>& source_message_ids,
        const std::string& target_conversation_id, const std::string& request_id,
        const backend::MessageForwardOptions& options = {}) override;

private:
    [[nodiscard]] LoginResult verify_phone_otp(const backend::PhoneOtpSignInRequest& request,
                                              const std::string& display_name, bool require_signup);
    [[nodiscard]] backend::StoryAlbums request_story_albums(const std::string& type,
        const std::string& request, const std::string& owner);
    [[nodiscard]] backend::StoryAlbumLink request_story_album_link(const std::string& type,
        const std::string& request, const std::string& owner, const std::string& album_id,
        const std::string& url);
    [[nodiscard]] backend::PhotoAlbumForwardResult forward_album_once(
        const std::string& source_conversation_id, const std::vector<std::string>& source_message_ids,
        const std::string& target_conversation_id, const std::string& request_id,
        const backend::MessageForwardOptions& options, bool media_album);
    [[nodiscard]] backend::PhotoAlbumSendResult send_album_once(
        const std::string& conversation_id, const std::vector<backend::PhotoAlbumUploadPart>& parts,
        const std::string& request_id, const backend::MessageSendOptions& options,
        ChunkedUploadProgressCallback progress, std::size_t chunk_size, bool media_album);
    [[nodiscard]] backend::BusinessBotDeletion request_business_bot_deletion(
        const backend::BusinessBotDeleteRequest& request, std::uint32_t permission,
        const std::string& operation, const std::string& response_type);
    [[nodiscard]] std::optional<JsonObject> request_business_bots(const std::string& operation,
        const std::string& payload, const std::string& response_type, backend::AckResult& result);
    enum class BusinessBotContent { Text, Photo, File, Voice, Music, Video, VideoNote, Animation, Sticker, Edit };
    [[nodiscard]] backend::BusinessBotEvents request_business_bot_events(
        const backend::BusinessBotEventsQuery& query, BusinessBotContent kind);
    [[nodiscard]] backend::BusinessBotDeletionEvents request_business_bot_deletion_events(
        const backend::BusinessBotEventsQuery& query, const std::string& operation, const std::string& response_type);
    [[nodiscard]] backend::BusinessBotAttachmentChunk request_business_bot_attachment_chunk(
        const backend::BusinessBotAttachmentChunkRequest& request, BusinessBotContent kind);
    [[nodiscard]] backend::QuickReplyPhotoBatchUploadResult upload_quick_reply_photo_batch(
        bool grouped, const std::string& id, const backend::QuickReplyUpdate& update,
        const std::vector<backend::QuickReplyPhotoUploadPart>& photos, const std::string& request_id,
        ChunkedUploadProgressCallback progress, std::size_t chunk_size);
    [[nodiscard]] backend::QuickReplyMediaUploadResult upload_quick_reply_media(
        const std::string& kind, const std::string& id, const backend::QuickReplyUpdate& update,
        const std::string& filename, const std::string& mime_type, const std::string& content,
        const std::string& request_id, ChunkedUploadProgressCallback progress, std::size_t chunk_size);
    struct ChunkedUploadRequest {
        std::string init_type;
        std::string init_payload;
        std::string complete_type;
        std::string complete_fields;
        std::string request_id;
        std::string expected_actor;
        std::string expected_session;
        bool require_binding = false;
    };
    [[nodiscard]] std::optional<std::string> upload_content(
        const ChunkedUploadRequest& request, const std::string& content,
        ChunkedUploadProgressCallback progress, std::size_t chunk_size, backend::AckResult& error);
    [[nodiscard]] MessagePinResult request_pin_update(
        const std::string& operation, const std::string& payload,
        const std::string& conversation_id, const std::string& message_id, bool pinned);
    [[nodiscard]] MessageResult forward_message_with_request(
        const std::string& source_conversation_id, const std::string& source_message_id,
        const std::string& target_conversation_id, const std::string& request_id,
        const backend::MessageForwardOptions& options, const std::string& actor);
    [[nodiscard]] MessageSearchResult search_messages_impl(const std::string& query,
                                                          const std::string& conversation_id, int limit, int offset,
                                                          bool archived_only);
    void bind_authenticated_session(const std::string& session_id, const std::string& user_id);
    void claim_conference_membership(backend::ConferenceResult& result);
    [[nodiscard]] backend::ConversationCallResult operate_conversation_call(
        const std::string& conversation_id, const std::string& operation,
        const std::string& conference_id = {}, long long revision = 0, const std::string& send_key = {});
    [[nodiscard]] privacy::AccountInactivityResult request_account_inactivity(const std::string& payload);
    MessageResult upload_attachment(
        const std::string& conversation_id, const std::string& caption, const std::string& filename,
        const std::string& mime_type, const std::string& content, const backend::MessageSendOptions& options,
        const backend::TextFormatting& formatting, const media::DocumentMedia* attributes,
        ChunkedUploadProgressCallback progress, std::size_t chunk_size, const std::string& request_id = {});
    [[nodiscard]] ConversationActionResult create_group_request(const std::vector<std::string>& participants,
        const std::string& title, std::optional<int> auto_delete_seconds, const std::string& photo_png);
    [[nodiscard]] ConversationActionResult create_channel_request(const std::string& title,
        const std::string& description, const std::string& username, const std::string& photo_png);
    [[nodiscard]] MessageResult send_text(const std::string& conversation_id, const std::string& reply_to,
                                          const std::string& text, bool silent, long long scheduled_at_ms,
                                          const backend::TextFormatting* formatting, const std::string& request_id = {},
                                          int schedule_repeat_period = 0, bool clear_draft = true);
    [[nodiscard]] backend::TextSendPreflight request_send_preflight(
        const std::string& request_type, const std::string& response_type,
        const std::string& request, const std::vector<backend::TextSendTarget>& targets);
    enum class SendCapabilityMode { RepeatOnly, Text, Media, ReliableMedia, PhotoAlbum, MediaAlbum };
    [[nodiscard]] AckResult check_send_support(
        const backend::MessageSendOptions& options, SendCapabilityMode mode);
    [[nodiscard]] MessageResult edit_text(const std::string& conversation_id, const std::string& message_id,
        const std::string& text, const backend::TextFormatting* formatting);
    void dispatcher_loop();
    void heartbeat_loop();

    [[nodiscard]] std::string next_correlation_id();
    [[nodiscard]] int next_sequence();
    [[nodiscard]] backend::LanguageDirectoryResult language_directory(
        bool public_catalog, bool suggestion_request = false);
    [[nodiscard]] backend::LanguagePackResult fetch_language_pack(const std::string& language_code, bool public_catalog);

    [[nodiscard]] std::string compose_envelope(const std::string& type,
                                               const std::string& correlation_id,
                                               const std::string& payload_body);
    [[nodiscard]] std::optional<std::string> send_and_wait(const std::string& type,
                                                           const std::string& payload_body,
                                                           std::string* correlation_id = nullptr);

    std::mutex connection_lifecycle_mutex_;
    net::TcpLineClient tcp_;
    std::unique_ptr<MutationRequestCache> mutation_requests_;
    struct LocalConferenceMembership {
        std::string session_id;
        std::set<std::uint64_t> claims;
    };
    std::mutex conference_membership_mutex_;
    std::unordered_map<std::string, LocalConferenceMembership> conference_memberships_;
    std::uint64_t next_conference_membership_id_ = 0;
    std::string session_id_;
    std::string user_id_;
    std::atomic<int> correlation_counter_ {0};
    std::atomic<int> sequence_counter_ {0};
    std::atomic<std::uint64_t> contacts_change_sequence_ {0};
    std::atomic<std::uint64_t> story_feed_change_sequence_ {0};
    std::atomic<std::uint64_t> conversation_calls_change_sequence_ {0};
    std::atomic<std::uint64_t> gif_catalog_change_sequence_ {0};
    std::atomic<std::uint64_t> sticker_catalog_change_sequence_ {0};
    std::atomic<std::uint64_t> emoji_status_change_sequence_ {0};

    unsigned rpc_timeout_ms_ {3000};

    std::atomic<bool> running_ {false};
    std::thread dispatcher_;
    std::thread heartbeat_;
    std::atomic<unsigned> heartbeat_interval_ms_ {0};
    std::mutex heartbeat_mutex_;
    std::condition_variable heartbeat_wakeup_;

    std::mutex handler_mutex_;
    PushHandler push_handler_;
    backend::PushSubscriptions push_subscriptions_;
    bool push_session_bound_{false};
};

}  // namespace telegram_like::client::transport
