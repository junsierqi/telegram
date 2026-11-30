#pragma once

#include "backend/chat_backend.h"
#include "app_desktop/desktop_rich_text.h"
#include "app_desktop/desktop_story_media.h"
#include <QImage>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace telegram_like::client::app_desktop {

// Isolated Business link catalog. URLs are supplied by this provider, never
// inferred Telegram registrations. account_scope is a provider-instance nonce.
struct PreviewBusinessChatLink {
    std::string id,url;
    QString title;
    NativeRichTextState message;
    int clicks=0;
    bool operator==(const PreviewBusinessChatLink&)const=default;
};
struct PreviewBusinessChatLinksSnapshot {
    std::string actor,account_scope;
    unsigned long long revision=1;
    bool premium=true,can_edit=true,can_delete=true;
    int limit=100,message_limit=4096; // 4096 is fixture policy, not a wire limit.
    QStringList personal_links;
    std::vector<PreviewBusinessChatLink> links;
};
enum class PreviewBusinessChatLinkOperation {Create,Update,Delete};
struct PreviewBusinessChatLinkMutation {
    PreviewBusinessChatLinkOperation operation=PreviewBusinessChatLinkOperation::Create;
    std::string id;
    QString title;
    NativeRichTextState message;
};
struct PreviewBusinessChatLinkResult {
    backend::AckResult ack;
    std::optional<PreviewBusinessChatLinksSnapshot> snapshot;
    std::string changed_id;
};
[[nodiscard]] std::optional<PreviewBusinessChatLinksSnapshot> preview_business_chat_links(const backend::ChatBackend&,const std::string& actor);
[[nodiscard]] PreviewBusinessChatLinkResult preview_mutate_business_chat_link(backend::ChatBackend&,const PreviewBusinessChatLinksSnapshot& expected,PreviewBusinessChatLinkMutation);
[[nodiscard]] bool preview_configure_business_chat_links(backend::ChatBackend&,bool available,std::optional<bool> premium={},int limit=-1);
[[nodiscard]] bool preview_plan_business_chat_link_error(backend::ChatBackend&,std::string error);
[[nodiscard]] bool preview_seed_business_chat_links(backend::ChatBackend&,const std::string& actor,std::vector<PreviewBusinessChatLink> links);

// UI-local template service for the isolated preview provider. These snapshots
// are not Python wire contracts or ordinary conversation messages.
struct PreviewBusinessTemplateMessage {
    std::string id;
    NativeRichTextState body;
    bool operator==(const PreviewBusinessTemplateMessage&)const=default;
};
struct PreviewBusinessTemplateSnapshot {
    std::string actor,account_scope,id;
    QString name;
    std::vector<PreviewBusinessTemplateMessage> messages;
    unsigned long long revision=0;
    int message_limit=20,max_text_length=8192;
    bool premium=true;
};
enum class PreviewBusinessTemplateOperation {Append,Edit,DeleteMessage,Rename,DeleteShortcut,DeleteMessages};
struct PreviewBusinessTemplateMutation {
    PreviewBusinessTemplateOperation operation=PreviewBusinessTemplateOperation::Append;
    std::string message_id;
    NativeRichTextState body;
    QString name;
    std::vector<std::string> message_ids;
};
struct PreviewBusinessTemplateResult {
    backend::AckResult ack;
    std::optional<PreviewBusinessTemplateSnapshot> snapshot;
    std::string deleted_id;
};
[[nodiscard]] PreviewBusinessTemplateResult preview_open_business_template(backend::ChatBackend&,const std::string& actor,const std::string& scope,const std::string& id,const QString& name);
[[nodiscard]] std::optional<std::vector<PreviewBusinessTemplateSnapshot>> preview_business_templates(backend::ChatBackend&,const std::string& actor,const std::string& scope);
[[nodiscard]] bool preview_business_templates_available(const backend::ChatBackend&);
[[nodiscard]] PreviewBusinessTemplateResult preview_mutate_business_template(backend::ChatBackend&,const std::string& actor,const std::string& scope,const std::string& id,unsigned long long revision,PreviewBusinessTemplateMutation);
[[nodiscard]] bool preview_seed_business_template(backend::ChatBackend&,const std::string& actor,PreviewBusinessTemplateSnapshot);
// Fixture controls never dispatch to a production provider. nullopt entitlement
// follows the preview account's current Premium feature.
[[nodiscard]] bool preview_configure_business_templates(backend::ChatBackend&,bool available,std::optional<bool> premium=std::nullopt);
[[nodiscard]] bool preview_fail_next_business_template(backend::ChatBackend&,const std::string& actor,const std::string& scope,const std::string& error);

