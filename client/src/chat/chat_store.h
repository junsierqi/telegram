#pragma once

#include "backend/backend_models.h"
#include "backend/message_send_options.h"
#include "backend/message_forward_options.h"
#include "backend/text_send_operation.h"
#include "media/document_media.h"

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>

namespace telegram_like::client::chat {

struct PhotoAlbumForwardCommentReference {
    std::string local_message_id;
    std::string request_id;
    bool operator==(const PhotoAlbumForwardCommentReference&) const = default;
};

struct AttachmentCommentReference {
    std::string local_message_id;
    std::string request_id;
    std::string confirmed_message_id;
    bool operator==(const AttachmentCommentReference&) const = default;
};

struct PendingPhotoAlbumForwardSource {
    std::string conversation_id;
    std::string message_id;
    backend::MessageForwardOptions options;
    std::optional<PhotoAlbumForwardCommentReference> comment;
    std::string confirmed_comment_message_id;
    bool media_album = false;
    bool operator==(const PendingPhotoAlbumForwardSource&) const = default;
};

struct Message {
    std::string message_id;
    std::string conversation_id;
    std::string sender_user_id;
    std::string text;
    long long created_at_ms {0};
    bool edited {false};
    bool deleted {false};
    std::string delivery_state;
    std::string delivery_error;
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
    std::optional<backend::ContactCard> contact_card;
    backend::TextFormatting formatting;
    std::optional<backend::PollSnapshot> poll;
    std::optional<backend::ChecklistSnapshot> checklist;
    std::optional<media::DocumentMedia> document_media;
    std::string story_reply_to_id;
    std::string forwarded_from_name;
    std::optional<calls::CallMessage> call_action;
    std::string send_request_id;

