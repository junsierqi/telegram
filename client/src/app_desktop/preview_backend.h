#pragma once

#include "backend/chat_backend.h"
#include "emoji/keyword_index.h"
#include "app_desktop/desktop_rich_text.h"
#include "app_desktop/desktop_story_media.h"
#include <QImage>
#include <QStringList>
#include <QDateTime>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace telegram_like::client::app_desktop {

// Deterministic isolated fetch timing fixture; no formal provider or transport API.
[[nodiscard]] bool preview_set_attachment_fetch_hook(backend::ChatBackend&,std::function<void(const std::string&)>);

// Explicit owned read fixtures only; formal providers cannot accept these helpers.
[[nodiscard]] bool preview_seed_read_fixture(
    backend::ChatBackend&, const std::string& actor, const backend::SyncResult& snapshot);
[[nodiscard]] std::optional<backend::SyncedConversation> preview_deliver_read_fixture(
    backend::ChatBackend&, const std::string& actor, const std::string& conversation_id,
    backend::SyncedMessage message);
[[nodiscard]] bool preview_set_read_reply_hook(backend::ChatBackend&, std::function<void()> hook);
[[nodiscard]] bool preview_plan_read_error(backend::ChatBackend&, std::string error);

// Explicit isolated account inactivity availability; never touches a real account.
[[nodiscard]] bool preview_set_account_inactivity_available(backend::ChatBackend&,bool);

// Explicit isolated capability fixture; never enables formal providers.
[[nodiscard]] bool preview_set_attachment_send_options(backend::ChatBackend&,bool enabled);

// Explicit isolated fixture; referenced attachments must already exist.
[[nodiscard]] bool preview_seed_sticker_catalog(backend::ChatBackend&,const std::string& actor,std::vector<media::StickerGroup>,bool ready=true);
[[nodiscard]] bool preview_seed_gif_catalog(backend::ChatBackend&,const std::string& actor,std::vector<media::GifItem>,bool ready=true);

// Desktop fixture envelope around the reusable frontend index, not a wire DTO.
enum class PreviewEmojiKeywordState {Ready,Loading,Unavailable};
struct PreviewEmojiKeywords {
    std::string actor,account_scope;
    unsigned long long revision=1;
    PreviewEmojiKeywordState state=PreviewEmojiKeywordState::Unavailable;
    QString error;
    std::shared_ptr<const emoji::KeywordIndex> index;
};
[[nodiscard]] std::optional<PreviewEmojiKeywords> preview_emoji_keywords(const backend::ChatBackend&,const std::string& actor);
[[nodiscard]] bool preview_seed_emoji_keywords(backend::ChatBackend&,const std::string& actor,const QVector<emoji::KeywordPackUpdate>&,PreviewEmojiKeywordState=PreviewEmojiKeywordState::Ready,QString error={});
[[nodiscard]] bool preview_apply_emoji_keyword_pack(backend::ChatBackend&,const PreviewEmojiKeywords&,const emoji::KeywordPackUpdate&);
[[nodiscard]] bool preview_set_emoji_keyword_state(backend::ChatBackend&,const PreviewEmojiKeywords&,PreviewEmojiKeywordState,QString error={});

// Isolated UI fixture contract, not a Python or Telegram wire format. The real
// provider must supply policy/capabilities and enforce them on incoming chats.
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

// Status catalog identifiers below are opaque synthetic fixture IDs, never
// Telegram document IDs. Production adapters must provide their own contract.
struct PreviewEmojiStatusEntry {
    std::string id;
    QString glyph,label;
};
struct PreviewEmojiStatusSnapshot {
    std::string actor,account_scope,selected_id;
    unsigned long long revision=1;
    long long now_seconds=0,until_seconds=0;
    bool premium=true;
    std::vector<PreviewEmojiStatusEntry> entries;
};
[[nodiscard]] std::optional<PreviewEmojiStatusSnapshot> preview_emoji_status(backend::ChatBackend&,const std::string& actor);
[[nodiscard]] backend::AckResult preview_update_emoji_status(backend::ChatBackend&,const PreviewEmojiStatusSnapshot& expected,const std::string& id,long long until_seconds);
[[nodiscard]] bool preview_configure_emoji_status(backend::ChatBackend&,bool available,std::optional<bool> premium={},std::optional<long long> now_seconds={});
[[nodiscard]] bool preview_plan_emoji_status_error(backend::ChatBackend&,std::string message);