struct PreviewReportAttempt { std::string conversation_id,reason,comment; bool accepted=false; };
// UI-local, isolated-provider snapshots. Order is the adapter's display order,
// matching UserPhotosReversedViewer, never an ordering inferred from photo IDs.
struct PreviewOwnPhoto {
    std::string id;
    QImage image,thumbnail;
    long long uploaded_at_ms=0;
    int delay_ms=0;
    std::string error;
};
struct PreviewOwnPhotosMetadata {
    std::string account_scope,current_id;
    std::vector<PreviewOwnPhoto> photos;
    std::optional<int> full_count=0,skipped_before=0;
    bool can_delete=false,can_set_main=false;
    unsigned long long revision=1;
};
enum class PreviewOwnPhotoOperation {Delete,SetMain};
struct PreviewOwnPhotoAttempt {std::string id;PreviewOwnPhotoOperation operation=PreviewOwnPhotoOperation::Delete;bool accepted=false;};
[[nodiscard]] std::optional<PreviewOwnPhotosMetadata> preview_own_photos_metadata(const backend::ChatBackend&,const std::string& actor,const std::string& scope);
[[nodiscard]] bool preview_seed_own_photos(backend::ChatBackend&,const std::string& actor,PreviewOwnPhotosMetadata);
[[nodiscard]] backend::AckResult preview_change_own_photo(backend::ChatBackend&,const std::string& actor,const std::string& scope,const std::string& photo,unsigned long long revision,PreviewOwnPhotoOperation);
[[nodiscard]] std::vector<PreviewOwnPhotoAttempt> preview_own_photo_attempts(const backend::ChatBackend&);
// UI-local photo thumbnail states, independent of publishing counters. Playback,
// video stories, albums and archives have separate frontend/data contracts.
enum class PreviewOwnStoriesEmptyState {Loading,KnownEmpty,KnownPhotos};
enum class PreviewStoryMediaState {ThumbnailOnly,Loading,Stopped};
struct PreviewStoryViewPeer {
    std::string id,name;
    QImage avatar,photo;
    bool operator==(const PreviewStoryViewPeer&)const=default;
};
enum class PreviewStoryViewKind {Viewed,Forwarded,Reposted};
struct PreviewStoryViewEntry {
    PreviewStoryViewPeer peer;
    long long date_ms=0;
    PreviewStoryViewKind kind=PreviewStoryViewKind::Viewed;
    std::string reaction,status;
    std::string id;
    bool operator==(const PreviewStoryViewEntry&)const=default;
};
struct PreviewStoryViewsSnapshot {
    std::vector<PreviewStoryViewPeer> recent;
    std::vector<PreviewStoryViewEntry> entries;
    int total=0,reactions=0;
    unsigned long long revision=1;
    bool operator==(const PreviewStoryViewsSnapshot&)const=default;
};
struct PreviewOwnStoryPhoto {
    std::string id;
    QImage thumbnail,image;
    long long posted_at_ms=0;
    std::optional<int> views;
    bool in_profile=true;
    PreviewStoryMediaState media_state=PreviewStoryMediaState::ThumbnailOnly;
    std::optional<double> download_progress;
    NativeRichTextState caption;
    std::optional<PreviewStoryViewsSnapshot> viewers;
    bool in_archive=false; // Independent from whether it is posted to the profile.
    bool pinned=false;
    bool can_share=false;
    QString share_link; // Authoritative direct link; empty means copying is unavailable.
    int source_story_id=0; // Optional source ordering identity, never parsed from our opaque id.
    std::optional<qint64> video_duration_seconds; // Authoritative video metadata; absent for photos.
    bool video_can_be_played=false; // Explicitly loaded/streamable; duration alone grants no availability.
    std::optional<NativeStoryVideo> video; // Explicit video metadata; cached bytes have immutable shared identity.
};
// Chronological current-source IDs, independent of profile/archive membership.
// An empty first_unread_id means all read. Missing photo records remain unresolved.
struct PreviewOwnStoriesCurrent {
    std::vector<std::string> ids;
    std::string first_unread_id;
};
struct PreviewStoryAlbum {
    int id=0;
    QString title;
    std::vector<std::string> ids;
    std::optional<int> count;
};
struct PreviewStoryAlbums {
    std::vector<PreviewStoryAlbum> entries;
    bool can_manage=false;
    std::optional<int> create_limit;
};
struct PreviewStoryGridPolicy {
    bool can_select=true;
    int pin_limit=3;
    std::vector<std::string> pinned_ids;
};
struct PreviewOwnStoriesEmptyMetadata {
    PreviewOwnStoriesEmptyState state=PreviewOwnStoriesEmptyState::KnownEmpty;
    int delay_ms=0;
    std::string account_scope;
    std::vector<PreviewOwnStoryPhoto> photos;
    bool can_manage_profile=false,can_delete=false,can_download=false;
    unsigned long long revision=1;
    unsigned long long media_revision=1;
    unsigned long long views_revision=1;
    std::optional<int> archive_count; // Unknown until the archive adapter supplies a count.
    std::optional<PreviewOwnStoriesCurrent> current;
    std::optional<PreviewStoryAlbums> albums;
    std::optional<PreviewStoryGridPolicy> grid;
};