    [[nodiscard]] std::string_view inline_mime() const noexcept {
        return media::inline_media_mime(document_media, mime_type);
    }
    int schedule_repeat_period{0};
    std::optional<bool> media_unread;
    std::optional<backend::PinMessageAction> pin_action;
    std::optional<backend::MessageMentionStatus> mention_status;
    bool send_clear_draft{true};
    std::optional<bool> send_media_clear_draft;
    std::string send_body_key;
    std::string grouped_id;
    std::optional<backend::BusinessBotAuthor> business_bot;
    int send_album_index{0};
    int send_album_size{0};
    std::optional<PendingPhotoAlbumForwardSource> send_forward_source;
    std::optional<AttachmentCommentReference> send_attachment_comment;
};

// A copy of one original text intent; retries never read the current composer.
struct PendingTextSend {
    std::string local_message_id;
    std::string conversation_id;
    std::string sender_user_id;
    std::string request_id;
    std::string text;
    backend::MessageSendOptions options;
    backend::TextFormatting formatting;
};

// Original per-file intent; protected bytes live in the frontend's scoped cache.
struct PendingAttachmentSend {
    std::string local_message_id;
    std::string conversation_id;
    std::string sender_user_id;
    std::string request_id;
    std::string text;
    backend::MessageSendOptions options;
    backend::TextFormatting formatting;
    std::string filename;
    std::string mime_type;
    long long size_bytes = 0;
    std::optional<media::DocumentMedia> document_media;
    std::string body_key;
    std::optional<AttachmentCommentReference> comment;
};

[[nodiscard]] bool valid_pending_attachment_send(const PendingAttachmentSend& intent);

struct PendingPhotoAlbumPart {
    std::string local_message_id;
    std::string body_key;
    std::string filename;
    long long size_bytes{0};
    std::string text;
    backend::TextFormatting formatting;
    std::string mime_type{"image/png"};
    std::optional<media::DocumentMedia> document_media;
};

// Device-local original metadata only; frontends retain protected part bytes.
struct PendingPhotoAlbumSend {
    std::string account_scope;
    std::string conversation_id;
    std::string sender_user_id;
    std::string request_id;
    std::string grouped_id;
    backend::MessageSendOptions options;
    std::vector<PendingPhotoAlbumPart> parts;
};

[[nodiscard]] bool valid_pending_photo_album_send(const PendingPhotoAlbumSend& intent);

// Selected metadata from an independently loaded view; never canonical history.
struct PhotoAlbumForwardSourceSnapshot {
    std::string account_scope;
    std::string actor_user_id;
    std::string conversation_id;
    std::vector<Message> messages;
};

using MessageForwardSourceSnapshot = PhotoAlbumForwardSourceSnapshot;

// One original source reference; Python resolves content and authorizes delivery.
struct PendingMessageForward {
    std::string account_scope;
    std::string conversation_id;
    std::string sender_user_id;
    std::string local_message_id;
    std::string request_id;
    std::string source_conversation_id;
    std::string source_message_id;
    backend::MessageForwardOptions options;
    std::optional<PhotoAlbumForwardCommentReference> comment;
    bool operator==(const PendingMessageForward&) const = default;
};

[[nodiscard]] bool valid_pending_message_forward(const PendingMessageForward& intent);

struct PendingPhotoAlbumForwardPart {
    std::string local_message_id;
    std::string source_message_id;
    bool operator==(const PendingPhotoAlbumForwardPart&) const = default;
};

// Original references only; Python authorizes and resolves the forwarded content.
struct PendingPhotoAlbumForward {
    std::string account_scope;
    std::string conversation_id;
    std::string sender_user_id;
    std::string request_id;
    std::string grouped_id;
    std::string source_conversation_id;
    backend::MessageForwardOptions options;
    std::vector<PendingPhotoAlbumForwardPart> parts;
    std::optional<PhotoAlbumForwardCommentReference> comment;
    bool media_album = false;
    bool operator==(const PendingPhotoAlbumForward&) const = default;
};

[[nodiscard]] bool valid_pending_photo_album_forward(const PendingPhotoAlbumForward& intent);

// Device-local ordinary composer intent. An empty body is a pending clear.
// The service still authorizes and owns every cloud draft operation.
struct LocalDraftState {
    backend::ConversationDraft draft;
    std::uint64_t revision = 0;
    bool dirty = true;
    std::string submitted_request_id;
    bool submitted_preserves_draft = false;
};

struct Conversation {
    std::string conversation_id;
    std::string title;
    std::vector<std::string> participant_user_ids;
    std::vector<backend::ReadMarker> read_markers;
    std::vector<Message> messages;
    std::size_t unread_count {0};
    std::string last_message_id;
    int sync_version {0};
    int unread_state_version {0};
    int preference_version {0};
    bool unread_mark {false};
    std::string history_next_before_message_id;
    bool history_has_more {false};
    bool pinned {false};
    bool archived {false};
    long long muted_until_ms {0};
    std::string peer_kind;
    std::map<std::string, std::string> roles;
    std::string channel_username;
    std::string channel_description;
    int group_permissions = 0;
    backend::GroupMemberTagSnapshot group_member_tags;
    int auto_delete_seconds {0};
    std::string avatar_attachment_id;
    std::map<std::string, std::string> user_display_names;
    int user_names_version {0};
    std::optional<backend::ConversationMentionState> mention_state;
};

struct MessageSearchResult {
    std::size_t index {0};
    std::string message_id;
    std::string sender_user_id;
    std::string snippet;
    long long created_at_ms {0};
};

enum class DeliveryState { Unknown, Received, Pending, Failed, Sent, Read };
struct DeliverySnapshot {
    DeliveryState state=DeliveryState::Unknown;
    std::vector<std::string> readers;
    bool operator==(const DeliverySnapshot&)const=default;
};

// Portable client state. Adapters serialize access; borrowed views are invalidated
// by mutations. Presentation, network clients and GUI ownership live elsewhere.
class ChatStore {
public:
    ChatStore() = default;
    ChatStore(const ChatStore& other);
    ChatStore& operator=(const ChatStore& other);
    ChatStore(ChatStore&& other) = default;
    ChatStore& operator=(ChatStore&& other) noexcept = default;