enum class PreviewStarsDataState {Ready,Loading,Unavailable};

// Affiliate fixtures are desktop-local; authoritative shared contracts come later.
enum class PreviewStarsAffiliateSort {Profitability,Revenue,Date};
enum class PreviewStarsAffiliateList {Suggested,Joined};
enum class PreviewStarsAffiliateRecipientKind {Self,Bot,Broadcast,Other};
struct PreviewStarsAffiliateRecipient {
    std::string id;QString name;
    PreviewStarsAffiliateRecipientKind kind=PreviewStarsAffiliateRecipientKind::Other;
    bool can_edit=false,can_post=false;
    bool operator==(const PreviewStarsAffiliateRecipient&)const=default;
};
struct PreviewStarsAffiliateProgram {
    std::string id,bot_id,conversation_id;
    QString name,description,revenue_text;
    int commission=0,duration_months=0,profitability_rank=0,revenue_rank=0,date_rank=0;
    bool is_bot=true,can_join=true,unresolved=false;
    bool operator==(const PreviewStarsAffiliateProgram&)const=default;
};
struct PreviewStarsAffiliateConnection {
    std::string id,program_id,recipient_id;QString link;
    int users=0;bool revoked=false;QDateTime date;
    bool operator==(const PreviewStarsAffiliateConnection&)const=default;
};
struct PreviewStarsAffiliateJoinTarget {std::string program_id,recipient_id;QString link;};
struct PreviewStarsAffiliateSeed {
    PreviewStarsDataState state=PreviewStarsDataState::Unavailable,recipient_state=PreviewStarsDataState::Unavailable;
    bool capability_known=false,allowed=false;
    QString error,recipient_error;
    std::vector<PreviewStarsAffiliateProgram> programs;
    std::vector<PreviewStarsAffiliateRecipient> recipients;
    std::vector<PreviewStarsAffiliateConnection> connections;
    std::vector<PreviewStarsAffiliateJoinTarget> join_targets;
};
struct PreviewStarsAffiliateContext {
    std::string actor,account_scope;unsigned long long revision=1;
    PreviewStarsDataState state=PreviewStarsDataState::Unavailable,recipient_state=PreviewStarsDataState::Unavailable;
    bool capability_known=false,allowed=false;
    QString error,recipient_error;
    std::vector<PreviewStarsAffiliateRecipient> recipients;
};
struct PreviewStarsAffiliatePage {
    PreviewStarsAffiliateContext context;
    PreviewStarsAffiliateList kind=PreviewStarsAffiliateList::Suggested;
    PreviewStarsAffiliateSort sort=PreviewStarsAffiliateSort::Profitability;
    std::string next_cursor;bool all_loaded=false;
    QString error_code;
    std::vector<PreviewStarsAffiliateProgram> programs;
    std::vector<PreviewStarsAffiliateConnection> connections;
};
struct PreviewStarsAffiliateDetail {
    PreviewStarsAffiliateContext context;std::string recipient_id;
    std::optional<PreviewStarsAffiliateProgram> program;
    std::optional<PreviewStarsAffiliateConnection> connection;
};
struct PreviewStarsAffiliateResult {
    backend::AckResult ack;
    std::optional<PreviewStarsAffiliateContext> context;
    std::optional<PreviewStarsAffiliateConnection> connection;
};
[[nodiscard]] bool preview_stars_affiliate_recipient_eligible(const PreviewStarsAffiliateRecipient&,const std::string& actor);
[[nodiscard]] std::optional<PreviewStarsAffiliateContext> preview_stars_affiliate_context(const backend::ChatBackend&,const std::string& actor);
[[nodiscard]] std::optional<PreviewStarsAffiliatePage> preview_stars_affiliate_page(backend::ChatBackend&,const std::string& actor,PreviewStarsAffiliateList,PreviewStarsAffiliateSort,const std::string& cursor={});
[[nodiscard]] std::optional<PreviewStarsAffiliateDetail> preview_stars_affiliate_detail(const backend::ChatBackend&,const std::string& actor,const std::string& program_id,const std::string& recipient_id);
[[nodiscard]] PreviewStarsAffiliateResult preview_join_stars_affiliate(backend::ChatBackend&,const PreviewStarsAffiliateContext&,const std::string& program_id,const std::string& recipient_id);
[[nodiscard]] PreviewStarsAffiliateResult preview_revoke_stars_affiliate(backend::ChatBackend&,const PreviewStarsAffiliateContext&,const std::string& connection_id);
[[nodiscard]] bool preview_seed_stars_affiliate(backend::ChatBackend&,const std::string& actor,PreviewStarsAffiliateSeed);
[[nodiscard]] bool preview_plan_stars_affiliate_error(backend::ChatBackend&,std::string error,bool read=false);

