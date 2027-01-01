#pragma once

#include "media/document_media.h"
#include "media/gif_catalog.h"
#include "media/photo_item.h"
#include "media/attachment_item.h"
#include "media/sticker_catalog.h"
#include "calls/call_message.h"
#include "localization/language_pack.h"

#include <cstdint>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace telegram_like::client::backend {

struct LoginResult {
    bool ok {false};
    std::string session_id;
    std::string user_id;
    std::string display_name;
    std::string device_id;
    std::string error_code;
    std::string error_message;
    // Preferred login identifier when supplied by authenticated session inspection.
    std::string identifier;
    bool new_account = false;
};

using RegisterResult = LoginResult;

struct ProfileNameParts {
    std::string first_name;
    std::string last_name;
};

struct ProfileResult {
    bool ok {false};
    std::string user_id;
    std::string username;
    std::string display_name;
    std::string error_code;
    std::string error_message;
    std::string email;
    std::string avatar_attachment_id;
    std::string bio;
    int bio_limit {0};
    bool can_change_username {false};
    bool name_parts_supported {false};
    std::optional<ProfileNameParts> name_parts;
};

struct UserSearchEntry {
    std::string user_id;
    std::string username;
    std::string display_name;
    bool online {false};
    bool is_contact {false};
};

struct UserSearchResult {
    bool ok {false};
    std::vector<UserSearchEntry> results;
    std::string error_code;
    std::string error_message;
};

struct MessageSearchEntry {
    std::string conversation_id;
    std::string conversation_title;
    std::string message_id;
    std::string sender_user_id;
    std::string text;
    long long created_at_ms {0};
    std::string attachment_id;
    std::string filename;
    std::string snippet;
};

struct MessageSearchResult {
    bool ok {false};
    std::vector<MessageSearchEntry> results;
    int next_offset {0};
    bool has_more {false};
    std::string error_code;
    std::string error_message;
};

struct ContactCard {
    std::string user_id;
    std::string display_name;
    std::string username;
    std::string vcard;
};

struct TextSpan {
    int offset {0};
    int length {0};
    std::string tags;

    [[nodiscard]] bool is_spoiler() const {
        std::string_view rest(tags);
        for (;;) {
            const auto split=rest.find('\\');
            if (rest.substr(0,split)=="||") return true;
            if (split==rest.npos) return false;
            rest.remove_prefix(split+1);
        }
    }
};

struct TextBlock {
    int position {0};
    int length {0};
    std::string tag;
    int quote_id {0};
};

struct TextFormatting {
    std::vector<TextSpan> spans;
    std::vector<TextBlock> blocks;

    [[nodiscard]] bool empty() const { return spans.empty() && blocks.empty(); }
    [[nodiscard]] bool has_spoilers() const {
        for (const auto& span : spans) {
            if (span.is_spoiler()) return true;
        }
        return false;
    }
};

struct PollOption {
    std::string text;
    int vote_count {0};
    std::string photo_attachment_id {};
};

struct PollSnapshot {
    std::vector<PollOption> options;
    bool multiple_choice {false};
    bool closed {false};
    int total_voters {0};
    int revision {0};
    std::optional<std::vector<int>> my_choices;
    std::string description;
    bool revoting {true};
    long long close_at_ms {0};
    bool results_hidden {false};
    bool quiz {false};
    std::vector<int> correct_options;
    std::string explanation;
    bool public_votes = false;
    bool open_answers = false;
    bool shuffle_options = false;
    std::vector<int> option_order;
    std::string explanation_photo_id {};
    std::optional<bool> can_close;
    std::optional<bool> can_add_option;

    [[nodiscard]] int option_at(int position) const {
        if (option_order.size() != options.size()) return position;
        const int index = option_order[position];
        return index >= 0 && index < int(options.size()) ? index : position;
    }
};

struct PollSettings {
    std::string description;
    std::string photo_b64;
    bool revoting {true};
    long long close_at_ms {0};
    bool hide_results {false};
    std::vector<int> correct_options;
    std::string explanation;
    bool public_votes = false;
    bool open_answers = false;
    bool shuffle_options = false;
    std::vector<std::string> option_photos_b64 {};
    std::string explanation_photo_b64 {};
};

struct PollVoter {
    std::string user_id;
    std::string display_name;
};

struct ChecklistTask {
    int id {0};
    std::string text;
    std::string done_by;
    long long done_at_ms {0};
};

struct ChecklistSnapshot {
    std::vector<ChecklistTask> tasks;
    bool allow_add {false};
    bool allow_mark {false};
    int revision {0};
};

struct ChecklistUpdate {
    int revision {0};
    int task_id {0};
    std::optional<bool> done;
    std::string new_task;
};

struct PinMessageAction {
    std::string message_id;
    bool notify_members {false};
    bool operator==(const PinMessageAction&) const = default;
};

struct MessageMentionStatus {
    std::string user_id;
    bool mentioned {false};
    bool unread {false};
    bool pinned {false};
    int version {0};
    bool operator==(const MessageMentionStatus&) const = default;
};

struct ConversationMentionState {
    std::string conversation_id;
    std::string user_id;
    long long unread_count {0};
    long long pinned_unread_count {0};
    int version {0};
    bool operator==(const ConversationMentionState&) const = default;
};

struct MessageMentionUpdate {
    std::string message_id;
    MessageMentionStatus status;
};

struct MessageMentionsResult {
    bool ok {false};
    ConversationMentionState state;
    std::vector<MessageMentionUpdate> messages;
    std::string error_code;
    std::string error_message;
};

struct BusinessBotAuthor {
    std::string id;
    std::string name;
    std::string username;
    bool operator==(const BusinessBotAuthor&) const = default;
};

struct MessageResult {
    bool ok {false};
    std::string message_id;
    std::string text;
    std::string sender_user_id;
    long long created_at_ms {0};
    std::string attachment_id;
    std::string filename;
    std::string mime_type;
    long long size_bytes {0};
    std::string preview_text;
    std::string reply_to_message_id;
    std::string forwarded_from_conversation_id;
    std::string forwarded_from_message_id;
    std::string forwarded_from_sender_user_id;
    std::string reaction_summary;
    bool pinned {false};
    bool silent {false};
    long long scheduled_at_ms {0};
    bool scheduled {false};
    std::string error_code;
    std::string error_message;
    std::optional<ContactCard> contact_card;
    TextFormatting formatting;
    std::optional<ChecklistSnapshot> checklist;
    std::optional<media::DocumentMedia> document_media;
    std::string story_reply_to_id;
    std::string conversation_id;
    std::string forwarded_from_name;
    std::optional<calls::CallMessage> call_action;
    std::string request_id;
    bool replayed {false};
    int schedule_repeat_period{0};
    std::optional<PollSnapshot> poll;
    std::optional<bool> media_unread;
    std::optional<PinMessageAction> pin_action;
    std::optional<MessageMentionStatus> mention_status;
    std::string grouped_id;
    std::optional<BusinessBotAuthor> business_bot;
};

struct MessageReactionResult {
    bool ok {false};
    std::string conversation_id;
    std::string message_id;
    std::string actor_user_id;
    std::string emoji;
    std::string reaction_summary;
    std::string error_code;
    std::string error_message;
};

enum class MessagePinScope { Everyone, OnlyMe };