    // Explicitly share account data, starting an unselected, inactive view.
    // Ordinary copies remain independent value snapshots. Adapters serialize
    // mutations and invalidate views before replacing the account owner.
    [[nodiscard]] ChatStore fork_view();
    void apply_group_member_tags(const std::string& conversation_id, const backend::GroupMemberTagSnapshot& tags);
    void clear();
    [[nodiscard]] std::uint64_t stage_local_draft(backend::ConversationDraft draft);
    [[nodiscard]] const std::map<std::string, LocalDraftState>& local_drafts() const;
    [[nodiscard]] const LocalDraftState* local_draft(const std::string& conversation_id) const;
    [[nodiscard]] bool acknowledge_local_draft(const std::string& conversation_id, std::uint64_t revision);
    [[nodiscard]] bool link_local_draft_send(const PendingTextSend& intent, std::uint64_t expected_revision,
        const std::optional<backend::ConversationDraft>& submitted_input = {}, bool preserve_draft = false);
    [[nodiscard]] bool has_dirty_local_drafts() const;
    [[nodiscard]] std::uint64_t local_drafts_revision() const;
    void merge_cloud_drafts(const std::vector<backend::ConversationDraft>& drafts);
    void set_account_scope(std::string scope);
    [[nodiscard]] const std::string& account_scope() const noexcept { return account_data().account_scope; }
    void set_current_user(std::string user_id);
    [[nodiscard]] const std::string& current_user_id() const { return account_data().current_user_id; }
    void set_selected_conversation(std::string conversation_id);
    void set_selected_read_active(bool active);
    [[nodiscard]] bool selected_read_active() const noexcept { return selected_read_active_; }
    void ensure_local_conversation(std::string conversation_id,
                                   std::string title,
                                   std::vector<std::string> participants);