// Earnings preview data is not a shared payment or service wire contract.
struct PreviewStarsRevenueAmount {long long whole=0;int nano=0;bool operator==(const PreviewStarsRevenueAmount&)const=default;};
struct PreviewStarsRevenueSeries {
    std::string id;QString name,color;std::vector<long long> values;bool hidden=false;
    bool operator==(const PreviewStarsRevenueSeries&)const=default;
};
struct PreviewStarsRevenueSnapshot {
    std::string actor,account_scope;
    unsigned long long revision=1;
    PreviewStarsDataState state=PreviewStarsDataState::Unavailable;
    bool capability_known=false,statistics_enabled=false,withdrawal_enabled=false;
    PreviewStarsRevenueAmount available,current,total;
    QString available_usd,current_usd,total_usd,error,buy_ads_url,learn_url;
    long long now_seconds=0,withdrawal_min=1000,withdrawal_max=1000000000;
    QDateTime next_withdrawal_at;
    std::vector<long long> chart_dates;
    std::vector<PreviewStarsRevenueSeries> chart_series;
};
struct PreviewStarsWithdrawalCheck {
    // ok means input/preflight valid only. No signed URL, transfer or debit.
    backend::AckResult ack;
    std::optional<PreviewStarsRevenueSnapshot> snapshot;
};
[[nodiscard]] std::optional<PreviewStarsRevenueSnapshot> preview_stars_revenue(const backend::ChatBackend&,const std::string& actor);
[[nodiscard]] PreviewStarsWithdrawalCheck preview_check_stars_withdrawal(backend::ChatBackend&,const PreviewStarsRevenueSnapshot&,long long amount);
[[nodiscard]] bool preview_seed_stars_revenue(backend::ChatBackend&,const std::string& actor,PreviewStarsRevenueSnapshot);
[[nodiscard]] bool preview_plan_stars_withdrawal_error(backend::ChatBackend&,std::string error);

// Subscription fixtures remain desktop-local, not a shared service wire schema.
struct PreviewStarsSubscription {
    std::string id,peer_id,invite_hash,slug;
    QString title,peer_name;
    long long credits=0;
    int period=0;
    QDateTime until;
    bool cancelled=false,cancelled_by_bot=false,expired=false,is_bot=false,can_refulfill=false;
    bool operator==(const PreviewStarsSubscription&)const=default;
};
struct PreviewStarsSubscriptionsSnapshot {
    std::string actor,account_scope,next_cursor;
    unsigned long long revision=1;
    long long now_seconds=0;
    PreviewStarsDataState state=PreviewStarsDataState::Unavailable;
    bool can_edit=false,all_loaded=false;
    QString error,error_code;
    std::vector<PreviewStarsSubscription> entries;
};
struct PreviewStarsSubscriptionResult {
    backend::AckResult ack;
    std::optional<PreviewStarsSubscriptionsSnapshot> snapshot;
};
[[nodiscard]] std::optional<PreviewStarsSubscriptionsSnapshot> preview_stars_subscriptions(backend::ChatBackend&,const std::string& actor,const std::string& cursor={});
[[nodiscard]] std::optional<PreviewStarsSubscriptionsSnapshot> preview_stars_subscription(backend::ChatBackend&,const std::string& actor,const std::string& id);
[[nodiscard]] PreviewStarsSubscriptionResult preview_edit_stars_subscription(backend::ChatBackend&,const PreviewStarsSubscriptionsSnapshot&,const std::string& id,bool cancelled);
[[nodiscard]] bool preview_seed_stars_subscriptions(backend::ChatBackend&,const std::string& actor,PreviewStarsDataState,std::vector<PreviewStarsSubscription>,long long now_seconds,bool can_edit=true,QString error={});
[[nodiscard]] bool preview_plan_stars_subscription_error(backend::ChatBackend&,std::string error,bool read=false);