struct MessagePinResult {
    bool ok {false};
    std::string conversation_id;
    std::string message_id;
    std::string actor_user_id;
    bool pinned {false};
    std::string error_code;
    std::string error_message;
};

inline constexpr std::size_t attachment_chunk_max_bytes = 64 * 1024;
inline constexpr std::size_t attachment_upload_max_bytes = 64 * 1024 * 1024;

struct AttachmentChunkResult {
    bool ok{false};
    std::string attachment_id;
    std::string conversation_id;
    std::string uploader_user_id;
    std::string filename;
    std::string mime_type;
    long long size_bytes{0};
    long long offset_bytes{0};
    bool complete{false};
    std::string content;
    std::string error_code;
    std::string error_message;
};

struct AttachmentFetchResult {
    bool ok {false};
    std::string attachment_id;
    std::string conversation_id;
    std::string uploader_user_id;
    std::string filename;
    std::string mime_type;
    long long size_bytes {0};
    std::string content;
    std::string error_code;
    std::string error_message;
};

struct DeviceEntry {
    std::string device_id;
    std::string label;
    std::string platform;
    bool trusted {false};
    bool active {false};
};

struct DeviceListResult {
    bool ok {false};
    std::vector<DeviceEntry> devices;
    std::string error_code;
    std::string error_message;
};

struct SyncedMessage {
    std::string message_id;
    std::string sender_user_id;
    std::string text;
    long long created_at_ms {0};
    bool edited {false};
    bool deleted {false};
    std::string attachment_id;
    std::string filename;
    std::string mime_type;
    long long size_bytes {0};
    std::string reply_to_message_id;
    std::string forwarded_from_conversation_id;
    std::string forwarded_from_message_id;
    std::string forwarded_from_sender_user_id;
    std::string reaction_summary;
    bool pinned {false};
    bool silent {false};
    long long scheduled_at_ms {0};
    bool scheduled {false};
    std::optional<ContactCard> contact_card;
    TextFormatting formatting;
    std::optional<PollSnapshot> poll;
    std::optional<ChecklistSnapshot> checklist;
    std::optional<media::DocumentMedia> document_media;
    std::string story_reply_to_id;
    std::string forwarded_from_name;
    std::optional<calls::CallMessage> call_action;
    int schedule_repeat_period{0};
    std::optional<bool> media_unread;
    std::optional<PinMessageAction> pin_action;
    std::optional<MessageMentionStatus> mention_status;
    std::string grouped_id;
    std::optional<BusinessBotAuthor> business_bot;
};

struct ReadMarker {
    std::string user_id;
    std::string last_read_message_id;
};

struct SyncedChange {
    int version {0};
    std::string kind;
    std::string message_id;
    std::string sender_user_id;
    std::string text;
    std::string reader_user_id;
    std::string last_read_message_id;
    std::string reply_to_message_id;
    std::string forwarded_from_conversation_id;
    std::string forwarded_from_message_id;
    std::string forwarded_from_sender_user_id;
    std::string reaction_summary;
    bool pinned {false};
    bool silent {false};
    long long scheduled_at_ms {0};
    bool scheduled {false};
    TextFormatting formatting;
    std::optional<PollSnapshot> poll;
    std::optional<ChecklistSnapshot> checklist;
    std::string forwarded_from_name;
    int schedule_repeat_period{0};
    std::string attachment_id;
    std::optional<bool> media_unread;
    std::optional<PinMessageAction> pin_action;
    std::optional<MessageMentionStatus> mention_status;
    std::string grouped_id;
    std::optional<BusinessBotAuthor> business_bot;
};

struct GroupPolicy {
    static constexpr int kChangeInfo = 1 << 13;
    static constexpr int kEditOwnTag = 1 << 12;
    int allowed {0};
    int supported {0};
    int slowmode_seconds {0};
    int revision {0};
};

struct GroupPolicyResult {
    bool ok {false};
    GroupPolicy policy;
    std::string error_code;
    std::string error_message;
};

struct GroupMemberTagUpdate {
    std::string target_user_id;
    std::string tag;
    long long revision = 0;
};

struct GroupMemberTagSnapshot {
    long long revision = 0;
    std::map<std::string, std::string> tags;
};

struct ConversationPreferencesState {
    std::string conversation_id;
    std::string user_id;
    bool pinned = false;
    bool archived = false;
    long long muted_until_ms = 0;
    int version = 0;
    std::optional<bool> unread_mark;
};

struct SyncedConversation {
    std::string conversation_id;
    std::string title;
    std::optional<long long> unread_count;
    std::vector<std::string> participant_user_ids;
    std::vector<SyncedMessage> messages;
    std::vector<ReadMarker> read_markers;
    int version {0};
    std::vector<SyncedChange> changes;
    std::string next_before_message_id;
    bool has_more {false};
    bool pinned {false};
    bool archived {false};
    long long muted_until_ms {0};
    std::string peer_kind;
    bool full_snapshot {false};
    std::map<std::string, std::string> roles;
    std::string channel_username;
    std::string channel_description;
    std::optional<int> group_permissions;
    int auto_delete_seconds {0};
    std::string avatar_attachment_id;
    std::optional<GroupMemberTagSnapshot> group_member_tags;
    std::optional<std::map<std::string, std::string>> user_display_names;
    std::optional<ConversationPreferencesState> preferences_state;
    std::optional<ConversationMentionState> mention_state;
};

struct SyncResult {
    bool ok {false};
    std::vector<SyncedConversation> conversations;
    std::string error_code;
    std::string error_message;
    bool full_snapshot {false};
    std::vector<std::string> removed_conversation_ids;
};

enum class SavedMessageGroupKind { Notes, Chat, Author, HiddenAuthor };

struct SavedMessageGroup {
    std::string group_id;
    SavedMessageGroupKind kind {SavedMessageGroupKind::Notes};
    std::string title;
    long long message_count {0};
    SyncedMessage last_message;
    std::string source_conversation_id;
    std::string peer_user_id;
    bool can_open_source {false};
};

struct SavedMessageGroupsResult {
    bool ok {false};
    std::string conversation_id;
    std::vector<SavedMessageGroup> groups;
    std::string next_before;
    long long version {0};
    std::string error_code;
    std::string error_message;
};

// A selected subset, deliberately distinct from ordinary synchronization.
struct SavedMessageGroupHistoryResult {
    bool ok {false};
    SavedMessageGroup group;
    SyncedConversation conversation;
    std::string error_code;
    std::string error_message;
};

struct ConversationActionResult {
    bool ok {false};
    SyncedConversation conversation;
    std::string error_code;
    std::string error_message;
};

struct ChannelLookupResult {
    bool ok {false};
    std::string conversation_id;
    std::string title;
    std::string username;
    std::string description;
    bool joined {false};
    std::string error_message;
};

struct SyncCursor {
    std::string conversation_id;
    std::string last_message_id;
    int version {0};
    int preference_version {0};
};

struct ContactNote {
    std::string text;
    std::vector<TextSpan> spans;
    std::vector<TextBlock> blocks;
};

struct ContactEntry {
    std::string user_id;
    std::string display_name;
    bool online {false};
    std::optional<ContactNote> note;
};

struct ConversationDraft {
    std::string conversation_id;
    std::string text;
    std::string reply_to_message_id;
    long long updated_at_ms {0};
    TextFormatting formatting;
};