enum class PreviewStoryGridOperation {PostProfile,Archive,Delete,Pin,Unpin};
struct PreviewStoryGridMutation {PreviewStoryGridOperation operation=PreviewStoryGridOperation::PostProfile;std::vector<std::string> ids;};
struct PreviewStoryGridAttempt {PreviewStoryGridMutation mutation;bool accepted=false;};
[[nodiscard]] std::vector<std::string> preview_own_profile_story_order(const PreviewOwnStoriesEmptyMetadata&);
[[nodiscard]] backend::AckResult preview_mutate_story_grid(backend::ChatBackend&,const std::string& actor,const std::string& scope,unsigned long long revision,PreviewStoryGridMutation);
[[nodiscard]] bool preview_plan_story_grid_error(backend::ChatBackend&,std::string error);
[[nodiscard]] std::vector<PreviewStoryGridAttempt> preview_story_grid_attempts(const backend::ChatBackend&);

// Story forwarding has its own media permissions; QR-photo powers do not imply these.
struct PreviewStoryShareCapabilities {
    bool can_send_photos=false,can_send_videos=false,can_send_text=false,can_schedule_until_online=false;
    int message_price=0;
};
struct PreviewStoryShareOptions {bool silent=false,when_online=false;long long scheduled_at_ms=0;};
struct PreviewStoryShareAttempt {std::string id,recipient;QString comment;PreviewStoryShareOptions options;bool accepted=false;};
[[nodiscard]] std::optional<PreviewStoryShareCapabilities> preview_story_share_capabilities(const backend::ChatBackend&,const std::string& recipient);
[[nodiscard]] bool preview_seed_story_share_capabilities(backend::ChatBackend&,const std::string& actor,const std::string& recipient,PreviewStoryShareCapabilities);
[[nodiscard]] bool preview_plan_story_share_error(backend::ChatBackend&,const std::string& recipient,std::string error);
[[nodiscard]] backend::AckResult preview_share_story(backend::ChatBackend&,const std::string& actor,const std::string& scope,unsigned long long revision,const std::string& id,const std::string& recipient,QString comment,PreviewStoryShareOptions={});
[[nodiscard]] std::vector<PreviewStoryShareAttempt> preview_story_share_attempts(const backend::ChatBackend&);
enum class PreviewStoryAlbumOperation {Create,Rename,Delete,SetStories,Reorder};
struct PreviewStoryAlbumMutation {
    PreviewStoryAlbumOperation operation=PreviewStoryAlbumOperation::Create;
    int id=0;
    QString title;
    std::vector<std::string> ids;
    std::vector<int> order;
};
struct PreviewStoryAlbumResult : backend::AckResult {int album_id=0;};
struct PreviewStoryAlbumAttempt {PreviewStoryAlbumMutation mutation;bool accepted=false;};
[[nodiscard]] PreviewStoryAlbumResult preview_mutate_story_album(backend::ChatBackend&,const std::string& actor,const std::string& scope,unsigned long long revision,PreviewStoryAlbumMutation);
[[nodiscard]] bool preview_plan_story_album_error(backend::ChatBackend&,std::string error);
[[nodiscard]] std::vector<PreviewStoryAlbumAttempt> preview_story_album_attempts(const backend::ChatBackend&);
enum class PreviewOwnStoryOperation {Archive,PostProfile,Delete};
struct PreviewOwnStoryAttempt {std::string id;PreviewOwnStoryOperation operation=PreviewOwnStoryOperation::Archive;bool accepted=false;};
[[nodiscard]] std::optional<PreviewOwnStoriesEmptyMetadata> preview_own_stories_empty_metadata(const backend::ChatBackend&,const std::string& actor,const std::string& scope={});
[[nodiscard]] bool preview_seed_own_stories_empty(backend::ChatBackend&,const std::string& actor,PreviewOwnStoriesEmptyMetadata);
// Download snapshots do not change the content/action revision or capabilities.
[[nodiscard]] backend::AckResult preview_update_own_story_media(backend::ChatBackend&,const std::string& actor,const std::string& scope,const std::string& id,unsigned long long content_revision,QImage image,PreviewStoryMediaState,std::optional<double> progress={});
// UI-local viewer-list updates do not change content/media revisions or powers.
[[nodiscard]] backend::AckResult preview_update_own_story_views(backend::ChatBackend&,const std::string& actor,const std::string& scope,const std::string& id,unsigned long long content_revision,unsigned long long views_revision,int views,PreviewStoryViewsSnapshot);
[[nodiscard]] bool preview_story_viewer_known(const backend::ChatBackend&,const std::string& actor,const std::string& scope,const std::string& peer);
[[nodiscard]] backend::AckResult preview_change_own_story(backend::ChatBackend&,const std::string& actor,const std::string& scope,const std::string& id,unsigned long long revision,PreviewOwnStoryOperation);
[[nodiscard]] std::vector<PreviewOwnStoryAttempt> preview_own_story_attempts(const backend::ChatBackend&);
enum class PreviewQrPrivacy {Nobody,Contacts,Everyone};
enum class PreviewQrTokenKind {Contact,Temporary,Permanent,ResetTemporary,ResetPermanent};
struct PreviewOwnQrMetadata {
    std::string phone,phone_label;
    std::optional<PreviewQrPrivacy> phone_privacy,added_by_phone_privacy;
    int message_price=0,token_lifetime_seconds=60;
    bool contact_tokens_available=false,free_codes_available=false,permanent_codes_available=false;
};
struct PreviewQrTokenResult : backend::AckResult {std::string link;long long expires=0;int delay_ms=0;};
struct PreviewQrRequestAttempt {std::string actor;PreviewQrTokenKind kind=PreviewQrTokenKind::Contact;bool accepted=false;};
enum class PreviewQrPeerKind {Self,OtherUser,Group,Channel};
enum class PreviewQrThemeKind {Default,Backdrop,Gift};
struct PreviewQrThemeKey {
    PreviewQrThemeKind kind=PreviewQrThemeKind::Default;
    int backdrop_id=0;
    unsigned long long gift_id=0;
    std::vector<std::string> emoji;
    bool operator==(const PreviewQrThemeKey&)const=default;
};
struct PreviewQrBackdrop {int id=0;std::string edge,center;};
struct PreviewQrCollectible {
    unsigned long long id=0;
    std::string edge,center,pattern_color,model_attachment,pattern_attachment;
};
struct PreviewQrAppearanceMetadata {
    PreviewQrPeerKind peer_kind=PreviewQrPeerKind::OtherUser;
    bool public_username=false,can_edit_emoji=false;
    bool with_emoji=false,browse_gifts=false;
    bool backdrops_loaded=false,gifts_loaded=false,gifts_complete=false;
    std::string backdrops_error,gifts_error;
    std::vector<PreviewQrBackdrop> backdrops;
    std::vector<PreviewQrCollectible> gifts;
    PreviewQrThemeKey served;
    bool served_kept=false;
};
struct PreviewQrAppearanceResult : backend::AckResult {int delay_ms=0;};
struct PreviewQrAppearanceAttempt {
    std::string actor,target;
    PreviewQrThemeKey key;
    bool accepted=false;
};
[[nodiscard]] bool preview_can_save_qr_appearance(const PreviewQrAppearanceMetadata&);
[[nodiscard]] std::optional<PreviewQrAppearanceMetadata> preview_qr_appearance_metadata(const backend::ChatBackend&,const std::string& actor,const std::string& target);
[[nodiscard]] bool preview_seed_qr_appearance(backend::ChatBackend&,const std::string& actor,const std::string& target,PreviewQrAppearanceMetadata);
[[nodiscard]] bool preview_plan_qr_appearance_save(backend::ChatBackend&,std::string error={},std::string message={},int delay_ms=0);
[[nodiscard]] PreviewQrAppearanceResult preview_save_qr_appearance(backend::ChatBackend&,const std::string& actor,const std::string& target,const PreviewQrThemeKey&);
[[nodiscard]] std::vector<PreviewQrAppearanceAttempt> preview_qr_appearance_attempts(const backend::ChatBackend&);
// Explicit image-share metadata for the isolated provider. Unknown production
// permissions never become an inferred photo-send permission.
struct PreviewQrShareCapabilities {
    bool can_send_photos=true,can_send_text=true;
    bool can_schedule_until_online=false;
    int message_price=0;
    bool operator==(const PreviewQrShareCapabilities&)const=default;
};
struct PreviewQrShareOptions {
    bool silent=false,when_online=false;
    long long scheduled_at_ms=0;
    bool operator==(const PreviewQrShareOptions&)const=default;
};
struct PreviewQrImageShareResult : backend::AckResult {
    std::string comment_message_id,image_message_id;
};
inline constexpr long long kPreviewQrUntilOnlineMs=0x7FFFFFFELL*1000;
[[nodiscard]] std::optional<PreviewQrShareCapabilities> preview_qr_share_capabilities(const backend::ChatBackend&,const std::string& recipient);
[[nodiscard]] bool preview_seed_qr_share_capabilities(backend::ChatBackend&,const std::string& actor,const std::string& recipient,PreviewQrShareCapabilities);
[[nodiscard]] bool preview_plan_qr_image_share(backend::ChatBackend&,const std::string& recipient,std::string error,std::string message);
[[nodiscard]] PreviewQrImageShareResult preview_send_qr_image(backend::ChatBackend&,const std::string& actor,const std::string& recipient,const std::string& caption,const std::string& comment,const std::string& png,PreviewQrShareOptions={});
// Isolated frontend capability fixtures. Normal providers have no authoritative
// QR privacy/token mapping yet and return unavailable, never an invented token.
[[nodiscard]] std::optional<PreviewOwnQrMetadata> preview_own_qr_metadata(const backend::ChatBackend&,const std::string& actor);
[[nodiscard]] bool preview_seed_own_qr(backend::ChatBackend&,const std::string& actor,PreviewOwnQrMetadata);
[[nodiscard]] bool preview_plan_qr_request(backend::ChatBackend&,std::string error={},std::string message={},int delay_ms=0);
[[nodiscard]] PreviewQrTokenResult preview_request_qr_token(backend::ChatBackend&,const std::string& actor,PreviewQrTokenKind);
[[nodiscard]] std::vector<PreviewQrRequestAttempt> preview_qr_request_attempts(const backend::ChatBackend&);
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
    // Source FilesSendRestrictions: any photo/video/music/file/sticker/GIF.
    // Absent for production providers until their permission adapter is mapped.
    std::optional<bool> can_send_files;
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

enum class PreviewUnarchivePolicy { AnyUnmuted, NotInFoldersUnmuted, None };
struct PreviewArchiveSettings {
    std::string actor, account_scope;
    unsigned long long revision=0;
    PreviewUnarchivePolicy policy=PreviewUnarchivePolicy::AnyUnmuted;
    bool show_archive_and_mute=true, archive_and_mute=false;
    bool operator==(const PreviewArchiveSettings&)const=default;
};
[[nodiscard]] std::optional<PreviewArchiveSettings> preview_archive_settings(const backend::ChatBackend&,const std::string& actor);
[[nodiscard]] backend::AckResult preview_update_archive_settings(backend::ChatBackend&,const PreviewArchiveSettings& expected,PreviewUnarchivePolicy,bool archive_and_mute);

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