// Read-only ledger fixtures, separate from quote intents and account balance.
// Canonical floor amount: whole + nano/1e9, with 0 <= nano < 1e9.
enum class PreviewStarsHistoryFilter {All,Incoming,Outgoing};
enum class PreviewStarsHistoryStatus {Complete,Pending,Failed,Refunded};
enum class PreviewStarsHistoryKind {TopUp,Gift,Purchase,Refund,Other};
enum class PreviewStarsHistoryOrigin {Peer,AppStore,PlayMarket,Fragment,PremiumBot,Ads,API,Other};
struct PreviewStarsHistoryEntry {
    std::string id,peer_id;
    QString transaction_id,title,description,peer_name;
    long long whole=0;
    int nano=0;
    bool incoming=true,can_copy_id=true;
    PreviewStarsHistoryStatus status=PreviewStarsHistoryStatus::Complete;
    PreviewStarsHistoryKind kind=PreviewStarsHistoryKind::Other;
    PreviewStarsHistoryOrigin origin=PreviewStarsHistoryOrigin::Other;
    QDateTime date,success_date;
    QString success_url;
    bool operator==(const PreviewStarsHistoryEntry&)const=default;
};
struct PreviewStarsHistoryPage {
    std::string actor,account_scope,next_cursor;
    unsigned long long revision=1;
    PreviewStarsHistoryFilter filter=PreviewStarsHistoryFilter::All;
    PreviewStarsDataState state=PreviewStarsDataState::Unavailable;
    bool has_incoming=false,has_outgoing=false,all_loaded=false;
    QString error,error_code;
    std::vector<PreviewStarsHistoryEntry> entries;
};
struct PreviewStarsReceiptSnapshot {
    std::string actor,account_scope,id;
    unsigned long long revision=1;
    PreviewStarsDataState state=PreviewStarsDataState::Unavailable;
    QString error;
    std::optional<PreviewStarsHistoryEntry> entry;
};
[[nodiscard]] std::optional<PreviewStarsHistoryPage> preview_stars_history(backend::ChatBackend&,const std::string& actor,PreviewStarsHistoryFilter,const std::string& cursor={});
[[nodiscard]] std::optional<PreviewStarsReceiptSnapshot> preview_stars_receipt(const backend::ChatBackend&,const std::string& actor,const std::string& id);
[[nodiscard]] bool preview_configure_stars_history(backend::ChatBackend&,bool available,bool filters=true,int page_size=20);
[[nodiscard]] bool preview_seed_stars_history(backend::ChatBackend&,const std::string& actor,PreviewStarsDataState,std::vector<PreviewStarsHistoryEntry>,QString error={});
[[nodiscard]] bool preview_plan_stars_history_error(backend::ChatBackend&,std::string error);

// Stars UI fixture contracts. Preparing an intent never pays or credits funds.
struct PreviewStarsRecipient {
    std::string id;
    QString name,username;
    bool is_self=false,is_bot=false,is_service=false,inaccessible=false,can_receive=false;
    int frequent_rank=-1;
};
struct PreviewStarsOffer {
    std::string id,product;
    long long credits=0,amount_minor=0;
    QString currency,display_price;
    bool extended=false;
    bool operator==(const PreviewStarsOffer&)const=default;
};
struct PreviewStarsRecipientsSnapshot {
    std::string actor,account_scope;
    unsigned long long revision=1;
    PreviewStarsDataState state=PreviewStarsDataState::Unavailable;
    bool can_select=false;
    QString error;
    std::vector<PreviewStarsRecipient> recipients;
};
struct PreviewStarsCatalogSnapshot {
    std::string actor,account_scope,recipient_id;
    unsigned long long revision=1;
    bool gift=false,can_prepare=false;
    PreviewStarsDataState state=PreviewStarsDataState::Unavailable;
    QString error,terms_url;
    std::optional<PreviewStarsRecipient> recipient;
    std::vector<PreviewStarsOffer> offers;
};
struct PreviewStarsPreparedIntent {
    std::string id,actor,account_scope,request_key,recipient_id;
    unsigned long long catalog_revision=0;
    bool gift=false;
    PreviewStarsOffer offer;
    // Explicit unavailable checkout, not a paid transaction or balance credit.
    QString checkout_error="Payments are unavailable for this provider.";
};
struct PreviewStarsPrepareResult {
    backend::AckResult ack;
    std::optional<PreviewStarsCatalogSnapshot> snapshot;
    std::optional<PreviewStarsPreparedIntent> intent;
};
[[nodiscard]] bool preview_stars_recipient_eligible(const PreviewStarsRecipient&,const std::string& actor);
[[nodiscard]] std::optional<PreviewStarsRecipientsSnapshot> preview_stars_recipients(const backend::ChatBackend&,const std::string& actor);
[[nodiscard]] std::optional<PreviewStarsCatalogSnapshot> preview_stars_catalog(const backend::ChatBackend&,const std::string& actor,const std::string& gift_recipient={});
[[nodiscard]] PreviewStarsPrepareResult preview_prepare_stars_intent(backend::ChatBackend&,const PreviewStarsCatalogSnapshot& expected,const std::string& offer_id,const std::string& request_key);
[[nodiscard]] bool preview_configure_stars(backend::ChatBackend&,bool available);
[[nodiscard]] bool preview_seed_stars_recipients(backend::ChatBackend&,const std::string& actor,PreviewStarsDataState,std::vector<PreviewStarsRecipient>,bool can_select=true,QString error={});
[[nodiscard]] bool preview_seed_stars_offers(backend::ChatBackend&,const std::string& actor,const std::string& gift_recipient,PreviewStarsDataState,std::vector<PreviewStarsOffer>,bool can_prepare=true,QString terms_url={},QString error={});
[[nodiscard]] bool preview_plan_stars_prepare_error(backend::ChatBackend&,std::string error);
[[nodiscard]] std::optional<unsigned long long> preview_stars_prepared_count(const backend::ChatBackend&,const std::string& actor);