struct DraftListResult {
    bool ok {false};
    std::vector<ConversationDraft> drafts;
    std::string error_code;
};

struct BlockedUser {
    std::string user_id;
    std::string display_name;
    long long blocked_at_ms {0};
};

struct BlockedUsersResult {
    bool ok {false};
    std::vector<BlockedUser> users;
    std::string error_code;
    std::string error_message;
};

struct ContactListResult {
    bool ok {false};
    std::vector<ContactEntry> contacts;
    std::string error_code;
    std::string error_message;
};

struct ContactShareResult {
    bool ok {false};
    std::string user_id;
    std::string display_name;
    std::string username;
    std::string share_text;
    std::string error_code;
    std::string error_message;
};

struct SharedMediaEntry {
    std::string conversation_id;
    std::string message_id;
    std::string sender_user_id;
    std::string text;
    long long created_at_ms {0};
    std::string attachment_id;
    std::string filename;
    std::string mime_type;
    long long size_bytes {0};
    std::string link;
};

struct SharedMediaPageResult {
    bool ok {false};
    std::string conversation_id;
    std::string kind;
    std::vector<SharedMediaEntry> entries;
    int next_offset {0};
    bool has_more {false};
    std::string error_code;
    std::string error_message;
};

struct PrivacyExceptions {
    std::vector<std::string> always_allow_user_ids;
    std::vector<std::string> never_allow_user_ids;
    std::vector<std::string> always_allow_group_ids;
    std::vector<std::string> never_allow_group_ids;
};
using GroupInviteExceptions = PrivacyExceptions;

struct AccountSettingsResult {
    bool ok {false};
    std::string user_id;
    bool notifications_enabled {true};
    bool message_preview_enabled {true};
    std::string who_can_add_to_groups {"everybody"};
    std::string phone_number_visibility {"contacts"};
    bool two_step_verification_enabled {false};
    bool passcode_lock_enabled {false};
    std::string proxy_mode {"system"};
    std::string proxy_host;
    int proxy_port {0};
    std::string proxy_secret;
    std::string error_code;
    std::string error_message;
    std::optional<GroupInviteExceptions> group_invite_exceptions;
};

struct AccountFeaturesResult {
    bool ok {false};
    std::string user_id;
    bool premium {false};
    int stars_balance {0};
    int wallet_balance {0};
    int gifts_available {0};
    int stories_count {0};
    std::string emoji_status;
    std::string last_story_title;
    std::string last_gift_title;
    std::string error_code;
    std::string error_message;
    bool scheduled_repeats_supported{false};
    bool text_send_clear_draft_supported{false};
    bool media_send_clear_draft_supported{false};
    bool media_send_once_supported{false};
    bool photo_album_send_supported{false};
    bool photo_album_forward_supported{false};
    bool message_forward_silent_supported{false};
    bool photo_album_forward_silent_supported{false};
    bool message_forward_schedule_supported{false};
    bool photo_album_forward_schedule_supported{false};
    bool photo_album_send_schedule_supported{false};
    bool media_album_send_supported{false};
    bool media_album_send_schedule_supported{false};
    bool media_album_forward_supported{false};
    bool media_album_forward_silent_supported{false};
    bool media_album_forward_schedule_supported{false};
};

enum class PresenceApproximation { Unknown, Recently, Week, Month, LongAgo };

struct PresenceUser {
    std::string user_id;
    bool online {false};
    long long last_seen_at_ms {0};
    PresenceApproximation approximation = PresenceApproximation::Unknown;
};

struct PresenceResult {
    bool ok {false};
    std::vector<PresenceUser> users;
    std::string error_code;
    std::string error_message;
};

struct AckResult {
    bool ok {false};
    std::string error_code;
    std::string error_message;
    std::optional<ConversationPreferencesState> preferences_state;
};

struct PhoneOtpChallengeResult : AckResult {
    std::string phone_number;
    int code_length = 0;
    int expires_in_seconds = 0;
    bool supports_signup = false;
};

struct PhoneOtpSignInRequest {
    std::string phone_number;
    std::string code;
    std::string device_id;
    std::string two_factor_code;
    std::optional<ProfileNameParts> names;
};

struct TextSendTarget {
    std::string conversation_id;
    std::string target_user_id;
    bool operator==(const TextSendTarget&) const = default;
};

struct TextSendCheck {
    TextSendTarget target;
    bool allowed = false;
    std::string error_code;
    std::string error_message;
};

struct TextSendPreflight : AckResult {
    std::vector<TextSendCheck> checks;
};

struct PhotoSendPreflightRequest {
    std::vector<TextSendTarget> targets;
    std::string filename;
    std::string mime_type;
    long long size_bytes = 0;
    std::string caption;
    std::string comment;
    TextFormatting formatting;
    bool silent = false;
    long long scheduled_at_ms = 0;
};

struct PhotoAlbumUploadPart {
    std::string filename;
    std::string content;
    std::string text;
    TextFormatting formatting;
    std::string mime_type{"image/png"};
    std::optional<media::DocumentMedia> document_media;
};

struct PhotoAlbumSendResult : AckResult {
    std::string conversation_id;
    std::string request_id;
    std::vector<std::string> message_ids;
    std::vector<MessageResult> messages;
    bool replayed{false};
};

struct PhotoAlbumForwardResult : AckResult {
    std::string source_conversation_id;
    std::vector<std::string> source_message_ids;
    std::string conversation_id;
    std::string request_id;
    std::vector<std::string> message_ids;
    std::vector<MessageResult> messages;
    bool replayed{false};
    bool drop_author{false};
    bool drop_media_captions{false};
    bool silent{false};
};

struct SessionCallSettingsResult : AckResult {
    // Only ok confirms authorization; failures never imply incoming calls are enabled.
    bool calls_disabled {true};
};

struct LanguageSuggestion {
    std::string language_code;
    std::string switch_text;
    bool operator==(const LanguageSuggestion&) const = default;
};

struct LanguageDirectoryResult : AckResult {
    std::vector<localization::LanguageDescriptor> languages;
    std::optional<LanguageSuggestion> suggestion;
};

struct LanguagePackResult : AckResult {
    localization::LanguagePack pack;
};

struct LanguagePackDifferenceResult : AckResult {
    localization::LanguagePackDifference difference;
};

struct UserAvatarResult : AckResult {
    std::string user_id;
    std::string avatar_attachment_id;
};

struct MessageMediaReadTarget {
    std::string conversation_id;
    std::string message_id;
    std::string attachment_id;
    bool operator==(const MessageMediaReadTarget&) const = default;
};

struct MessageMediaReadResult : AckResult {
    MessageMediaReadTarget target;
};

struct ConversationUnreadState {
    std::string conversation_id;
    std::string user_id;
    long long unread_count = 0;
    int version = 0;
    std::string last_read_message_id;
};

struct ConversationReadResult : AckResult {
    std::string conversation_id;
    std::string last_read_message_id;
    std::optional<ConversationUnreadState> unread_state;
};

struct GroupMemberTags : AckResult {
    std::string conversation_id;
    GroupMemberTagSnapshot current;
    bool can_manage = false;
    bool can_edit_own = false;
};