    void apply_sync(const backend::SyncResult& sync);
    bool apply_message_mentions(const backend::MessageMentionsResult& result);
    void apply_incremental_sync(const backend::SyncResult& sync);
    bool apply_unread_state(const backend::ConversationUnreadState& state);
    bool apply_preferences_state(const backend::ConversationPreferencesState& state);
    void apply_history_page(const backend::SyncResult& sync);
    void apply_poll_update(const backend::PollActionResult& update);
    void apply_checklist_update(const std::string& conversation_id, const backend::MessageResult& update);
    void apply_scheduled_snapshot(const backend::ScheduledMessagesResult& result);
    void apply_sent_message(const std::string& conversation_id,
                            const backend::MessageResult& message);
    [[nodiscard]] std::vector<backend::MessageMediaReadTarget> media_read_targets(
        const std::string& attachment_id) const;
    bool apply_media_read(const backend::MessageMediaReadResult& result);
    [[nodiscard]] std::string add_pending_message(const std::string& conversation_id,
                                                  const std::string& text,
                                                  long long created_at_ms = 0,
                                                  const std::string& reply_to_message_id = {},
                                                  const backend::TextFormatting& formatting = {});
    [[nodiscard]] std::string add_pending_text_send(const std::string& conversation_id, const std::string& text,
                                                   const backend::MessageSendOptions& options = {},
                                                   const backend::TextFormatting& formatting = {});
    [[nodiscard]] std::optional<PendingTextSend> pending_text_send(const std::string& conversation_id,
                                                                 const std::string& local_message_id) const;
    [[nodiscard]] std::optional<PendingTextSend> retry_pending_text_send(const std::string& conversation_id,
                                                                       const std::string& local_message_id);
    // Independent fanout is admitted before any RPC. Targets must already exist;
    // callers persist all originals, or roll back this batch before dispatch.
    [[nodiscard]] std::vector<PendingTextSend> add_pending_text_send_batch(
        const std::vector<std::string>& conversation_ids, const std::string& text,
        const backend::MessageSendOptions& options, const backend::TextFormatting& formatting = {});
    [[nodiscard]] bool rollback_pending_text_send_batch(const std::vector<PendingTextSend>& intents);
    [[nodiscard]] std::string add_pending_attachment_message(const std::string& conversation_id,
                                                             const std::string& caption,
                                                             const std::string& filename,
                                                             const std::string& mime_type,
                                                             long long size_bytes,
                                                             long long created_at_ms = 0,
                                                             std::optional<media::DocumentMedia> document_media = std::nullopt,
                                                             const backend::MessageSendOptions& options = {});
    [[nodiscard]] std::string add_pending_attachment_send(
        const std::string& conversation_id, const std::string& caption, const std::string& filename,
        const std::string& mime_type, long long size_bytes,
        const backend::MessageSendOptions& options = {}, const backend::TextFormatting& formatting = {},
        std::optional<media::DocumentMedia> document_media = std::nullopt);
    [[nodiscard]] std::optional<PendingAttachmentSend> pending_attachment_send(
        const std::string& conversation_id, const std::string& local_message_id) const;
    [[nodiscard]] bool link_attachment_comment(const PendingAttachmentSend& photo, const PendingTextSend& comment);
    [[nodiscard]] std::optional<PendingTextSend> pending_attachment_comment(const PendingAttachmentSend& photo) const;
    [[nodiscard]] bool attachment_comment_confirmed(const PendingAttachmentSend& photo) const;
    [[nodiscard]] std::vector<PendingAttachmentSend> unconfirmed_attachment_sends(const PendingTextSend& comment) const;
    [[nodiscard]] bool rollback_pending_attachment_sends(const std::vector<PendingAttachmentSend>& photos);
    [[nodiscard]] std::optional<PendingAttachmentSend> retry_pending_attachment_send(
        const std::string& conversation_id, const std::string& local_message_id);
    [[nodiscard]] std::optional<PendingPhotoAlbumSend> add_pending_photo_album_send(
        const std::string& conversation_id, const std::vector<backend::PhotoAlbumUploadPart>& photos,
        const backend::MessageSendOptions& options = {});
    [[nodiscard]] std::optional<PendingPhotoAlbumSend> add_pending_media_album_send(
        const std::string& conversation_id, const std::vector<backend::PhotoAlbumUploadPart>& parts,
        const backend::MessageSendOptions& options = {});
    [[nodiscard]] std::optional<PendingPhotoAlbumSend> pending_photo_album_send(
        const std::string& conversation_id, const std::string& local_message_id) const;
    [[nodiscard]] std::optional<PendingPhotoAlbumSend> retry_pending_photo_album_send(
        const std::string& conversation_id, const std::string& local_message_id);
    [[nodiscard]] bool fail_pending_photo_album_send(
        const PendingPhotoAlbumSend& intent, const std::string& error);
    [[nodiscard]] bool resolve_pending_photo_album_send(
        const PendingPhotoAlbumSend& intent, const backend::PhotoAlbumSendResult& result);
    [[nodiscard]] std::optional<PendingPhotoAlbumForward> add_pending_photo_album_forward(
        const std::string& source_conversation_id, const std::vector<std::string>& source_message_ids,
        const std::string& conversation_id, const backend::MessageForwardOptions& options = {});
    [[nodiscard]] std::optional<PendingMessageForward> add_pending_message_forward(
        const std::string& source_conversation_id, const std::string& source_message_id,
        const std::string& conversation_id, const backend::MessageForwardOptions& options = {},
        const std::optional<PendingTextSend>& comment = {});
    [[nodiscard]] std::optional<PendingMessageForward> add_pending_message_forward(
        const MessageForwardSourceSnapshot& source, const std::string& conversation_id,
        const backend::MessageForwardOptions& options = {}, const std::optional<PendingTextSend>& comment = {});
    [[nodiscard]] std::optional<PendingMessageForward> pending_message_forward(
        const std::string& conversation_id, const std::string& local_message_id) const;
    [[nodiscard]] std::optional<PendingMessageForward> retry_pending_message_forward(
        const std::string& conversation_id, const std::string& local_message_id);
    [[nodiscard]] bool rollback_pending_message_forward(const PendingMessageForward& intent);
    [[nodiscard]] bool fail_pending_message_forward(const PendingMessageForward& intent, const std::string& error);
    [[nodiscard]] bool resolve_pending_message_forward(
        const PendingMessageForward& intent, const backend::MessageResult& result);
    [[nodiscard]] bool message_forward_ready(const PendingMessageForward& intent) const;
    [[nodiscard]] std::optional<PendingTextSend> pending_message_forward_comment(
        const PendingMessageForward& intent) const;
    [[nodiscard]] std::optional<PendingPhotoAlbumForward> add_pending_photo_album_forward(
        const std::string& source_conversation_id, const std::vector<std::string>& source_message_ids,
        const std::string& conversation_id, const backend::MessageForwardOptions& options,
        const PendingTextSend& comment);
    [[nodiscard]] std::optional<PendingPhotoAlbumForward> add_pending_photo_album_forward(
        const PhotoAlbumForwardSourceSnapshot& source, const std::string& conversation_id,
        const backend::MessageForwardOptions& options = {}, const std::optional<PendingTextSend>& comment = {});
    [[nodiscard]] std::optional<PendingPhotoAlbumForward> add_pending_media_album_forward(
        const PhotoAlbumForwardSourceSnapshot& source, const std::string& conversation_id,
        const backend::MessageForwardOptions& options = {},
        const std::optional<PendingTextSend>& comment = {});
    [[nodiscard]] std::optional<PendingPhotoAlbumForward> pending_photo_album_forward(
        const std::string& conversation_id, const std::string& local_message_id) const;
    [[nodiscard]] std::optional<PendingPhotoAlbumForward> retry_pending_photo_album_forward(
        const std::string& conversation_id, const std::string& local_message_id);
    // Admission rollback keeps any pre-existing original comment operation.
    [[nodiscard]] bool rollback_pending_photo_album_forward(const PendingPhotoAlbumForward& intent);
    [[nodiscard]] bool fail_pending_photo_album_forward(
        const PendingPhotoAlbumForward& intent, const std::string& error);
    [[nodiscard]] bool resolve_pending_photo_album_forward(
        const PendingPhotoAlbumForward& intent, const backend::PhotoAlbumForwardResult& result);
    // Local ordering only; Python still authorizes both original operations.
    [[nodiscard]] bool photo_album_forward_ready(const PendingPhotoAlbumForward& intent) const;
    [[nodiscard]] std::optional<PendingTextSend> pending_photo_album_forward_comment(
        const PendingPhotoAlbumForward& intent) const;
    void resolve_pending_message(const std::string& conversation_id,
                                 const std::string& local_message_id,
                                 const backend::MessageResult& message);
    void fail_pending_message(const std::string& conversation_id,
                              const std::string& local_message_id,
                              const std::string& error);
    void apply_push(const std::string& type, const std::string& envelope_json);
    void apply_reaction_summary(const std::string& conversation_id,
                                const std::string& message_id,
                                const std::string& reaction_summary);
    void apply_pin_state(const std::string& conversation_id,
                         const std::string& message_id,
                         bool pinned);
    void apply_message_edited(const std::string& conversation_id,
                              const std::string& message_id,
                              const std::string& text,
                              const backend::TextFormatting& formatting = {});
    void apply_message_deleted(const std::string& conversation_id,
                               const std::string& message_id);
    void apply_conversation_flags(const std::string& conversation_id,
                                  bool pinned,
                                  bool archived,
                                  long long muted_until_ms);
    void mark_conversation_read(const std::string& conversation_id,
                                const std::string& message_id);