// Business bot metadata/configuration fixture, not actual bot delegation.
// Capability is supplied explicitly, never inferred from a name or identifier.
struct PreviewBusinessBot {
    std::string id;
    QString username,name;
    bool is_bot=false,supports_business=false,own_result=false;
};
struct PreviewBusinessBotRecipients {
    bool all_except=true;
    int included_types=0,excluded_types=0; // new/existing/contact/noncontact bits
    QStringList included_users,excluded_users;
    bool operator==(const PreviewBusinessBotRecipients&)const=default;
};
struct PreviewBusinessBotConfiguration {
    std::string bot_id;
    PreviewBusinessBotRecipients recipients;
    unsigned permissions=1; // fixed source mandatory ViewMessages
    bool operator==(const PreviewBusinessBotConfiguration&)const=default;
};
struct PreviewBusinessBotPermission {
    unsigned flag;
    const char* label_key;
    const char* group_key;
};
[[nodiscard]] const std::vector<PreviewBusinessBotPermission>& preview_business_bot_permissions();
[[nodiscard]] QString preview_business_bot_query(QString text);
struct PreviewBusinessBotsSnapshot {
    std::string actor,account_scope;
    unsigned long long revision=1;
    bool can_edit=true,catalog_available=true,catalog_loading=false;
    QString catalog_error;
    PreviewBusinessBotConfiguration configuration;
    std::optional<PreviewBusinessBot> current_bot; // bound identity, independent of lookup availability
    std::vector<PreviewBusinessBot> catalog;
};
enum class PreviewBusinessBotLookupState {Empty,Loading,Ready,Unsupported,Unavailable};
struct PreviewBusinessBotLookup {
    PreviewBusinessBotLookupState state=PreviewBusinessBotLookupState::Unavailable;
    QString query,error;
    std::string actor,account_scope;
    unsigned long long revision=0;
    std::vector<PreviewBusinessBot> bots;
};
struct PreviewBusinessBotsResult {
    backend::AckResult ack;
    std::optional<PreviewBusinessBotsSnapshot> snapshot;
};
[[nodiscard]] std::optional<PreviewBusinessBotsSnapshot> preview_business_bots(const backend::ChatBackend&,const std::string& actor);
[[nodiscard]] PreviewBusinessBotLookup preview_lookup_business_bots(const backend::ChatBackend&,const std::string& actor,const QString& query);
[[nodiscard]] PreviewBusinessBotsResult preview_update_business_bots(backend::ChatBackend&,const PreviewBusinessBotsSnapshot& expected,PreviewBusinessBotConfiguration);
[[nodiscard]] bool preview_configure_business_bots(backend::ChatBackend&,bool available,bool can_edit=true);
[[nodiscard]] bool preview_seed_business_bot_catalog(backend::ChatBackend&,const std::string& actor,std::vector<PreviewBusinessBot>,bool available=true,bool loading=false,QString error={});
[[nodiscard]] bool preview_plan_business_bot_error(backend::ChatBackend&,std::string error);