struct PeoplePrivacyRule {
    int revision = 0;
    std::string audience = "everybody";
    PrivacyExceptions exceptions;
    std::optional<bool> hide_read_time;
    std::optional<std::string> public_photo_png;
    bool supports_group_exceptions = false;
};

using VoicePrivacyUpdate = PeoplePrivacyRule;

struct PeoplePrivacy : AckResult {
    PeoplePrivacyRule rule;
    std::string public_avatar_attachment_id;
};
using PresencePrivacy = PeoplePrivacy;

struct MessagePrivacyUpdate {
    int revision = 0;
    std::string audience = "everybody";
};

struct MessagePrivacy : AckResult {
    MessagePrivacyUpdate rule;
    bool premium = false;
};

enum class PrivateReadTimeState { Unavailable, Hidden, Available };

struct PrivateReadTime : AckResult {
    PrivateReadTimeState state = PrivateReadTimeState::Unavailable;
    long long read_at_ms = 0;
};

struct VoicePrivacy : AckResult {
    VoicePrivacyUpdate rule;
    bool premium = false;
};

struct PollVotersResult : AckResult {
    std::vector<PollVoter> voters;
    int option = 0;
    int revision = 0;
    int total = 0;
    int next_offset = 0;
};

struct AvatarUploadResult : AckResult {
    std::string attachment_id;
};

struct ProfilePhotosResult : AckResult {
    std::string user_id;
    long long revision = 0;
    std::string current_photo_id;
    std::vector<std::string> photo_ids;
};

struct PersonalChannel {
    std::string conversation_id;
    std::string title;
    std::string username;
    int subscriber_count = 0;
    std::string latest_message_id;
    std::string latest_message_text;
    long long latest_message_at_ms = 0;
    std::string avatar_attachment_id;
};

struct PersonalChannelResult : AckResult {
    std::string user_id;
    long long revision = 0;
    std::optional<PersonalChannel> channel;
    std::vector<PersonalChannel> choices;
};

struct ProfileUsernameCheckResult : AckResult {
    std::string username;
};

struct ConversationInvite {
    std::string invite_id;
    bool approval_required {false};
    long long expires_at_ms {0};
};

struct CreateConversationInviteResult : AckResult {
    ConversationInvite invite;
    std::string token;
};

struct ConversationInviteSourceResult : AckResult {
    ConversationInvite invite;
    std::string conversation_id;
    std::string token;
    std::string url;
    bool permanent = false;
};

struct ConversationInvitesResult : AckResult {
    std::vector<ConversationInvite> links;
};

struct RedeemConversationInviteResult : AckResult {
    bool pending {false};
    SyncedConversation conversation;
};

struct ConversationJoinRequest {
    std::string user_id;
    std::string invite_id;
    long long requested_at_ms {0};
    std::string display_name;
};

struct ConversationJoinRequestsResult : AckResult {
    std::vector<ConversationJoinRequest> requests;
};

struct TwoFaStatusResult {
    bool ok {false};
    bool enabled {false};
    std::string error_message;
};

struct TwoFaSetupResult {
    bool ok {false};
    std::string secret;
    std::string provisioning_uri;
    std::string error_code;
    std::string error_message;
};

struct AccountExportResult {
    bool ok {false};
    std::string user_id;
    long long exported_at_ms {0};
    int devices {0};
    int sessions {0};
    int contacts {0};
    int push_tokens {0};
    int authored_messages {0};
    std::string error_code;
    std::string error_message;
};

struct AccountArchiveChat {
    std::string id;
    std::string title;
    std::string kind;
    bool is_public {false};
};

struct AccountArchiveIndex : AckResult {
    std::string user_id;
    std::string metadata_json;
    std::vector<AccountArchiveChat> chats;
    std::string next_after_chat_id;
};

struct StoryItem {
    std::string id;
    std::string owner_user_id;
    std::string caption;
    std::string audience;
    long long created_at_ms {0};
    long long expires_at_ms {0};
    bool on_profile {false};
    bool viewed {false};
    int view_count {-1};
    bool liked = false;
    int like_count = -1;
    std::string mime_type = "image/png";
    long long publication_order = 0;
    bool read = false;
    bool pinned_to_top = false;
};

struct StoryOptions {
    std::string caption;
    std::string audience {"contacts"};
    std::vector<std::string> selected_user_ids;
    int duration_hours {24};
    bool on_profile {true};
    std::string mime_type = "image/png";
};

struct StoryResult : AckResult {
    StoryItem story;
    bool removed {false};
};

enum class StoryManageOperation { Delete, AddToProfile, RemoveFromProfile, PinToTop, UnpinFromTop };

struct StoryListResult : AckResult {
    std::vector<StoryItem> stories;
    std::string next_before;
    int pin_limit = 0;
    int pinned_count = 0;
};

struct StoryViewer {
    std::string user_id;
    std::string display_name;
    long long viewed_at_ms = 0;
    bool liked = false;
};

struct StoryViewers : AckResult {
    std::vector<StoryViewer> viewers;
    std::string next_before;
    int total = 0;
};

struct StoryPhotoResult : AckResult {
    std::string contents;
};

struct StoryMediaResult : StoryPhotoResult {
    std::string mime_type = "image/png";
};

struct StoryAlbum {
    std::string id;
    std::string title;
    std::vector<StoryItem> stories;
};

struct StoryAlbums : AckResult {
    std::string owner_user_id;
    long long revision = 0;
    bool can_edit = false;
    std::vector<StoryAlbum> albums;
    bool can_reorder = false;
    bool has_own_stories = false;
    bool can_share = false;
};

struct StoryAlbumLink : AckResult {
    std::string url;
    std::string owner_user_id;
    std::string owner_name;
    StoryAlbum album;
};

enum class StoryAlbumOperation { Create, Update, Delete };

struct StoryAlbumMutation {
    StoryAlbumOperation operation = StoryAlbumOperation::Create;
    long long revision = 0;
    std::string id;
    std::string title;
    std::vector<std::string> story_ids;
};

enum class NotificationActivityKind { Reaction, PollVote };

struct NotificationActivity {
    std::string event_id;
    NotificationActivityKind kind = NotificationActivityKind::Reaction;
    std::string conversation_id;
    std::string message_id;
    std::string actor_user_id;
    std::string actor_display_name;
    long long version = 0;
    long long created_at_ms = 0;
    bool unread = false;
    bool can_notify = false;
    bool notify = false;
    bool show_sender = false;
    bool show_preview = false;
    std::string emoji;
    int option_index = -1;
    std::string target_text;
    TextFormatting target_formatting;
    std::string target_mime_type;
    std::string target_filename;
    std::optional<media::DocumentMedia> target_document_media;
    std::optional<ContactCard> target_contact_card;
    std::string poll_question;
    std::string poll_option;
    bool poll_quiz = false;
};

struct NotificationActivityPage : AckResult {
    std::vector<NotificationActivity> items;
    std::string next_cursor;
};

enum class ReactionNotificationSource { Nobody = 0, Contacts = 1, Everyone = 2 };

struct ReactionNotificationSettings : AckResult {
    int revision = 0;
    ReactionNotificationSource messages_from = ReactionNotificationSource::Everyone;
    ReactionNotificationSource poll_votes_from = ReactionNotificationSource::Everyone;
    bool show_previews = true;

    [[nodiscard]] bool enabled() const {
        return messages_from != ReactionNotificationSource::Nobody || poll_votes_from != ReactionNotificationSource::Nobody;
    }
};