    [[nodiscard]] const std::string& selected_conversation_id() const noexcept;
    [[nodiscard]] const Conversation* selected_conversation() const;
    [[nodiscard]] std::vector<Conversation> conversations() const;
    // Borrowed UI-thread view; invalidated by store mutations. Avoids copying message histories for badge ticks.
    [[nodiscard]] const std::vector<Conversation>& conversation_view() const noexcept { return account_data().conversations; }
    [[nodiscard]] std::vector<Conversation> filtered_conversations(const std::string& query) const;
    [[nodiscard]] std::vector<MessageSearchResult> search_selected_messages(const std::string& query) const;
    // Canonical facts and the stable adapter vocabulary for known messages.
    [[nodiscard]] DeliverySnapshot delivery_state(const std::string& conversation_id,
                                                   const std::string& message_id) const;
    [[nodiscard]] std::string delivery_tick(const std::string& conversation_id,
                                            const std::string& message_id) const;
    [[nodiscard]] std::string last_message_id(const std::string& conversation_id) const;
    [[nodiscard]] std::string last_history_message_id(const std::string& conversation_id) const;
    [[nodiscard]] std::string history_next_before_message_id(const std::string& conversation_id) const;
    [[nodiscard]] bool history_has_more(const std::string& conversation_id) const;
    [[nodiscard]] std::string latest_attachment_id(const std::string& conversation_id) const;
    [[nodiscard]] std::string latest_attachment_filename(const std::string& conversation_id) const;
    [[nodiscard]] std::string attachment_filename(const std::string& conversation_id,
                                                  const std::string& attachment_id) const;
    [[nodiscard]] std::vector<backend::SyncCursor> sync_cursors() const;
    // Qt-free codec entry points; native frontends own filesystem policy.
    [[nodiscard]] bool save_to_stream(std::ostream&, std::string* error = nullptr) const;
    [[nodiscard]] bool load_from_stream(std::istream&, std::string* error = nullptr);
    [[nodiscard]] bool save_to_file(const std::string& path, std::string* error = nullptr) const;
    [[nodiscard]] bool load_from_file(const std::string& path, std::string* error = nullptr);

private:
    std::optional<PendingPhotoAlbumSend> add_pending_album_send(
        const std::string& conversation_id, const std::vector<backend::PhotoAlbumUploadPart>& parts,
        const backend::MessageSendOptions& options, bool media_album);
    std::optional<PendingMessageForward> add_pending_message_forward_impl(const Message& source,
        const std::string& conversation_id, const backend::MessageForwardOptions& options,
        const std::optional<PendingTextSend>& comment);
    bool publish_send_receipt(const std::string& conversation_id, const std::string& request_id,
        const std::vector<std::string>& message_ids, const std::vector<backend::MessageResult>& messages,
        const std::string& ordered_after_message_id = {});
    std::optional<PendingPhotoAlbumForward> add_pending_album_forward_source(
        const PhotoAlbumForwardSourceSnapshot& source, const std::string& conversation_id,
        const backend::MessageForwardOptions& options, const std::optional<PendingTextSend>& comment,
        bool media_album);
    std::optional<PendingPhotoAlbumForward> add_pending_photo_album_forward_impl(
        const std::string& source_conversation_id, const std::vector<std::string>& source_message_ids,
        const std::string& conversation_id, const backend::MessageForwardOptions& options,
        const PendingTextSend* comment, const std::vector<Message>* source_preview = nullptr,
        bool media_album = false);
    std::vector<PendingPhotoAlbumForward> unconfirmed_photo_album_forwards(
        const PendingTextSend& comment) const;
    std::vector<PendingMessageForward> unconfirmed_message_forwards(const PendingTextSend& comment) const;
    bool cancel_pending_message_forward(const PendingMessageForward& intent, bool remove_comment);
    void confirm_attachment_comments(const PendingTextSend& comment, const std::string& message_id);
    void confirm_photo_album_forward_comment(const PendingTextSend& comment, const std::string& message_id);
    bool cancel_photo_album_members(const std::string& conversation_id, const std::string& request_id,
        const std::vector<std::string>& local_message_ids);
    bool cancel_pending_photo_album_forward(const PendingPhotoAlbumForward& intent, bool remove_comment);
    [[nodiscard]] std::string new_send_request_id() const;
    bool mark_send_retry(const std::string& conversation_id, const std::string& local_message_id);
    [[nodiscard]] Conversation& ensure_conversation(const std::string& conversation_id);
    void upsert_message(Message message, bool count_unread);
    void apply_push_payload(const std::string& type, const std::string& envelope_json);
    backend::ConversationUnreadState capture_unread_state(const Conversation& conversation) const;
    backend::ConversationPreferencesState capture_preferences_state(const Conversation& conversation) const;
    bool merge_preference_state(Conversation& conversation, const backend::ConversationPreferencesState& state);
    void merge_preferences(Conversation& conversation, const backend::SyncedConversation& source, bool fresh);
    void apply_poll_snapshot(const std::string& conversation_id, const std::string& message_id,
                             backend::PollSnapshot poll);
    void apply_checklist_snapshot(const std::string& conversation_id, const std::string& message_id,
                                  backend::ChecklistSnapshot checklist);
    void preserve_message_deletion(Message& message);
    void apply_read_marker(const std::string& conversation_id,
                           const std::string& reader_user_id,
                           const std::string& last_read_message_id);

    struct AccountData {
        std::string account_scope;
        std::string current_user_id;
        int local_message_counter = 0;
        std::uint64_t local_draft_revision = 0;
        std::map<std::string, LocalDraftState> local_drafts;
        std::vector<Conversation> conversations;
        std::unordered_map<std::string, std::unordered_set<std::string>> deleted_message_ids;
    };
    AccountData& account_data() noexcept {
        return shared_data_ ? *shared_data_ : owned_data_;
    }
    const AccountData& account_data() const noexcept {
        return shared_data_ ? *shared_data_ : owned_data_;
    }

    AccountData owned_data_;
    std::shared_ptr<AccountData> shared_data_;
    std::string selected_conversation_id_;
    bool selected_read_active_ {true};
};

}  // namespace telegram_like::client::chat