// Explicit Intro fixture data; opaque IDs are not Telegram document IDs.
// Supplied raster frames test media plumbing, not full sticker playback/packs.
struct PreviewBusinessIntro {
    QString title,description;
    std::string sticker_id; // empty means random; random preview is never saved.
    bool operator==(const PreviewBusinessIntro&)const=default;
};
struct PreviewBusinessIntroSticker {
    std::string id;
    QString label;
    QImage image;
};
enum class PreviewBusinessIntroCatalogState {Ready,Loading,Unavailable};
struct PreviewBusinessIntroSnapshot {
    std::string actor,account_scope;
    unsigned long long revision=1;
    bool can_edit=true;
    int title_limit=32,description_limit=70;
    PreviewBusinessIntro intro;
    PreviewBusinessIntroCatalogState catalog_state=PreviewBusinessIntroCatalogState::Unavailable;
    QString catalog_error="Sticker catalog is unavailable for this provider.";
    std::string random_sticker_id;
    std::vector<PreviewBusinessIntroSticker> stickers;
};
struct PreviewBusinessIntroResult {
    backend::AckResult ack;
    std::optional<PreviewBusinessIntroSnapshot> snapshot;
};
[[nodiscard]] std::optional<PreviewBusinessIntroSnapshot> preview_business_intro(const backend::ChatBackend&,const std::string& actor);
[[nodiscard]] PreviewBusinessIntroResult preview_update_business_intro(backend::ChatBackend&,const PreviewBusinessIntroSnapshot& expected,PreviewBusinessIntro);
[[nodiscard]] bool preview_configure_business_intro(backend::ChatBackend&,bool available,bool can_edit=true,int title_limit=32,int description_limit=70);
[[nodiscard]] bool preview_seed_business_intro_catalog(backend::ChatBackend&,const std::string& actor,PreviewBusinessIntroCatalogState,std::vector<PreviewBusinessIntroSticker>,std::string random_id={},QString error={});
[[nodiscard]] bool preview_plan_business_intro_error(backend::ChatBackend&,std::string error);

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
    std::optional<media::StickerItem> sticker;
    std::optional<media::GifItem> gif;
    std::optional<media::PhotoItem> photo;
    std::optional<media::AttachmentItem> file;
    std::optional<media::VoiceItem> voice;
    std::optional<media::VideoNoteItem> video_note;
    std::string grouped_id;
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
    std::string sticker_id;
    std::string gif_id;
    std::string photo_id;
    std::string file_id;
    std::string voice_id;
    std::string video_note_id;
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
struct PreviewGiftEntryCapabilities {
    bool premium_possible=true,can_buy=true;
};
struct PreviewGiftRecipient {
    std::string user_id,display_name;
    bool self=false;
};
[[nodiscard]] std::optional<PreviewGiftEntryCapabilities> preview_gift_entry_capabilities(const backend::ChatBackend&,const std::string& actor);
[[nodiscard]] std::optional<std::vector<PreviewGiftRecipient>> preview_gift_recipients(const backend::ChatBackend&,const std::string& actor);
[[nodiscard]] bool preview_configure_gift_entry(backend::ChatBackend&,PreviewGiftEntryCapabilities,bool directory_available=true);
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
    // Present only when explicitly supplied by the provider; never infer a
    // private/public identity from an empty username or a preview URL.
    std::optional<bool> is_public;
    std::string public_link;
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

[[nodiscard]] bool is_preview_backend(const backend::ChatBackend& backend);

// One-shot local UI-test outcome; returns false for every production provider.
[[nodiscard]] bool preview_plan_profile_update(backend::ChatBackend& backend,
    std::string error_code={},std::string error_message={},int delay_ms=0);

[[nodiscard]] backend::ConversationActionResult preview_create_channel(
    backend::ChatBackend& backend,
    const std::string& title,
    const std::string& description = {});

struct PreviewChannelCreationRequest {
    std::string actor,title,description,username;
    bool is_public=true;
    QImage photo;
};
[[nodiscard]] backend::ConversationActionResult preview_create_channel(backend::ChatBackend&,const PreviewChannelCreationRequest&);
[[nodiscard]] backend::ConversationActionResult preview_create_group(backend::ChatBackend&,const std::string& actor,const std::vector<std::string>& members,const std::string& title,const QImage& photo={});
[[nodiscard]] QImage preview_peer_photo(const backend::ChatBackend&,const std::string& actor,const std::string& peer);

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