struct ReactionNotificationSettingsUpdate {
    int revision = 0;
    std::optional<ReactionNotificationSource> messages_from;
    std::optional<ReactionNotificationSource> poll_votes_from;
    std::optional<bool> show_previews;
};

struct NotificationToneLimits {
    int max_size_bytes = 100 * 1024;
    int max_duration_ms = 5000;
    int max_saved_count = 100;
};

struct NotificationTone {
    std::string tone_id;
    std::string file_name;
    std::string mime_type;
    int size_bytes = 0;
    int duration_ms = 0;
    std::string sha256;
    long long created_at_ms = 0;
};

struct NotificationToneCatalog : AckResult {
    int revision = 0;
    std::vector<NotificationTone> tones;
    NotificationToneLimits limits;
    bool upload_available = false;
};

struct NotificationToneResult : AckResult {
    NotificationTone tone;
    std::string contents;
    NotificationToneCatalog catalog;
};

struct NotificationActorPolicyResult : AckResult {
    std::string sender_user_id;
    bool enabled {false};
    int revision {0};
    long long next_change_ms {0};
};

struct MessagePinsQuery {
    std::string conversation_id;
    std::string around_message_id;
    bool include_anchor {true};
    std::string before_message_id;
    std::string after_message_id;
    int limit {50};
    std::string text_query;
    std::string expected_token;
    std::string sender_user_id;
    long long around_created_at_ms {0};

    bool operator==(const MessagePinsQuery&) const = default;
};

struct MessagePinsResult : AckResult {
    MessagePinsQuery query;
    SyncedConversation conversation;
    int count {0};
    int matched_count {0};
    int start_index {0};
    int selected_index {-1};
    std::optional<SyncedMessage> selected_message;
    std::string top_message_id;
    std::string oldest_message_id;
    std::string next_before_message_id;
    std::string next_after_message_id;
    std::string state_token;
    std::string page_token;
    bool can_manage {false};
    bool target_can_pin {false};
    bool target_pinned {false};
    bool target_is_old {false};
};

struct MessagePinsClearResult : AckResult {
    std::string conversation_id;
    std::string expected_token;
    int affected_count {0};
    int remaining_count {0};
    std::string state_token;
    int version {0};
};

struct NotificationException {
    std::string conversation_id;
    std::string category;
    std::optional<long long> muted_until_ms;
    bool sound_enabled{true};
    std::optional<bool> preview_enabled;
    bool remove{false};
    bool inherit_sound{false};
    std::optional<std::string> tone_id;
};

struct NotificationRules : AckResult {
    int revision{0};
    bool account_enabled{true};
    bool account_previews{true};
    std::map<std::string, bool> categories;
    std::vector<NotificationException> exceptions;
    std::map<std::string, long long> category_mutes;
    std::map<std::string, bool> category_sounds;
    std::map<std::string, std::string> category_tones;

    [[nodiscard]] bool category_sound_enabled(const std::string& category) const {
        const auto found = category_sounds.find(category);
        return found == category_sounds.end() || found->second;
    }

    [[nodiscard]] bool conversation_sound_enabled(const std::string& conversation, const std::string& category) const {
        for (const auto& entry : exceptions) {
            if (entry.conversation_id == conversation) {
                return entry.inherit_sound ? category_sound_enabled(category) : entry.sound_enabled;
            }
        }
        return category_sound_enabled(category);
    }

    [[nodiscard]] std::string category_tone_id(const std::string& category) const {
        const auto found = category_tones.find(category);
        return found == category_tones.end() ? std::string() : found->second;
    }

    [[nodiscard]] std::string conversation_tone_id(const std::string& conversation, const std::string& category) const {
        for (const auto& entry : exceptions) {
            if (entry.conversation_id == conversation && !entry.inherit_sound) {
                return entry.tone_id.value_or("");
            }
        }
        return category_tone_id(category);
    }

    [[nodiscard]] long long muted_until(const std::string& category) const {
        const auto found = category_mutes.find(category);
        return found == category_mutes.end() ? 0 : found->second;
    }

    [[nodiscard]] bool category_enabled(const std::string& category, long long now_ms) const {
        const auto found = categories.find(category);
        return (found == categories.end() || found->second) && muted_until(category) <= now_ms;
    }
};

struct NotificationRulesUpdate {
    int revision{0};
    std::string category;
    std::optional<bool> enabled;
    std::vector<NotificationException> exceptions;
    std::optional<long long> category_muted_until_ms;
    bool clear_exceptions = false;
    std::optional<bool> category_sound_enabled;
    std::optional<std::string> category_tone_id;
};

struct BusinessHoursInterval {
    int start = 0;
    int end = 0;
};

struct BusinessHoursUpdate {
    bool enabled = false;
    std::string timezone;
    std::vector<BusinessHoursInterval> week;
    long long revision = 0;
};

struct BusinessHours : AckResult {
    BusinessHoursUpdate schedule;
    bool premium = false;
};

struct BusinessAutomationRule {
    bool enabled = false;
    std::string template_id;
    bool all_except = true;
    std::vector<std::string> include_types;
    std::vector<std::string> include_users;
    std::vector<std::string> exclude_types;
    std::vector<std::string> exclude_users;
    int days = 7;
    std::string schedule = "always";
    long long from_ms = 0;
    long long until_ms = 0;
    bool offline_only = false;
    long long revision = 0;
};

struct BusinessAutomation : AckResult {
    BusinessAutomationRule rule;
    bool premium = false;
    bool template_available = false;
};

struct BusinessLink {
    std::string id;
    std::string url;
    std::string title;
    std::string text;
    TextFormatting formatting;
    int clicks = 0;
};

enum class BusinessLinkOperation { Create, Update, Delete };

struct BusinessLinkMutation {
    BusinessLinkOperation operation = BusinessLinkOperation::Create;
    long long revision = 0;
    BusinessLink link;
};

struct BusinessLinks : AckResult {
    long long revision = 0;
    bool premium = false;
    int limit = 0;
    int message_limit = 0;
    std::vector<BusinessLink> links;
    std::vector<std::string> personal_links;
};

struct BusinessLinkResolution : AckResult {
    std::string target_user_id;
    std::string text;
    TextFormatting formatting;
};

inline constexpr std::uint32_t business_bot_permissions_mask = 0x7FFF;

struct BusinessBotIdentity {
    std::string id;
    std::string username;
    std::string name;
    bool is_bot = false;
    bool supports_business = false;
    bool own_result = false;
    bool operator==(const BusinessBotIdentity&) const = default;
};

struct BusinessBotRecipients {
    bool all_except = true;
    std::vector<std::string> include_types;
    std::vector<std::string> include_users;
    std::vector<std::string> exclude_types;
    std::vector<std::string> exclude_users;
    bool operator==(const BusinessBotRecipients&) const = default;
};

struct BusinessBotConfiguration {
    std::string bot_id;
    BusinessBotRecipients recipients;
    std::uint32_t permissions = 1;
    bool operator==(const BusinessBotConfiguration&) const = default;
};

struct BusinessBotsUpdate {
    BusinessBotConfiguration configuration;
    long long revision = 0;
};

struct BusinessBots : AckResult {
    std::string user_id;
    long long revision = 0;
    bool premium = false;
    bool can_edit = false;
    bool can_disconnect = false;
    bool configuration_available = false;
    bool execution_available = false;
    BusinessBotConfiguration configuration;
    std::optional<BusinessBotIdentity> current_bot;
    std::uint32_t execution_permissions = 0;
    bool execution_reconnect_required = false;
    std::uint32_t pending_execution_permissions = 0;
    bool photo_access_available = false;
    bool photo_access_pending = false;
    bool file_access_available = false;
    bool file_access_pending = false;
    bool voice_access_available = false;
    bool voice_access_pending = false;
    bool music_access_available = false;
    bool music_access_pending = false;
    bool video_access_available = false;
    bool video_access_pending = false;
    bool video_note_access_available = false;
    bool video_note_access_pending = false;
    bool animation_access_available = false;
    bool animation_access_pending = false;
    bool sticker_access_available = false;
    bool sticker_access_pending = false;
    bool edit_access_available = false;
    bool edit_access_pending = false;
    bool deletion_events_available = false;
    bool deletion_events_pending = false;
    bool media_deletion_events_available = false;
    bool media_deletion_events_pending = false;
};

enum class BusinessBotChatAction { Pause, Resume, Remove };

struct BusinessBotChatUpdate {
    long long configuration_revision = 0;
    long long pause_revision = 0;
    BusinessBotChatAction action = BusinessBotChatAction::Pause;
};

struct BusinessBotChat : AckResult {
    std::string user_id;
    std::string conversation_id;
    std::string peer_user_id;
    std::string bot_id;
    long long configuration_revision = 0;
    long long pause_revision = 0;
    std::optional<BusinessBotIdentity> current_bot;
    bool eligible = false;
    bool paused = false;
    bool can_pause = false;
    bool can_remove = false;
    bool execution_available = false;
    std::uint32_t execution_permissions = 0;
    bool execution_reconnect_required = false;
    std::uint32_t pending_execution_permissions = 0;
};

enum class BusinessBotLookupState { Empty, Ready, Unsupported };

struct BusinessBotLookup : AckResult {
    std::string user_id;
    std::string query;
    BusinessBotLookupState state = BusinessBotLookupState::Empty;
    std::vector<BusinessBotIdentity> bots;
};

struct BusinessBotConnection {
    std::string owner_user_id;
    std::string owner_name;
    std::string connection_id;
    long long configuration_revision = 0;
    long long pause_revision = 0;
    std::uint32_t execution_permissions = 0;
};

struct BusinessBotConnectionsQuery {
    std::string after_owner_user_id;
    int limit = 30;
};

struct BusinessBotConnections : AckResult {
    std::string bot_user_id;
    std::vector<BusinessBotConnection> connections;
    std::string next_owner_user_id;
    bool has_more = false;
};

struct BusinessBotEventsQuery {
    std::string owner_user_id;
    std::string connection_id;
    long long after_event_id = 0;
    int limit = 30;
};

struct BusinessBotEvent {
    long long event_id = 0;
    std::string conversation_id;
    std::string peer_user_id;
    MessageResult message;
};

struct BusinessBotEvents : AckResult {
    std::string bot_user_id;
    BusinessBotConnection connection;
    std::vector<BusinessBotEvent> events;
    long long next_event_id = 0;
    bool has_more = false;
};

struct BusinessBotDeletionEvent {
    long long event_id = 0;
    std::string conversation_id;
    std::string peer_user_id;
    std::string message_id;
};

struct BusinessBotDeletionEvents : AckResult {
    std::string bot_user_id;
    BusinessBotConnection connection;
    std::vector<BusinessBotDeletionEvent> events;
    long long next_event_id = 0;
    bool has_more = false;
};

struct BusinessBotPhotoChunkRequest {
    std::string owner_user_id;
    std::string connection_id;
    std::string conversation_id;
    std::string message_id;
    std::string attachment_id;
    long long pause_revision = 0;
    long long offset_bytes = 0;
    std::size_t limit_bytes = attachment_chunk_max_bytes;
};

struct BusinessBotPhotoChunk : AckResult {
    std::string bot_user_id;
    BusinessBotConnection connection;
    std::string conversation_id;
    std::string peer_user_id;
    std::string message_id;
    std::string attachment_id;
    std::string filename;
    std::string mime_type;
    long long size_bytes = 0;
    long long offset_bytes = 0;
    bool complete = false;
    std::string content;
};

// Keep the established photo request type while sharing its range coordinates.
using BusinessBotAttachmentChunkRequest = BusinessBotPhotoChunkRequest;

struct BusinessBotAttachmentChunk : AckResult {
    std::string bot_user_id;
    BusinessBotConnection connection;
    std::string conversation_id;
    std::string peer_user_id;
    std::string message_id;
    std::string attachment_id;
    std::string filename;
    std::string mime_type;
    long long size_bytes = 0;
    long long offset_bytes = 0;
    bool complete = false;
    std::string content;
    std::optional<media::DocumentMedia> document_media;
};

struct BusinessBotTextReply {
    std::string owner_user_id;
    std::string connection_id;
    std::string conversation_id;
    std::string request_id;
    std::string text;
    std::string reply_to_message_id;
    long long pause_revision = 0;
};

struct BusinessBotDeleteRequest {
    std::string owner_user_id;
    std::string connection_id;
    std::string conversation_id;
    std::string request_id;
    std::vector<std::string> message_ids;
    long long pause_revision = 0;
};

struct BusinessBotDeletion : AckResult {
    std::string bot_user_id;
    BusinessBotConnection connection;
    std::string conversation_id;
    std::string peer_user_id;
    std::string request_id;
    std::vector<std::string> deleted_message_ids;
    bool for_everyone = false;
    bool replayed = false;
};

struct BusinessBotUsernameRequest {
    std::string owner_user_id;
    std::string connection_id;
    // Empty removes the public username, preserving the login identity.
    std::string username;
};

struct BusinessBotUsername : AckResult {
    std::string bot_user_id;
    std::string owner_user_id;
    std::string connection_id;
    long long configuration_revision = 0;
    std::uint32_t execution_permissions = 0;
    bool changed = false;
};

struct BusinessBotPhotoRequest {
    std::string owner_user_id;
    std::string connection_id;
    // Square PNG bytes; empty removes only the selected main or public photo.
    std::string png_bytes;
    bool is_public {false};
};

struct BusinessBotPhoto : AckResult {
    std::string bot_user_id;
    std::string owner_user_id;
    std::string connection_id;
    long long configuration_revision = 0;
    std::uint32_t execution_permissions = 0;
    bool changed = false;
};

struct BusinessBotBioRequest {
    std::string owner_user_id;
    std::string connection_id;
    std::string bio;
};

struct BusinessBotBio : AckResult {
    std::string bot_user_id;
    std::string owner_user_id;
    std::string connection_id;
    long long configuration_revision = 0;
    std::uint32_t execution_permissions = 0;
    std::string bio;
    int bio_limit = 0;
    bool changed = false;
};

struct BusinessBotNameRequest {
    std::string owner_user_id;
    std::string connection_id;
    ProfileNameParts names;
};

struct BusinessBotName : AckResult {
    std::string bot_user_id;
    std::string owner_user_id;
    std::string connection_id;
    long long configuration_revision = 0;
    std::uint32_t execution_permissions = 0;
    ProfileNameParts names;
    std::string display_name;
    bool changed = false;
};

struct BusinessBotReadRequest {
    std::string owner_user_id;
    std::string connection_id;
    std::string conversation_id;
    std::string message_id;
    long long pause_revision = 0;
};

struct BusinessBotRead : AckResult {
    std::string bot_user_id;
    BusinessBotConnection connection;
    std::string conversation_id;
    std::string peer_user_id;
    std::string message_id;
    std::string last_read_message_id;
    bool changed = false;
};

struct BusinessBotReply : AckResult {
    std::string bot_user_id;
    BusinessBotConnection connection;
    std::string conversation_id;
    std::string peer_user_id;
    std::string request_id;
    std::string message_id;
    bool replayed = false;
    std::optional<MessageResult> message;
};

struct BusinessIntroFields {
    std::string title;
    std::string description;
    std::string greeting_icon;
};

struct BusinessIntroUpdate : BusinessIntroFields {
    long long revision = 0;
};

struct BusinessIntro : AckResult {
    BusinessIntroUpdate page;
    std::vector<std::string> greeting_icons;
    bool premium = false;
};

struct BusinessLocationFields {
    std::string address;
    std::optional<int> latitude_e6;
    std::optional<int> longitude_e6;
};

struct BusinessLocationUpdate : BusinessLocationFields {
    long long revision = 0;
};

struct BusinessLocation : AckResult {
    BusinessLocationUpdate location;
    bool premium = false;
};

struct BirthdayDate {
    int day = 0;
    int month = 0;
    int year = 0;
};

struct BirthdayPrivacy {
    std::string audience = "contacts";
    PrivacyExceptions exceptions;
};

struct BirthdayUpdate {
    long long revision = 0;
    std::optional<BirthdayDate> date;
    std::optional<BirthdayPrivacy> privacy;
};

struct BirthdaySettings : AckResult {
    long long revision = 0;
    std::optional<BirthdayDate> date;
    BirthdayPrivacy privacy;
};

struct PeerBusinessHours : AckResult {
    bool available = false;
    bool open_now = false;
    std::string timezone;
    std::vector<BusinessHoursInterval> week;
};

struct PeerProfileDetails : AckResult {
    PeerBusinessHours business_hours;
    std::string emoji_status;
    long long emoji_expires_at_ms = 0;
    BusinessIntroFields business_intro;
    BusinessLocationFields business_location;
    std::optional<BirthdayDate> birthday;
    std::string avatar_attachment_id;
    std::string bio;
    std::optional<PersonalChannel> personal_channel;
    std::optional<media::StickerItem> emoji_document;
    std::optional<media::OwnedEmojiStatusCollectible> emoji_collectible;
    // Older providers can omit public username details. Empty means removed.
    std::optional<std::string> username;
};

struct BusinessTimezone {
    std::string id;
    std::string name;
    int utc_offset = 0;
};

struct BusinessTimezones : AckResult {
    std::vector<BusinessTimezone> timezones;
};

struct QuickReplyShortcut {
    std::string id;
    std::string name;
    int count = 0;
};

struct QuickReplies : AckResult {
    std::vector<QuickReplyShortcut> shortcuts;
    bool premium = false;
};

struct QuickReplyMessage {
    std::string id;
    std::string text;
    TextFormatting formatting;
    std::optional<media::StickerItem> sticker;
    std::optional<media::GifItem> gif;
    std::optional<media::PhotoItem> photo;
    std::optional<media::AttachmentItem> file;
    std::optional<media::VoiceItem> voice;
    std::optional<media::VideoNoteItem> video_note;
    std::string grouped_id;
};

struct QuickReply : AckResult {
    std::string id;
    std::string name;
    std::vector<QuickReplyMessage> messages;
    long long revision = 0;
    bool premium = false;
    bool deleted = false;
};

struct QuickReplyPhotoUploadResult : QuickReply {
    std::string upload_request_id;
    std::string uploaded_photo_id;
    bool replayed = false;
};

struct QuickReplyPhotoUploadPart {
    std::string filename;
    std::string content;
    std::string text;
    TextFormatting formatting;
};

struct QuickReplyPhotoBatchUploadResult : QuickReply {
    std::string upload_request_id;
    std::vector<std::string> uploaded_photo_ids;
    std::vector<std::string> uploaded_group_ids;
    bool replayed = false;
};

struct QuickReplyMediaUploadResult : QuickReply {
    std::string upload_request_id;
    std::string uploaded_media_id;
    bool replayed = false;
};

enum class QuickReplyOperation { Create, Append, Edit, Remove, RemoveMany, Rename, Delete };

struct QuickReplyUpdate {
    QuickReplyOperation operation = QuickReplyOperation::Create;
    long long revision = 0;
    std::string name;
    std::string message_id;
    std::vector<std::string> message_ids;
    std::string text;
    TextFormatting formatting;
    std::string sticker_id;
    std::string gif_id;
    std::string photo_id;
    std::string file_id;
    std::string voice_id;
    std::string video_note_id;
};

struct QuickReplySendResult : AckResult {
    std::vector<MessageResult> messages;
    bool replayed = false;
};

struct EmojiStatus : AckResult {
    std::string text;
    long long expires_at_ms {0};
    int revision {0};
    bool premium {false};
    std::optional<media::StickerItem> document;
    std::optional<media::OwnedEmojiStatusCollectible> collectible;
};

struct EmojiStatusUpdate {
    std::string text;
    int duration_seconds {0};
    int revision {0};
    std::string document_id;
    std::string collectible_id;
};

struct EmojiStatusCatalog : AckResult {
    std::string user_id, scope;
    std::uint64_t revision = 0;
    EmojiStatus status;
    media::EmojiStatusLists lists;
    std::vector<media::OwnedEmojiStatusCollectible> collectibles;
    std::uint64_t collectibles_revision = 0;
    std::vector<media::EmojiStatusRecentEntry> recent_statuses;
};

struct PollActionResult {
    bool ok {false};
    std::string conversation_id;
    std::string message_id;
    bool closed {false};
    std::string error_code;
    std::string error_message;
    std::string sender_user_id;
    std::string question;
    long long created_at_ms {0};
    bool created {false};
    std::optional<PollSnapshot> poll;
    std::string attachment_id;
    std::string filename;
    std::string mime_type;
    long long size_bytes {0};
};

struct RemoteSessionStateResult {
    bool ok {false};
    std::string remote_session_id;
    std::string state;
    std::string target_user_id;
    std::string target_device_id;
    std::string error_code;
    std::string error_message;
};

struct RemoteRelayAssignmentResult {
    bool ok {false};
    std::string remote_session_id;
    std::string state;
    std::string relay_region;
    std::string relay_endpoint;
    std::string error_code;
    std::string error_message;
};

struct RemoteSessionTerminatedResult {
    bool ok {false};
    std::string remote_session_id;
    std::string state;
    std::string detail;
    std::string error_code;
    std::string error_message;
};

struct RemoteRendezvousCandidate {
    std::string kind;
    std::string address;
    int port {0};
    int priority {0};
};

// M122: voice/video call state result returned from CALL_INVITE/ACCEPT/
// DECLINE/END dispatch arms (server replies with CALL_STATE either way).
struct CallOptions {
    bool membership_lease = false;
    std::string request_id;
};

struct CallStateResult {
    bool ok {false};
    std::string call_id;
    std::string state;        // ringing | accepted | declined | ended | canceled
    std::string kind;         // audio | video
    std::string detail;
    std::string error_code;
    std::string error_message;
    std::string caller_user_id;
    std::string caller_device_id;
    std::string callee_user_id;
    std::string callee_device_id;
    int lease_timeout_ms = 0;
    bool owned_here = false;
    bool session_ownership_known = false;
    std::string caller_display_name;
    std::string callee_display_name;
    std::string request_id;
};

struct PendingCallsResult : AckResult {
    std::vector<CallStateResult> calls;
    bool has_more = false;
};

struct CallRendezvousResult {
    bool ok {false};
    std::string call_id;
    std::string endpoint;
    std::string sender_id;
    std::string recipient_id;
    std::string registration;
    std::string key_b64;
    std::string error_code;
    std::string error_message;
};

struct CallHistoryEntry {
    std::string call_id;
    std::string peer_user_id;
    std::string peer_display_name;
    bool outgoing = false;
    std::string kind;
    std::string outcome;
    long long started_at_ms = 0;
    long long duration_ms = 0;
    std::string conversation_id;
    std::string message_id;
    long long ended_at_ms = 0;
    long long message_version = 0;
};

struct CallHistoryResult {
    bool ok = false;
    std::vector<CallHistoryEntry> entries;
    std::string next_before;
    std::string error_code;
    std::string error_message;
};

struct ConferenceParticipant {
    std::string user_id;
    std::string device_id;
    long long joined_at_ms = 0;
    bool media_state_known = false;
    long long media_sequence = 0;
    bool muted = false;
    bool camera_enabled = false;
};

struct ConferencePreviewParticipant {
    std::string user_id;
    std::string display_name;
};

struct ConferencePreview : AckResult {
    std::string conference_id;
    std::string owner_user_id;
    std::string owner_display_name;
    std::string title;
    int participant_count = 0;
    std::vector<ConferencePreviewParticipant> participants;
    bool media_available = false;
};

struct ConferenceInvitationParticipant {
    std::string user_id;
    std::string display_name;
};

struct ConferenceCallInvitation : AckResult {
    std::string invitation_id;
    std::string conference_id;
    std::string caller_user_id;
    std::string caller_name;
    std::string callee_user_id;
    long long created_at_ms = 0;
    long long expires_at_ms = 0;
    bool video = false;
    std::string state;
    std::string detail;
    bool accepted_here = false;
    std::vector<ConferenceInvitationParticipant> other_participants;
};

struct ConferenceInvitationsResult : AckResult {
    std::vector<ConferenceCallInvitation> invitations;
};

struct ConferenceMembershipResult : AckResult {
    std::string conference_id;
    bool member_here = false;
};

struct ConferenceResult {
    bool ok = false;
    std::string conference_id;
    std::string owner_user_id;
    std::string title;
    std::vector<std::string> invited_user_ids;
    std::vector<std::string> pending_invited_user_ids;
    std::vector<ConferenceParticipant> participants;
    long long created_at_ms = 0;
    long long revision = 0;
    bool ended = false;
    bool link_available = false;
    bool media_available = false;
    std::string link_token;
    // Local view ownership only; never serialized or read from the service.
    std::uint64_t local_membership_id = 0;
    std::string error_code;
    std::string error_message;
    bool member_here = false;
    bool membership_known = false;
    bool media_state_supported = false;
    std::string conversation_id;
};

struct ConversationCallSummary {
    std::string conversation_id;
    std::string conference_id;
    std::string title;
    std::string peer_kind;
    long long revision = 0;
    int participant_count = 0;
    bool can_manage = false;
};

struct ConversationCallsResult : AckResult {
    std::vector<ConversationCallSummary> calls;
    std::string next_before;
};

struct ConversationCallResult : AckResult {
    std::string conversation_id;
    bool can_start = false;
    bool can_manage = false;
    std::optional<ConferenceResult> call;
};

struct ConferenceMediaPeer {
    std::string peer_user_id;
    CallRendezvousResult route;
};

struct ConferenceMediaResult {
    bool ok = false;
    std::string conference_id;
    std::vector<ConferenceMediaPeer> peers;
    std::string error_code;
    std::string error_message;
};

struct ChatFolder {
    std::string id;
    std::string name;
    std::vector<std::string> categories;
    std::vector<std::string> included;
    std::vector<std::string> excluded;
    bool exclude_archived = true;
    bool exclude_read = false;
    bool exclude_muted = false;
};

struct ChatFoldersResult {
    bool ok = false;
    long long revision = 0;
    std::vector<ChatFolder> folders;
    std::string error_code;
    std::string error_message;
};

struct ArchiveSettingsResult : AckResult {
    long long revision = 0;
    std::string unarchive_policy;
    bool archive_and_mute = false;
};

struct ScheduledMessagesResult : AckResult {
    std::string conversation_id;
    std::vector<SyncedMessage> messages;
    long long revision = 0;
};

struct AutoDeleteResult : AckResult {
    int seconds {0};
};

struct ConversationHistoryResult : AckResult {
    std::string conversation_id;
    bool removed = false;
    std::optional<SyncedConversation> conversation;
};

struct RemoteRendezvousResult {
    bool ok {false};
    std::string remote_session_id;
    std::string state;
    std::vector<RemoteRendezvousCandidate> candidates;
    std::string relay_region;
    std::string relay_endpoint;
    // M106 / D9: per-session AES-256-GCM key (base64). Empty when the server
    // is on a pre-M106 build or the session was created without a key.
    std::string relay_key_b64;
    std::string error_code;
    std::string error_message;
};

struct RemoteInputAckResult {
    bool ok {false};
    std::string remote_session_id;
    int sequence {0};
    std::string kind;
    std::string error_code;
    std::string error_message;
};

}

namespace telegram_like::client::transport {
using backend::LoginResult;
using backend::ProfileResult;
using backend::UserSearchEntry;
using backend::UserSearchResult;
using backend::MessageSearchEntry;
using backend::MessageSearchResult;
using backend::MessageResult;
using backend::MessageReactionResult;
using backend::MessagePinResult;
using backend::AttachmentFetchResult;
using backend::DeviceEntry;
using backend::DeviceListResult;
using backend::SyncedMessage;
using backend::ReadMarker;
using backend::SyncedChange;
using backend::SyncedConversation;
using backend::SyncResult;
using backend::ConversationActionResult;
using backend::SyncCursor;
using backend::ContactEntry;
using backend::ContactListResult;
using backend::ContactShareResult;
using backend::SharedMediaEntry;
using backend::SharedMediaPageResult;
using backend::AccountSettingsResult;
using backend::AccountFeaturesResult;
using backend::PresenceUser;
using backend::PresenceResult;
using backend::AckResult;
using backend::TwoFaSetupResult;
using backend::AccountExportResult;
using backend::PollActionResult;
using backend::RemoteSessionStateResult;
using backend::RemoteRelayAssignmentResult;
using backend::RemoteSessionTerminatedResult;
using backend::RemoteRendezvousCandidate;
using backend::CallStateResult;
using backend::RemoteRendezvousResult;
using backend::RemoteInputAckResult;
using backend::RegisterResult;
}
