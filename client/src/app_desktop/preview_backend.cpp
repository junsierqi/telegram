#include "app_desktop/preview_backend.h"
#include "backend/contact_selection.h"
#include "app_desktop/desktop_business.h"

#include <QString>

#include <algorithm>
#include <limits>
#include <QUrl>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cctype>
#include <map>
#include <mutex>
#include <set>
#include <utility>
#include <thread>

namespace telegram_like::client::app_desktop {
namespace {

using namespace backend;

bool valid_rich_body_bounds(const NativeRichTextState& value){
    if(!value.rawText.isEmpty()){auto normalized=value.rawText;normalized.replace(QChar::LineSeparator,QLatin1Char('\n'));if(normalized!=value.text)return false;}
    const auto boundary=[&](int position){return position<=0||position>=value.text.size()||!value.text[position-1].isHighSurrogate()||!value.text[position].isLowSurrogate();};
    for(const auto& span:value.spans)if(span.offset<0||span.length<=0||qint64(span.offset)+span.length>value.text.size()||!boundary(span.offset)||!boundary(span.offset+span.length))return false;
    // Empty quoted paragraphs are valid in native editor snapshots.
    for(const auto& block:value.blocks)if(block.position<0||block.length<0||qint64(block.position)+block.length>value.text.size()||!boundary(block.position)||!boundary(block.position+block.length))return false;
    return true;
}
bool valid_template_body(const NativeRichTextState& value){return !value.text.trimmed().isEmpty()&&valid_rich_body_bounds(value);}
std::atomic<unsigned long long> business_link_provider_serial{1};
PreviewBusinessTemplateResult template_error(const std::string& code,const std::string& text){
    PreviewBusinessTemplateResult result;result.ack.error_code=code;result.ack.error_message=text;return result;
}
bool valid_story_media(PreviewStoryMediaState state,std::optional<double> progress){
    return (state==PreviewStoryMediaState::ThumbnailOnly||state==PreviewStoryMediaState::Loading||state==PreviewStoryMediaState::Stopped)
        &&(!progress||(std::isfinite(*progress)&&*progress>=0&&*progress<=1))
        &&(state!=PreviewStoryMediaState::ThumbnailOnly||!progress);
}
bool valid_story_views(const std::optional<PreviewStoryViewsSnapshot>& snapshot){
    if(!snapshot)return true;const auto& value=*snapshot;
    if(value.total<0||value.reactions<0||!value.revision||value.entries.size()>std::size_t(value.total))return false;
    std::set<std::string> recent,entries;
    for(const auto& peer:value.recent)if(peer.id.empty()||peer.name.empty()||!recent.insert(peer.id).second)return false;
    for(const auto& entry:value.entries){
        if(entry.id.empty()||entry.peer.id.empty()||entry.peer.name.empty()||entry.date_ms<=0||!entries.insert(entry.id).second)return false;
        if(entry.kind!=PreviewStoryViewKind::Viewed&&entry.kind!=PreviewStoryViewKind::Forwarded&&entry.kind!=PreviewStoryViewKind::Reposted)return false;
    }
    return true;
}


bool valid_story_albums(const std::optional<PreviewStoryAlbums>& value){
    if(!value)return true;if(value->create_limit&&*value->create_limit<0)return false;std::set<int> ids;
    for(const auto& album:value->entries){if(album.id<=0||!ids.insert(album.id).second||album.title.trimmed().isEmpty()||album.title!=album.title.trimmed()||album.title.size()>12||(album.count&&(*album.count<0||*album.count<int(album.ids.size()))))return false;std::set<std::string> stories;for(const auto& id:album.ids)if(id.empty()||!stories.insert(id).second)return false;}
    return true;
}

bool valid_story_grid(const PreviewOwnStoriesEmptyMetadata& value){
    std::set<int> sourceIds;
    for(const auto& photo:value.photos)if(photo.source_story_id<0||(photo.source_story_id&&!sourceIds.insert(photo.source_story_id).second))return false;
    if(!value.grid)return true;
    if(value.account_scope.empty()||value.grid->pin_limit<0||value.grid->pinned_ids.size()>std::size_t(value.grid->pin_limit))return false;
    std::set<std::string> pins;
    for(const auto& id:value.grid->pinned_ids){
        const auto photo=std::find_if(value.photos.begin(),value.photos.end(),[&](const auto& photo){return photo.id==id;});
        if(id.empty()||!pins.insert(id).second||photo==value.photos.end()||!photo->pinned)return false;
    }
    return std::all_of(value.photos.begin(),value.photos.end(),[&](const auto& photo){return photo.pinned==pins.contains(photo.id);});
}

// Shared by the ordinary player action and atomic grid mutations. Input is checked
// before modifying the copy; collection identities never come from visual indices.
AckResult mutate_story_data(PreviewOwnStoriesEmptyMetadata& data,const PreviewStoryGridMutation& request){
    const auto error=[](const char* code,const char* text){AckResult result;result.error_code=code;result.error_message=text;return result;};
    if(request.ids.empty()||request.ids.size()>100)return error("story_selection_invalid","Choose up to 100 stories.");
    std::set<std::string> ids;
    for(const auto& id:request.ids)if(id.empty()||!ids.insert(id).second||std::none_of(data.photos.begin(),data.photos.end(),[&](const auto& photo){return photo.id==id;}))return error("story_unavailable","This story is no longer available.");
    const auto op=request.operation;
    if(op!=PreviewStoryGridOperation::Delete&&op!=PreviewStoryGridOperation::PostProfile&&op!=PreviewStoryGridOperation::Archive&&op!=PreviewStoryGridOperation::Pin&&op!=PreviewStoryGridOperation::Unpin)return error("story_operation_invalid","This story action is unavailable.");
    if(op==PreviewStoryGridOperation::Delete?!data.can_delete:!data.can_manage_profile)return error("story_permission_denied","This story action is unavailable for this account.");
    if(request.ids.size()>1&&(!data.grid||!data.grid->can_select))return error("story_selection_unavailable","Story selection is unavailable for this account.");
    if(op==PreviewStoryGridOperation::Pin||op==PreviewStoryGridOperation::Unpin){
        if(!data.grid)return error("story_pin_unavailable","Pinned story metadata is unavailable.");
        auto& order=data.grid->pinned_ids;
        if(op==PreviewStoryGridOperation::Pin){
            auto added=std::vector<const PreviewOwnStoryPhoto*>();
            for(const auto& photo:data.photos)if(ids.contains(photo.id)&&std::find(order.begin(),order.end(),photo.id)==order.end()){
                if(!photo.source_story_id)return error("story_order_unavailable","The source story order is unavailable.");
                added.push_back(&photo);
            }
            if(order.size()+added.size()>std::size_t(data.grid->pin_limit))return error("story_pin_limit","You have reached the pinned story limit.");
            std::sort(added.begin(),added.end(),[](const auto* a,const auto* b){return a->source_story_id>b->source_story_id;});
            std::vector<std::string> next;for(const auto* photo:added)next.push_back(photo->id);next.insert(next.end(),order.begin(),order.end());order=std::move(next);
        }else std::erase_if(order,[&](const auto& id){return ids.contains(id);});
        for(auto& photo:data.photos)photo.pinned=std::find(order.begin(),order.end(),photo.id)!=order.end();
    }else if(op==PreviewStoryGridOperation::Delete){
        for(const auto& photo:data.photos)if(ids.contains(photo.id)){
            if(photo.in_archive&&data.archive_count&&*data.archive_count>0)--*data.archive_count;
            if(data.current){auto& current=*data.current;const auto found=std::find(current.ids.begin(),current.ids.end(),photo.id);if(found!=current.ids.end()){const auto next=current.ids.erase(found);if(current.first_unread_id==photo.id)current.first_unread_id=next==current.ids.end()?std::string():*next;}}
            if(data.albums)for(auto& album:data.albums->entries){const auto found=std::find(album.ids.begin(),album.ids.end(),photo.id);if(found!=album.ids.end()){album.ids.erase(found);if(album.count&&*album.count>0)--*album.count;}}
        }
        if(data.grid)std::erase_if(data.grid->pinned_ids,[&](const auto& id){return ids.contains(id);});
        std::erase_if(data.photos,[&](const auto& photo){return ids.contains(photo.id);});
        if(data.photos.empty())data.state=PreviewOwnStoriesEmptyState::KnownEmpty;
    }else{
        const bool profile=op==PreviewStoryGridOperation::PostProfile;
        if(std::none_of(data.photos.begin(),data.photos.end(),[&](const auto& photo){return ids.contains(photo.id)&&photo.in_profile!=profile;}))return error("story_changed","This story has already changed.");
        for(auto& photo:data.photos)if(ids.contains(photo.id))photo.in_profile=profile;
    }
    AckResult result;result.ok=true;return result;
}

std::string preview_instance_id() {
    static std::atomic<unsigned long long> counter{0};
    const auto epoch=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return std::to_string(epoch)+"_"+std::to_string(counter.fetch_add(1,std::memory_order_relaxed));
}


template <typename Result>
Result preview_error(const std::string& code = "preview_unavailable",
                     const std::string& message = "This operation is not modeled in the local UI preview.") {
    Result result;
    result.error_code = code;
    result.error_message = message;
    return result;
}

AckResult accepted() {
    AckResult result;
    result.ok = true;
    return result;
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return text;
}

std::string phone_digits(const std::string& text) {
    std::string result;
    for (unsigned char character : text) {
        if (std::isdigit(character)) result.push_back(static_cast<char>(character));
    }
    return result;
}

std::string canonical_preview_user(const std::string& id) {
    auto value = lower(id);
    if (value.starts_with("@")) value.erase(0, 1);
    if (value.starts_with("user_")) value.erase(0, 5);
    else if (value.starts_with("u_")) value.erase(0, 2);
    if (value == "heyblake" || value == "hello blake" || value == "blake") return "blake";
    if (value == "michael_jordan" || value == "michael jordan") return "michael jordan";
    if (value == "charlie" || value == "dana" || value == "m_team") return value;
    return id;
}

std::string preview_phone(const std::string& id) {
    const auto user = canonical_preview_user(id);
    if (user == "blake") return "+44 7700 900123";
    if (user == "michael jordan") return "+1 202 555 0116";
    if (user == "charlie") return "+1 202 555 0117";
    if (user == "dana") return "+1 202 555 0118";
    return {};
}

long long preview_now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string preview_link(const std::string& text) {
    auto start = text.find("https://");
    const auto http = text.find("http://");
    if (start == std::string::npos || (http != std::string::npos && http < start)) start = http;
    if (start == std::string::npos) return {};
    const auto end = text.find_first_of(" \t\r\n", start);
    return text.substr(start, end == std::string::npos ? end : end - start);
}

std::string preview_image() {
    static constexpr unsigned char bytes[] = {
        137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 192,
        0, 0, 0, 108, 8, 2, 0, 0, 0, 179, 96, 42, 197, 0, 0, 1, 24, 73, 68, 65,
        84, 120, 218, 237, 215, 177, 9, 128, 64, 12, 64, 209, 219, 205, 133, 92, 194, 21, 172, 28,
        193, 121, 68, 55, 176, 178, 16, 17, 59, 29, 65, 56, 174, 56, 205, 11, 127, 130, 240, 138,
        36, 77, 235, 41, 101, 151, 172, 64, 0, 9, 32, 1, 36, 128, 36, 128, 4, 144, 0, 18,
        64, 18, 64, 2, 72, 0, 9, 160, 102, 88, 20, 36, 128, 4, 144, 0, 18, 64, 0, 1,
        4, 144, 0, 18, 64, 2, 72, 0, 1, 36, 128, 4, 144, 0, 18, 64, 133, 1, 221, 225,
        7, 32, 128, 0, 2, 8, 32, 128, 0, 2, 8, 32, 128, 0, 2, 200, 27, 47, 128, 4,
        144, 0, 18, 64, 0, 9, 32, 1, 36, 128, 4, 16, 64, 2, 72, 255, 1, 52, 206, 187,
        234, 9, 32, 1, 36, 128, 0, 2, 200, 17, 45, 128, 4, 144, 0, 18, 64, 0, 9, 32,
        1, 36, 128, 4, 16, 64, 2, 72, 0, 9, 32, 1, 4, 144, 0, 18, 64, 2, 72, 0,
        1, 4, 16, 64, 170, 2, 144, 4, 144, 0, 18, 64, 2, 72, 2, 72, 0, 9, 32, 1,
        36, 128, 36, 128, 4, 144, 190, 5, 104, 59, 46, 41, 59, 128, 4, 144, 0, 18, 64, 2,
        72, 2, 72, 0, 9, 32, 1, 36, 149, 4, 212, 118, 189, 94, 3, 8, 32, 128, 0, 2,
        8, 32, 128, 28, 209, 2, 72, 2, 72, 0, 9, 32, 1, 36, 1, 36, 128, 4, 144, 0,
        146, 0, 18, 64, 2, 72, 0, 9, 32, 9, 32, 1, 36, 128, 20, 164, 7, 246, 238, 126,
        229, 254, 155, 16, 219, 0, 0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130
    };
    return std::string(reinterpret_cast<const char*>(bytes), sizeof(bytes));
}

MessageResult message_result(const SyncedMessage& message) {
    MessageResult result;
    result.ok = true;
    result.message_id = message.message_id;
    result.sender_user_id = message.sender_user_id;
    result.text = message.text;
    result.created_at_ms = message.created_at_ms;
    result.attachment_id = message.attachment_id;
    result.filename = message.filename;
    result.mime_type = message.mime_type;
    result.document_media = message.document_media;
    result.size_bytes = message.size_bytes;
    result.reply_to_message_id = message.reply_to_message_id;
    result.forwarded_from_conversation_id = message.forwarded_from_conversation_id;
    result.forwarded_from_message_id = message.forwarded_from_message_id;
    result.forwarded_from_sender_user_id = message.forwarded_from_sender_user_id;
    result.reaction_summary = message.reaction_summary;
    result.pinned = message.pinned;
    result.silent = message.silent;
    result.scheduled_at_ms = message.scheduled_at_ms;
    result.scheduled = message.scheduled;
    return result;
}

class PreviewDefaults : public ChatBackend {
public:
    BackendCapabilities capabilities() const noexcept override { return {}; }
    bool connect(const std::string&,  unsigned short) override { return false; }
    bool connect_tls(const std::string&,  unsigned short,  bool = false,  const std::string& = {}) override { return false; }
    void disconnect() override {}
    bool is_connected() const noexcept override { return false; }
    void set_push_handler(PushHandler) override {}
    void start_heartbeat(unsigned) override {}
    void set_timeout_ms(unsigned) override {}
    LoginResult login(const std::string&,  const std::string&,  const std::string&) override { return preview_error<LoginResult>(); }
    RegisterResult register_user(const std::string&,  const std::string&,  const std::string&,  const std::string&) override { return preview_error<RegisterResult>(); }
    ProfileResult profile_get() override { return preview_error<ProfileResult>(); }
    ProfileResult profile_update(const std::string&) override { return preview_error<ProfileResult>(); }
    UserSearchResult search_users(const std::string&,  int = 20) override { return preview_error<UserSearchResult>(); }
    MessageSearchResult search_messages(const std::string&,  const std::string& = {},  int = 50,  int = 0) override { return preview_error<MessageSearchResult>(); }
    SyncResult conversation_sync() override { return preview_error<SyncResult>(); }
    SyncResult conversation_sync_since(const std::vector<SyncCursor>&) override { return preview_error<SyncResult>(); }
    SyncResult conversation_history_page(const std::string&,  const std::string& = {},  int = 50) override { return preview_error<SyncResult>(); }
    MessageResult send_message(const std::string&,  const std::string&,  bool = false,  long long = 0) override { return preview_error<MessageResult>(); }
    MessageResult service_command(const std::string&,  const std::string&) override { return preview_error<MessageResult>(); }
    MessageResult reply_message(const std::string&,  const std::string&,  const std::string&,  bool = false,  long long = 0) override { return preview_error<MessageResult>(); }
    MessageResult forward_message(const std::string&,  const std::string&,  const std::string&) override { return preview_error<MessageResult>(); }
    MessageReactionResult toggle_reaction(const std::string&,  const std::string&,  const std::string&) override { return preview_error<MessageReactionResult>(); }
    MessagePinResult set_message_pin(const std::string&,  const std::string&,  bool) override { return preview_error<MessagePinResult>(); }
    MessageResult send_attachment(const std::string&,  const std::string&,  const std::string&,  const std::string&,  const std::string&) override { return preview_error<MessageResult>(); }
    MessageResult send_attachment_chunked(const std::string&,  const std::string&,  const std::string&,  const std::string&,  const std::string&,  ChunkedUploadProgressCallback = {},  std::size_t = 256 * 1024) override { return preview_error<MessageResult>(); }
    AttachmentFetchResult fetch_attachment(const std::string&) override { return preview_error<AttachmentFetchResult>(); }
    AckResult mark_read(const std::string&,  const std::string&) override { return preview_error<AckResult>(); }
    AckResult send_typing_pulse(const std::string&,  bool) override { return preview_error<AckResult>(); }
    MessageResult edit_message(const std::string&,  const std::string&,  const std::string&) override { return preview_error<MessageResult>(); }
    AckResult delete_message(const std::string&,  const std::string&) override { return preview_error<AckResult>(); }
    ContactListResult list_contacts() override { return preview_error<ContactListResult>(); }
    ContactListResult add_contact(const std::string&) override { return preview_error<ContactListResult>(); }
    ContactListResult remove_contact(const std::string&) override { return preview_error<ContactListResult>(); }
    ContactListResult edit_contact(const std::string&,  const std::string&) override { return preview_error<ContactListResult>(); }
    ContactShareResult share_contact(const std::string&) override { return preview_error<ContactShareResult>(); }
    AccountSettingsResult account_settings_get() override { return preview_error<AccountSettingsResult>(); }
    AccountSettingsResult account_settings_update(bool,  bool,  const std::string&,  const std::string&,  bool,  bool,  const std::string&,  const std::string&,  int,  const std::string&) override { return preview_error<AccountSettingsResult>(); }
    AccountFeaturesResult account_features_get() override { return preview_error<AccountFeaturesResult>(); }
    AccountFeaturesResult account_features_update(const std::string&,  const std::string&,  const std::string&,  const std::string&,  const std::string&) override { return preview_error<AccountFeaturesResult>(); }
    ConversationActionResult create_conversation(const std::vector<std::string>&,  const std::string&) override { return preview_error<ConversationActionResult>(); }
    ConversationActionResult add_conversation_participant(const std::string&,  const std::string&) override { return preview_error<ConversationActionResult>(); }
    ConversationActionResult remove_conversation_participant(const std::string&,  const std::string&) override { return preview_error<ConversationActionResult>(); }
    ConversationActionResult leave_conversation(const std::string&,  bool) override { return preview_error<ConversationActionResult>(); }
    AckResult report_conversation(const std::string&,  const std::string&,  const std::string& = {}) override { return preview_error<AckResult>(); }
    SharedMediaPageResult shared_media_page(const std::string&,  const std::string&,  int = 0,  int = 30) override { return preview_error<SharedMediaPageResult>(); }
    DeviceListResult list_devices() override { return preview_error<DeviceListResult>(); }
    DeviceListResult revoke_device(const std::string&) override { return preview_error<DeviceListResult>(); }
    DeviceListResult update_device_trust(const std::string&,  bool) override { return preview_error<DeviceListResult>(); }
    PresenceResult presence_query(const std::vector<std::string>&) override { return preview_error<PresenceResult>(); }
    AckResult heartbeat_ping() override { return preview_error<AckResult>(); }
    AckResult phone_otp_request(const std::string&) override { return preview_error<AckResult>(); }
    LoginResult phone_otp_verify(const std::string&,  const std::string&,  const std::string&,  const std::string& = {}) override { return preview_error<LoginResult>(); }
    TwoFaSetupResult two_fa_begin_enable() override { return preview_error<TwoFaSetupResult>(); }
    AckResult two_fa_confirm_enable(const std::string&) override { return preview_error<AckResult>(); }
    AckResult two_fa_disable(const std::string&) override { return preview_error<AckResult>(); }
    AccountExportResult account_export() override { return preview_error<AccountExportResult>(); }
    AckResult account_delete(const std::string&,  const std::string& = {}) override { return preview_error<AckResult>(); }
    AckResult block_user(const std::string&) override { return preview_error<AckResult>(); }
    AckResult unblock_user(const std::string&) override { return preview_error<AckResult>(); }
    AckResult set_conversation_mute(const std::string&,  long long) override { return preview_error<AckResult>(); }
    AckResult save_draft(const std::string&,  const std::string&,  const std::string& = {}) override { return preview_error<AckResult>(); }
    AckResult clear_draft(const std::string&) override { return preview_error<AckResult>(); }
    AckResult set_conversation_pinned(const std::string&,  bool) override { return preview_error<AckResult>(); }
    AckResult set_conversation_archived(const std::string&,  bool) override { return preview_error<AckResult>(); }
    AckResult update_profile_avatar(const std::string&) override { return preview_error<AckResult>(); }
    AckResult update_conversation_avatar(const std::string&,  const std::string&) override { return preview_error<AckResult>(); }
    PollActionResult create_poll(const std::string&,  const std::string&,  const std::vector<std::string>&,  bool = false) override { return preview_error<PollActionResult>(); }
    PollActionResult vote_poll(const std::string&,  const std::string&,  const std::vector<int>&) override { return preview_error<PollActionResult>(); }
    PollActionResult close_poll(const std::string&,  const std::string&) override { return preview_error<PollActionResult>(); }
    RemoteSessionStateResult remote_invite(const std::string&,  const std::string&) override { return preview_error<RemoteSessionStateResult>(); }
    RemoteRelayAssignmentResult remote_approve(const std::string&) override { return preview_error<RemoteRelayAssignmentResult>(); }
    RemoteSessionTerminatedResult remote_reject(const std::string&) override { return preview_error<RemoteSessionTerminatedResult>(); }
    RemoteSessionTerminatedResult remote_cancel(const std::string&) override { return preview_error<RemoteSessionTerminatedResult>(); }
    RemoteSessionTerminatedResult remote_terminate(const std::string&) override { return preview_error<RemoteSessionTerminatedResult>(); }
    RemoteSessionTerminatedResult remote_disconnect(const std::string&,  const std::string& = "peer_disconnected") override { return preview_error<RemoteSessionTerminatedResult>(); }
    RemoteRendezvousResult remote_rendezvous_request(const std::string&) override { return preview_error<RemoteRendezvousResult>(); }
    CallStateResult call_invite(const std::string&,  const std::string&,  const std::string&) override { return preview_error<CallStateResult>(); }
    CallStateResult call_accept(const std::string&) override { return preview_error<CallStateResult>(); }
    CallStateResult call_decline(const std::string&) override { return preview_error<CallStateResult>(); }
    CallStateResult call_end(const std::string&) override { return preview_error<CallStateResult>(); }
    RemoteInputAckResult remote_input_event(const std::string&,  const std::string&,  const std::string&) override { return preview_error<RemoteInputAckResult>(); }
    const std::string& session_id() const noexcept override { static const std::string empty; return empty; }
    const std::string& user_id() const noexcept override { static const std::string empty; return empty; }
};

class PreviewBackend final : public PreviewDefaults {
public:
    std::optional<PreviewArchiveSettings> archive_settings(const std::string& actor) const {
        std::lock_guard lock(mutex_);
        if(actor!=user_id_) return std::nullopt;
        auto result=archive_settings_;
        result.actor=user_id_;
        result.account_scope="preview-archive:"+user_id_;
        return result;
    }
    AckResult update_archive_settings(const PreviewArchiveSettings& expected,PreviewUnarchivePolicy policy,bool archiveAndMute) {
        std::lock_guard lock(mutex_);
        AckResult result;
        if(expected.actor!=user_id_ || expected.account_scope!="preview-archive:"+user_id_) {
            result.error_code="archive_account_changed"; result.error_message="This account is no longer available.";
        } else if(expected.revision!=archive_settings_.revision) {
            result.error_code="archive_settings_changed"; result.error_message="Archive settings changed. Reopen this page and try again.";
        } else if((policy!=PreviewUnarchivePolicy::AnyUnmuted && policy!=PreviewUnarchivePolicy::NotInFoldersUnmuted && policy!=PreviewUnarchivePolicy::None)
                  || (archiveAndMute && !archive_settings_.show_archive_and_mute)) {
            result.error_code="archive_policy_unavailable"; result.error_message="These archive settings are unavailable.";
        } else {
            archive_settings_.policy=policy;
            archive_settings_.archive_and_mute=archiveAndMute;
            ++archive_settings_.revision;
            result.ok=true;
        }
        return result;
    }

    PreviewBackend(SyncResult initial, std::string current_user)
        : user_id_(current_user.empty() ? "alice" : std::move(current_user)),
          conversations_(std::move(initial.conversations)) {
        profile_.ok = true;
        profile_.user_id = user_id_;
        profile_.username = "xirmir";
        profile_.display_name = "XZMQ";
        own_qr_.phone="13022768530";own_qr_.phone_label="+1 302 276 8530";own_qr_.phone_privacy=PreviewQrPrivacy::Contacts;own_qr_.added_by_phone_privacy=PreviewQrPrivacy::Everyone;own_qr_.contact_tokens_available=true;own_qr_.free_codes_available=true;own_qr_.permanent_codes_available=true;
        // Explicit isolated visual fixtures, not an official server backdrop catalog.
        PreviewQrAppearanceMetadata ownAppearance;ownAppearance.peer_kind=PreviewQrPeerKind::Self;ownAppearance.with_emoji=true;ownAppearance.browse_gifts=true;ownAppearance.backdrops_loaded=true;ownAppearance.gifts_loaded=true;ownAppearance.gifts_complete=true;ownAppearance.served_kept=true;
        const std::pair<const char*,const char*> fixtureBackdrops[]={{"#0e0f0f","#363738"},{"#315b72","#80bdd8"},{"#243a77","#6b88d1"},{"#433b85","#9d8edf"},{"#724794","#c999e7"},{"#8f4774","#e49ac6"},{"#a95673","#eea3ba"},{"#9c4a45","#ef9d90"},{"#a5613d","#efba86"},{"#97743b","#e9d287"},{"#71813c","#d0de8e"},{"#467343","#91c28a"},{"#386c5e","#8bc8b1"},{"#306e78","#8bd0d9"},{"#547382","#b2d2df"},{"#686f81","#c4ccdf"},{"#6f5f7d","#d7bbdf"},{"#866567","#dfb6b6"},{"#80715d","#ddd0bb"},{"#73745d","#d0d3ba"},{"#566e67","#b1d2c5"},{"#4d636d","#accbd9"},{"#565b75","#bdc4df"},{"#654d68","#d7b3d9"}};
        int fixtureId=1000;for(const auto& [edge,center]:fixtureBackdrops)ownAppearance.backdrops.push_back({++fixtureId,edge,center});
        qr_appearances_[user_id_]=std::move(ownAppearance);
        settings_.ok = true;
        settings_.user_id = user_id_;
        features_.ok = true;
        features_.user_id = user_id_;
        features_.premium = true;
        features_.stars_balance = 125;
        features_.wallet_balance = 240;
        features_.gifts_available = 3;
        contacts_ = {{"blake", "Hello Blake", true}, {"michael jordan", "michael jordan", false},
                     {"charlie", "Charlie", true}};
        devices_ = {{"preview_desktop", "This device", "Windows", true, true},
                    {"preview_phone", "Sample phone", "Android", true, false}};
        for (auto& conversation : conversations_) {
            for (auto& participant : conversation.participant_user_ids) {
                if (participant == "XZMQ" || participant == "alice") participant = user_id_;
            }
            for (auto& message : conversation.messages) {
                if (message.sender_user_id == "XZMQ" || message.sender_user_id == "alice") {
                    message.sender_user_id = user_id_;
                }
                if (message.forwarded_from_sender_user_id == "XZMQ") message.forwarded_from_sender_user_id = user_id_;
                if (!message.attachment_id.empty() && message.mime_type.starts_with("image/")) {
                    AttachmentFetchResult attachment;
                    attachment.ok = true;
                    attachment.attachment_id = message.attachment_id;
                    attachment.conversation_id = conversation.conversation_id;
                    attachment.uploader_user_id = message.sender_user_id;
                    attachment.filename = message.filename;
                    attachment.mime_type = "image/png";
                    attachment.content = preview_image();
                    attachment.size_bytes = static_cast<long long>(attachment.content.size());
                    message.size_bytes = attachment.size_bytes;
                    message.mime_type = attachment.mime_type;
                    attachments_[attachment.attachment_id] = std::move(attachment);
                }
            }
            for (auto& marker : conversation.read_markers) {
                if (marker.user_id == "XZMQ" || marker.user_id == "alice") marker.user_id = user_id_;
            }
            conversation.full_snapshot = true;
            if (conversation.peer_kind == "group") auto_delete_[conversation.conversation_id] = 604800;
        }
        if (conversations_.empty()) seed_conversations();
    }

    BackendCapabilities capabilities() const noexcept override {
        BackendCapabilities result;
        result.account_password = true;
        result.broadcast_channels = true;
        return result;
    }

    bool connect(const std::string&, unsigned short) override {
        std::lock_guard lock(mutex_);
        connected_ = true;
        return true;
    }

    bool connect_tls(const std::string& host, unsigned short port, bool, const std::string&) override {
        return connect(host, port);
    }

    void disconnect() override { std::lock_guard lock(mutex_); connected_ = false; }
    bool is_connected() const noexcept override { std::lock_guard lock(mutex_); return connected_; }
    void set_push_handler(PushHandler handler) override { std::lock_guard lock(mutex_); push_handler_ = std::move(handler); }
    void start_heartbeat(unsigned) override {}
    void set_timeout_ms(unsigned) override {}
    const std::string& session_id() const noexcept override { return session_id_; }
    const std::string& user_id() const noexcept override { return user_id_; }

    LoginResult login(const std::string& username, const std::string&, const std::string& device) override {
        std::lock_guard lock(mutex_);
        if (username.empty()) return preview_error<LoginResult>("username_required", "Enter a sample account name.");
        if (device.empty()) return preview_error<LoginResult>("device_required", "Enter a sample device name.");
        if (!connected_) return preview_error<LoginResult>("preview_disconnected", "The local preview session is closed.");
        current_device_id_ = device;
        if (!devices_.empty()) {
            devices_.front().device_id = device;
            devices_.erase(std::remove_if(devices_.begin() + 1, devices_.end(),
                [&](const auto& entry) { return entry.device_id == device; }), devices_.end());
        }
        LoginResult result;
        result.ok = true;
        result.session_id = session_id_;
        result.user_id = user_id_;
        result.display_name = profile_.display_name;
        result.device_id = current_device_id_;
        return result;
    }

    RegisterResult register_user(const std::string& username, const std::string& password,
                                 const std::string& display_name, const std::string& device) override {
        std::lock_guard lock(mutex_);
        if (!display_name.empty()) profile_.display_name = display_name;
        return login(username, password, device);
    }

    ProfileResult profile_get() override { std::lock_guard lock(mutex_); return profile_; }

    void plan_profile_update(std::string code,std::string message,int delay_ms) {
        std::lock_guard lock(mutex_); next_profile_error_=std::move(code); next_profile_message_=std::move(message); next_profile_delay_ms_=std::clamp(delay_ms,0,2000);
    }
    ProfileResult profile_update(const std::string& display_name) override {
        std::unique_lock lock(mutex_);
        const auto code=std::exchange(next_profile_error_,std::string{}),message=std::exchange(next_profile_message_,std::string{});
        const int delay=std::exchange(next_profile_delay_ms_,0);
        lock.unlock(); if(delay) std::this_thread::sleep_for(std::chrono::milliseconds(delay)); lock.lock();
        if(!code.empty()) return preview_error<ProfileResult>(code,message);
        if (display_name.empty()) return preview_error<ProfileResult>("display_name_required", "Enter a display name.");
        profile_.display_name = display_name;
        return profile_;
    }

    UserSearchResult search_users(const std::string& query, int limit) override {
        std::lock_guard lock(mutex_);
        UserSearchResult result;
        result.ok = true;
        const auto wanted = lower(query);
        const auto canonical_wanted = lower(canonical_preview_user(query));
        const auto wanted_digits = phone_digits(query);
        std::vector<ContactEntry> users = contacts_;
        for (const auto& known : known_users()) {
            if (std::none_of(users.begin(), users.end(), [&](const auto& user) { return user.user_id == known.user_id; })) users.push_back(known);
        }
        for (const auto& user : users) {
            if (user.user_id == user_id_) continue;
            const auto username = user.user_id == "blake" ? "heyblake" : user.user_id;
            const auto searchable = lower(user.user_id + " " + user.display_name + " " + username);
            const bool text_match = wanted.empty() || searchable.find(wanted) != std::string::npos
                || lower(user.user_id) == canonical_wanted;
            const bool phone_match = wanted_digits.size() >= 5
                && phone_digits(preview_phone(user.user_id)).find(wanted_digits) != std::string::npos;
            if (!text_match && !phone_match) continue;
            if (result.results.size() >= static_cast<std::size_t>(std::max(0, limit))) break;
            UserSearchEntry entry;
            entry.user_id = user.user_id;
            entry.username = username;
            entry.display_name = user.display_name;
            entry.online = user.online;
            entry.is_contact = contact_exists(user.user_id);
            result.results.push_back(std::move(entry));
        }
        return result;
    }

    MessageSearchResult search_messages(const std::string& query, const std::string& conversation_id,
                                        int limit, int offset) override {
        std::lock_guard lock(mutex_);
        MessageSearchResult result;
        result.ok = true;
        std::vector<MessageSearchEntry> matches;
        for (const auto& conversation : conversations_) {
            if (!conversation_id.empty() && conversation_id != conversation.conversation_id) continue;
            for (const auto& message : conversation.messages) {
                if (message.deleted || lower(message.text + " " + message.filename).find(lower(query)) == std::string::npos) continue;
                matches.push_back({conversation.conversation_id, conversation.title, message.message_id,
                    message.sender_user_id, message.text, message.created_at_ms, message.attachment_id,
                    message.filename, message.text.substr(0, 160)});
            }
        }
        const auto start = std::min(matches.size(), static_cast<std::size_t>(std::max(0, offset)));
        const auto end = std::min(matches.size(), start + static_cast<std::size_t>(std::clamp(limit, 1, 100)));
        result.results.assign(matches.begin() + start, matches.begin() + end);
        result.next_offset = static_cast<int>(end);
        result.has_more = end < matches.size();
        return result;
    }

    SyncResult conversation_sync() override {
        std::lock_guard lock(mutex_);
        SyncResult result;
        result.ok = true;
        result.full_snapshot = true;
        result.conversations = conversations_;
        for (auto& conversation : result.conversations) conversation.full_snapshot = true;
        return result;
    }

    SyncResult conversation_sync_since(const std::vector<SyncCursor>&) override { return conversation_sync(); }

    SyncResult conversation_history_page(const std::string& id, const std::string&, int) override {
        std::lock_guard lock(mutex_);
        const auto* conversation = find_conversation(id);
        if (!conversation) return preview_error<SyncResult>("unknown_conversation", "This preview chat does not exist.");
        SyncResult result;
        result.ok = true;
        result.conversations = {*conversation};
        result.conversations.front().full_snapshot = false;
        result.conversations.front().has_more = false;
        result.conversations.front().next_before_message_id.clear();
        return result;
    }

    MessageResult send_message(const std::string& id, const std::string& text,
                               bool silent = false, long long scheduled_at_ms = 0) override {
        std::lock_guard lock(mutex_);
        auto* conversation = find_conversation(id);
        if (!conversation) return preview_error<MessageResult>("unknown_conversation", "Choose a preview chat first.");
        if (text.empty()) return preview_error<MessageResult>("empty_message", "Enter a message.");
        SyncedMessage message;
        message.message_id = "preview_message_" + instance_id_ + "_" + std::to_string(++message_counter_);
        message.sender_user_id = user_id_;
        message.text = text;
        message.created_at_ms = preview_now();
        message.silent = silent;
        message.scheduled_at_ms = std::max(0LL, scheduled_at_ms);
        message.scheduled = message.scheduled_at_ms > message.created_at_ms;
        conversation->messages.push_back(message);
        ++conversation->version;
        return message_result(message);
    }

    MessageResult reply_message(const std::string& id, const std::string& reply_to,
                                const std::string& text, bool silent, long long scheduled_at_ms) override {
        std::lock_guard lock(mutex_);
        if (!find_message(id, reply_to)) return preview_error<MessageResult>("unknown_message", "The replied message is not in this preview chat.");
        auto result = send_message(id, text, silent, scheduled_at_ms);
        if (result.ok) {
            auto* message = find_message(id, result.message_id);
            message->reply_to_message_id = reply_to;
            result.reply_to_message_id = reply_to;
        }
        return result;
    }

    MessageResult forward_message(const std::string& source_id, const std::string& message_id,
                                  const std::string& target_id) override {
        std::lock_guard lock(mutex_);
        if(details(source_id).sharing_disabled.value_or(false)) return preview_error<MessageResult>("sharing_disabled","Forwarding is disabled in this preview chat.");
        const auto* source = find_message(source_id, message_id);
        if (!source || source->deleted) return preview_error<MessageResult>("unknown_message", "Choose an existing preview message.");
        const auto original = *source;
        auto result = send_message(target_id, original.text.empty() ? "Forwarded attachment" : original.text);
        if (result.ok) {
            auto* message = find_message(target_id, result.message_id);
            // send_message needs a nonempty staging body; the forwarded media
            // must still retain its original empty caption in the result/store.
            message->text = original.text;
            message->forwarded_from_conversation_id = original.forwarded_from_conversation_id.empty() ? source_id : original.forwarded_from_conversation_id;
            message->forwarded_from_message_id = original.forwarded_from_message_id.empty() ? message_id : original.forwarded_from_message_id;
            message->forwarded_from_sender_user_id = original.forwarded_from_sender_user_id.empty() ? original.sender_user_id : original.forwarded_from_sender_user_id;
            message->attachment_id = original.attachment_id;
            message->filename = original.filename;
            message->mime_type = original.mime_type;
            message->document_media = original.document_media;
            message->size_bytes = original.size_bytes;
            result = message_result(*message);
        }
        return result;
    }

    MessageResult service_command(const std::string& id, const std::string& command) override {
        std::lock_guard lock(mutex_);
        auto result = send_message(id, "Local preview: " + command);
        if (result.ok) {
            auto* message = find_message(id, result.message_id);
            const auto* conversation = find_conversation(id);
            if (conversation && (conversation->peer_kind == "service" || conversation->peer_kind == "bot")) {
                message->sender_user_id = "telegram";
            }
            result = message_result(*message);
        }
        return result;
    }

    MessageResult send_configured_attachment(
        const std::string& peer, const std::string& caption, const std::string& filename,
        const std::string& mime, const std::string& content, const backend::MessageSendOptions& options,
        const backend::TextFormatting& formatting, ChunkedUploadProgressCallback progress = {},
        std::size_t chunk_size = 256 * 1024, const media::DocumentMedia* attributes = nullptr) override {
        if (options.schedule_repeat_period != 0) {
            return preview_error<MessageResult>(
                "unsupported_provider", "Repeating scheduled messages require the project service.");
        }
        return backend::ChatBackend::send_configured_attachment(
            peer, caption, filename, mime, content, options, formatting, std::move(progress), chunk_size, attributes);
    }

    MessageResult send_attachment(const std::string& id, const std::string& caption,
        const std::string& filename, const std::string& mime, const std::string& content) override {
        std::lock_guard lock(mutex_);
        if (filename.empty() || content.empty()) return preview_error<MessageResult>("attachment_required", "Choose a nonempty local preview file.");
        if (content.size() > 25u * 1024u * 1024u) return preview_error<MessageResult>("attachment_too_large", "The local preview keeps files up to 25 MB in memory.");
        auto result = send_message(id, caption.empty() ? filename : caption);
        if (!result.ok) return result;
        auto* message = find_message(id, result.message_id);
        message->text = caption;
        message->attachment_id = "preview_attachment_" + instance_id_ + "_" + std::to_string(++attachment_counter_);
        message->filename = filename;
        message->mime_type = mime.empty() ? "application/octet-stream" : mime;
        message->size_bytes = static_cast<long long>(content.size());
        AttachmentFetchResult attachment;
        attachment.ok = true;
        attachment.attachment_id = message->attachment_id;
        attachment.conversation_id = id;
        attachment.uploader_user_id = user_id_;
        attachment.filename = filename;
        attachment.mime_type = message->mime_type;
        attachment.size_bytes = message->size_bytes;
        attachment.content = content;
        attachments_[attachment.attachment_id] = std::move(attachment);
        return message_result(*message);
    }

    MessageResult send_attachment_chunked(const std::string& id, const std::string& caption,
        const std::string& filename, const std::string& mime, const std::string& content,
        ChunkedUploadProgressCallback progress, std::size_t) override {
        if (progress) progress(0, content.size());
        auto result = send_attachment(id, caption, filename, mime, content);
        if (result.ok && progress) progress(content.size(), content.size());
        return result;
    }

    MessageResult send_attachment_with_document_media(
        const std::string& id, const std::string& caption, const std::string& filename,
        const std::string& mime, const std::string& content, const media::DocumentMedia& attributes) override {
        std::lock_guard lock(mutex_);
        if (!media::valid_document_media_for_mime(attributes, mime) ||
            (attributes.kind == media::DocumentMediaKind::Sticker &&
             (content.empty() || content.size() > media::maximum_sticker_bytes))) {
            return preview_error<MessageResult>("invalid_document_media", "Invalid document media attributes.");
        }
        auto result = send_attachment(id, caption, filename, mime, content);
        if (!result.ok) {
            return result;
        }
        auto* message = find_message(id, result.message_id);
        message->document_media = attributes;
        return message_result(*message);
    }

    MessageResult send_attachment_chunked_with_document_media(
        const std::string& id, const std::string& caption, const std::string& filename,
        const std::string& mime, const std::string& content, const media::DocumentMedia& attributes,
        ChunkedUploadProgressCallback progress, std::size_t) override {
        if (!media::valid_document_media_for_mime(attributes, mime) ||
            (attributes.kind == media::DocumentMediaKind::Sticker &&
             (content.empty() || content.size() > media::maximum_sticker_bytes))) {
            return preview_error<MessageResult>("invalid_document_media", "Invalid document media attributes.");
        }
        if (progress) {
            progress(0, content.size());
        }
        auto result = send_attachment_with_document_media(id, caption, filename, mime, content, attributes);
        if (result.ok && progress) {
            progress(content.size(), content.size());
        }
        return result;
    }

    AttachmentFetchResult fetch_attachment(const std::string& id) override {
        std::lock_guard lock(mutex_);
        const auto attachment = attachments_.find(id);
        if (attachment == attachments_.end()) return preview_error<AttachmentFetchResult>("preview_asset_unavailable", "No local content is loaded for this sample attachment.");
        return attachment->second;
    }

    SharedMediaPageResult shared_media_page(const std::string& id, const std::string& kind,
                                           int offset, int limit) override {
        std::lock_guard lock(mutex_);
        const auto* conversation = find_conversation(id);
        if (!conversation) return preview_error<SharedMediaPageResult>("unknown_conversation", "This preview chat does not exist.");
        auto normalized = lower(kind);
        if (normalized == "file") normalized = "files";
        if (normalized == "link") normalized = "links";
        if (normalized == "audio") normalized = "voice";
        if (normalized != "media" && normalized != "files" && normalized != "links" && normalized != "voice") {
            return preview_error<SharedMediaPageResult>("invalid_media_kind", "Choose media, files, links or voice.");
        }
        std::vector<SharedMediaEntry> matches;
        for (auto it = conversation->messages.rbegin(); it != conversation->messages.rend(); ++it) {
            const auto& message = *it;
            if (message.deleted) continue;
            const auto link = preview_link(message.text);
            const bool visual = message.mime_type.starts_with("image/") || message.mime_type.starts_with("video/");
            const bool audio = message.mime_type.starts_with("audio/");
            const bool attachment = !message.attachment_id.empty();
            const bool match = normalized == "links" ? !link.empty() : normalized == "media" ? attachment && visual
                : normalized == "voice" ? attachment && audio : attachment && !visual && !audio;
            if (!match) continue;
            matches.push_back({id, message.message_id, message.sender_user_id, message.text,
                message.created_at_ms, message.attachment_id, message.filename, message.mime_type,
                message.size_bytes, link});
        }
        const auto start = std::min(matches.size(), static_cast<std::size_t>(std::max(0, offset)));
        const auto end = std::min(matches.size(), start + static_cast<std::size_t>(std::clamp(limit, 1, 100)));
        SharedMediaPageResult result;
        result.ok = true;
        result.conversation_id = id;
        result.kind = normalized;
        result.entries.assign(matches.begin() + start, matches.begin() + end);
        result.next_offset = static_cast<int>(end);
        result.has_more = end < matches.size();
        return result;
    }

    MessageResult edit_message(const std::string& id, const std::string& message_id, const std::string& text) override {
        std::lock_guard lock(mutex_);
        auto* message = find_message(id, message_id);
        if (!message || message->deleted) return preview_error<MessageResult>("unknown_message", "The message is not available.");
        if (message->sender_user_id != user_id_) return preview_error<MessageResult>("message_edit_denied", "Only your own preview messages can be edited.");
        if (text.empty()) return preview_error<MessageResult>("empty_message", "Enter a message.");
        message->text = text;
        message->edited = true;
        ++find_conversation(id)->version;
        return message_result(*message);
    }

    AckResult delete_message(const std::string& id, const std::string& message_id) override {
        std::lock_guard lock(mutex_);
        auto* message = find_message(id, message_id);
        if (!message) return preview_error<AckResult>("unknown_message", "The message is not available.");
        message->deleted = true;
        message->text.clear();
        ++find_conversation(id)->version;
        return accepted();
    }

    MessageReactionResult toggle_reaction(const std::string& id, const std::string& message_id, const std::string& emoji) override {
        std::lock_guard lock(mutex_);
        auto* message = find_message(id, message_id);
        if (!message || message->deleted) return preview_error<MessageReactionResult>("unknown_message", "The message is not available.");
        if (emoji.empty()) return preview_error<MessageReactionResult>("reaction_required", "Choose a reaction.");
        auto& choices = reactions_[id + "/" + message_id];
        if (!choices.erase(emoji)) choices.insert(emoji);
        message->reaction_summary.clear();
        for (const auto& choice : choices) {
            if (!message->reaction_summary.empty()) message->reaction_summary += ",";
            message->reaction_summary += choice + ":1";
        }
        ++find_conversation(id)->version;
        MessageReactionResult result;
        result.ok = true;
        result.conversation_id = id;
        result.message_id = message_id;
        result.actor_user_id = user_id_;
        result.emoji = emoji;
        result.reaction_summary = message->reaction_summary;
        return result;
    }

    MessagePinResult set_message_pin(const std::string& id, const std::string& message_id, bool pinned) override {
        std::lock_guard lock(mutex_);
        auto* message = find_message(id, message_id);
        if (!message) return preview_error<MessagePinResult>("unknown_message", "The message is not available.");
        message->pinned = pinned;
        ++find_conversation(id)->version;
        MessagePinResult result;
        result.ok = true;
        result.conversation_id = id;
        result.message_id = message_id;
        result.actor_user_id = user_id_;
        result.pinned = pinned;
        return result;
    }

    AckResult mark_read(const std::string& id, const std::string& message_id) override {
        std::lock_guard lock(mutex_);
        auto* conversation = find_conversation(id);
        if (!conversation || !find_message(id, message_id)) return preview_error<AckResult>("unknown_message", "The message is not available.");
        auto marker = std::find_if(conversation->read_markers.begin(), conversation->read_markers.end(),
            [&](const auto& entry) { return entry.user_id == user_id_; });
        if (marker == conversation->read_markers.end()) conversation->read_markers.push_back({user_id_, message_id});
        else marker->last_read_message_id = message_id;
        return accepted();
    }

    AckResult send_typing_pulse(const std::string& id, bool) override {
        std::lock_guard lock(mutex_);
        return find_conversation(id) ? accepted() : preview_error<AckResult>("unknown_conversation", "Choose a preview chat first.");
    }

    ContactListResult list_contacts() override {
        std::lock_guard lock(mutex_);
        ContactListResult result;
        result.ok = true;
        result.contacts = contacts_;
        return result;
    }

    ContactListResult add_contact(const std::string& id) override {
        std::lock_guard lock(mutex_);
        if (id == user_id_) return preview_error<ContactListResult>("contact_self_not_allowed", "Choose another preview user.");
        const auto users = known_users();
        const auto found = std::find_if(users.begin(), users.end(), [&](const auto& user) { return user.user_id == id; });
        if (found == users.end()) return preview_error<ContactListResult>("unknown_user", "Search for an existing sample user.");
        if (contact_exists(id)) return preview_error<ContactListResult>("contact_already_added", "This user is already in preview contacts.");
        contacts_.push_back(*found);
        return list_contacts();
    }

    ContactListResult remove_contact(const std::string& id) override {
        std::lock_guard lock(mutex_);
        std::erase_if(contacts_, [&](const auto& contact) { return contact.user_id == id; });
        return list_contacts();
    }

    ContactListResult remove_contacts(const std::vector<std::string>& ids) override {
        const auto selected = backend::normalized_contact_selection(ids);
        if (!selected) {
            return preview_error<ContactListResult>("invalid_contact_selection", "Choose valid preview contacts.");
        }
        std::lock_guard lock(mutex_);
        std::erase_if(contacts_, [&](const auto& contact) {
            return std::find(selected->begin(), selected->end(), contact.user_id) != selected->end();
        });
        return list_contacts();
    }

    ContactListResult edit_contact(const std::string& id, const std::string& display) override {
        std::lock_guard lock(mutex_);
        auto contact = std::find_if(contacts_.begin(), contacts_.end(), [&](const auto& entry) { return entry.user_id == id; });
        if (contact == contacts_.end()) return preview_error<ContactListResult>("contact_not_present", "Add this preview user first.");
        if (display.empty()) return preview_error<ContactListResult>("display_name_required", "Enter a contact name.");
        contact->display_name = display;
        return list_contacts();
    }

    ContactShareResult share_contact(const std::string& id) override {
        std::lock_guard lock(mutex_);
        auto contact = std::find_if(contacts_.begin(), contacts_.end(), [&](const auto& entry) { return entry.user_id == id; });
        if (contact == contacts_.end()) return preview_error<ContactShareResult>("contact_not_present", "Add this preview user first.");
        ContactShareResult result;
        result.ok = true;
        result.user_id = id;
        result.display_name = contact->display_name;
        result.username = id == "blake" ? "heyblake" : id;
        result.share_text = contact->display_name + " (@" + result.username + ") [local preview]";
        return result;
    }

    ConversationActionResult create_conversation(const std::vector<std::string>& members, const std::string& title) override {
        std::lock_guard lock(mutex_);
        if (members.empty()) return preview_error<ConversationActionResult>("members_required", "Select at least one sample contact.");
        return create_peer(members, title, "group", {});
    }

    ConversationActionResult create_channel(const std::string& title, const std::string& description) {
        std::lock_guard lock(mutex_);
        return create_peer({}, title, "channel", description);
    }

    bool owns_managed_peer(const SyncedConversation* peer) const {
        return peer && (peer->peer_kind=="group" || peer->peer_kind=="supergroup" || peer->peer_kind=="channel") && creators_.contains(peer->conversation_id) && creators_.at(peer->conversation_id)==user_id_ && std::find(peer->participant_user_ids.begin(),peer->participant_user_ids.end(),user_id_)!=peer->participant_user_ids.end();
    }
    PreviewInviteLink new_invite_link(bool permanent=false) {
        PreviewInviteLink link; link.id="invite_"+instance_id_+"_"+std::to_string(++invite_counter_); link.url="https://preview.invalid/+"+instance_id_+"_"+std::to_string(invite_counter_); link.created_at_ms=preview_now(); link.permanent=permanent; return link;
    }
    PreviewInviteLinkResult save_invite_link(const std::string& id,const std::string& linkId,const std::string& title,long long expires,int limit,bool approval) {
        std::lock_guard lock(mutex_); auto* peer=find_conversation(id);
        if(!owns_managed_peer(peer)) return preview_error<PreviewInviteLinkResult>("admin_required","Only this preview chat's creator can manage invite links.");
        const auto label=QString::fromUtf8(title.data(),static_cast<int>(title.size())).trimmed();
        if(label.size()>32 || limit<0 || limit>200000 || expires<0 || (expires && expires<=preview_now())) return preview_error<PreviewInviteLinkResult>("invalid_invite_link","Choose a future expiry, a name up to 32 characters and a user limit up to 200000.");
        auto& links=invite_links_[id]; PreviewInviteLink* link=nullptr;
        if(!linkId.empty()) { for(auto& value:links) if(value.id==linkId) link=&value; if(!link || link->permanent || link->revoked) return preview_error<PreviewInviteLinkResult>("invalid_invite_link","This link can no longer be edited."); }
        const auto normalized=label.toUtf8().toStdString(); if(approval) limit=0;
        bool changed=false; if(!link) { links.push_back(new_invite_link()); link=&links.back(); changed=true; }
        if(changed || link->title!=normalized || link->expires_at_ms!=expires || link->usage_limit!=limit || link->request_approval!=approval) { link->title=normalized; link->expires_at_ms=expires; link->usage_limit=limit; link->request_approval=approval; ++peer->version; }
        PreviewInviteLinkResult result; result.ok=true; result.link=*link; return result;
    }
    int pending_request_count_locked(const std::string& id) const {
        if(const auto found=join_requests_.find(id);found!=join_requests_.end())
            return static_cast<int>(std::min<std::size_t>(found->second.size(),std::numeric_limits<int>::max()));
        int count=0;
        if(const auto found=invite_links_.find(id);found!=invite_links_.end()) for(const auto& link:found->second)
            count=link.requests>std::numeric_limits<int>::max()-count ? std::numeric_limits<int>::max() : count+link.requests;
        return count;
    }
    void refresh_request_link_counts_locked(const std::string& id) {
        const auto found=join_requests_.find(id); if(found==join_requests_.end()) return;
        for(auto& link:invite_links_[id]) link.requests=static_cast<int>(std::count_if(found->second.begin(),found->second.end(),[&](const auto& request) { return request.invite_link_id==link.id; }));
    }
    bool seed_join_requests(const std::string& id,std::vector<PreviewJoinRequest> requests) {
        std::lock_guard lock(mutex_); const auto* peer=find_conversation(id); if(!owns_managed_peer(peer)) return false;
        std::set<std::string> ids,users;
        for(auto& request:requests) {
            if(request.id.empty() || request.user_id.empty() || request.requested_at_ms<=0
                || request.user_id==user_id_ || !ids.insert(request.id).second || !users.insert(request.user_id).second
                || std::find(peer->participant_user_ids.begin(),peer->participant_user_ids.end(),request.user_id)!=peer->participant_user_ids.end()) return false;
            if(!request.invite_link_id.empty()) {
                const auto& links=invite_links_[id];
                if(std::none_of(links.begin(),links.end(),[&](const auto& link) { return link.id==request.invite_link_id; })) return false;
            }
            const auto name=QString::fromUtf8(request.display_name.data(),static_cast<int>(request.display_name.size())).simplified();
            if(name.size()>128) return false;
            request.display_name=name.toUtf8().toStdString();
        }
        join_requests_[id]=std::move(requests); refresh_request_link_counts_locked(id); return true;
    }
    ConversationActionResult review_join_request(const std::string& id,const std::string& requestId,bool accept) {
        std::lock_guard lock(mutex_); auto* peer=find_conversation(id);
        if(!owns_managed_peer(peer)) return preview_error<ConversationActionResult>("admin_required","Only this chat's creator can manage join requests.");
        auto found=join_requests_.find(id);
        if(found==join_requests_.end()) return preview_error<ConversationActionResult>("requests_unavailable","Join requests are unavailable for this account.");
        auto& requests=found->second; const auto item=std::find_if(requests.begin(),requests.end(),[&](const auto& request) { return request.id==requestId; });
        if(item==requests.end()) return preview_error<ConversationActionResult>("request_not_found","This join request is no longer available.");
        const auto request=*item;
        if(accept && std::find(peer->participant_user_ids.begin(),peer->participant_user_ids.end(),request.user_id)==peer->participant_user_ids.end()) {
            peer->participant_user_ids.push_back(request.user_id); ++peer->version;
            if(const auto links=invite_links_.find(id);links!=invite_links_.end()) for(auto& link:links->second)
                if(link.id==request.invite_link_id && link.usage<std::numeric_limits<int>::max()) ++link.usage;
        }
        requests.erase(item); refresh_request_link_counts_locked(id);
        ConversationActionResult result; result.ok=true; result.conversation=*peer; return result;
    }
    bool seed_invite_activity(const std::string& id,const std::string& linkId,int usage,int requests,long long created,long long expires) {
        std::lock_guard lock(mutex_);
        if(usage<0 || requests<0 || created<0 || expires<0 || !owns_managed_peer(find_conversation(id))) return false;
        const auto found=invite_links_.find(id); if(found==invite_links_.end()) return false;
        for(auto& link:found->second) if(link.id==linkId) { if(link.requests!=requests) join_requests_.erase(id); link.usage=usage; link.requests=requests; link.created_at_ms=created; link.expires_at_ms=expires; return true; }
        return false;
    }
    AckResult revoke_invite_link(const std::string& id,const std::string& linkId) {
        std::lock_guard lock(mutex_); auto* peer=find_conversation(id); if(!owns_managed_peer(peer)) return preview_error<AckResult>("admin_required","Only this preview chat's creator can revoke invite links.");
        auto& links=invite_links_[id]; for(auto& link:links) if(link.id==linkId) { if(link.revoked) return accepted(); const bool permanent=link.permanent; link.revoked=true; if(permanent) links.push_back(new_invite_link(true)); ++peer->version; return accepted(); }
        return preview_error<AckResult>("unknown_invite_link","This invite link is unavailable.");
    }
    AckResult delete_invite_link(const std::string& id,const std::string& linkId) {
        std::lock_guard lock(mutex_); auto* peer=find_conversation(id); if(!owns_managed_peer(peer)) return preview_error<AckResult>("admin_required","Only this preview chat's creator can remove revoked links.");
        auto& links=invite_links_[id];
        if(linkId.empty()) { const auto before=links.size(); std::erase_if(links,[](const auto& link) { return link.revoked; }); if(links.size()!=before) ++peer->version; return accepted(); }
        const auto it=std::find_if(links.begin(),links.end(),[&](const auto& link) { return link.id==linkId; });
        if(it==links.end() || !it->revoked) return preview_error<AckResult>("revoked_link_required","Only revoked links can be removed."); links.erase(it); ++peer->version; return accepted();
    }

    ConversationActionResult set_group_permissions(const std::string& id,PreviewGroupPermissions value) {
        std::lock_guard lock(mutex_); auto* peer=find_conversation(id);
        if(!peer) return preview_error<ConversationActionResult>("unknown_conversation","Choose a preview group first.");
        if((peer->peer_kind!="group" && peer->peer_kind!="supergroup") || !creators_.contains(id) || creators_.at(id)!=user_id_ || std::find(peer->participant_user_ids.begin(),peer->participant_user_ids.end(),user_id_)==peer->participant_user_ids.end()) return preview_error<ConversationActionResult>("admin_required","Only this preview group's creator can change its permissions.");
        const std::set<int> intervals={0,10,30,60,300,900,3600};
        if(value.allowed>0x3fff || !intervals.contains(value.slowmode_seconds)) return preview_error<ConversationActionResult>("invalid_permissions","Choose supported group permissions and slow mode interval.");
        if(!(value.allowed&1u)) value.allowed&=~(1u<<8); // Embed links requires Send messages.
        const auto old=group_permissions_.find(id); const auto previous=old==group_permissions_.end() ? PreviewGroupPermissions{} : old->second;
        if(previous.allowed!=value.allowed || previous.slowmode_seconds!=value.slowmode_seconds) { group_permissions_[id]=value; ++peer->version; }
        return conversation_result(*peer);
    }

    ConversationActionResult edit_peer(const std::string& id,const std::string& title,const std::string& description) {
        std::lock_guard lock(mutex_);
        auto* peer=find_conversation(id);
        if(!peer) return preview_error<ConversationActionResult>("unknown_conversation","Choose a preview chat first.");
        if(!creators_.contains(id) || creators_.at(id)!=user_id_ || std::find(peer->participant_user_ids.begin(),peer->participant_user_ids.end(),user_id_)==peer->participant_user_ids.end())
            return preview_error<ConversationActionResult>("admin_required","Only this preview chat's creator can edit its information.");
        const auto name=QString::fromUtf8(title.data(),static_cast<int>(title.size())).trimmed();
        const auto about=QString::fromUtf8(description.data(),static_cast<int>(description.size()));
        if(name.isEmpty() || name.size()>128 || about.size()>255) return preview_error<ConversationActionResult>("invalid_peer_info","Enter a name up to 128 characters and a description up to 255 characters.");
        const auto normalized=name.toUtf8().toStdString();
        if(peer->title!=normalized || descriptions_[id]!=description) { peer->title=normalized; descriptions_[id]=description; ++peer->version; }
        return conversation_result(*peer);
    }

    ConversationActionResult set_auto_delete(const std::string& id, int seconds) {
        std::lock_guard lock(mutex_);
        if (seconds < 0 || seconds > 365 * 24 * 60 * 60) {
            return preview_error<ConversationActionResult>("invalid_auto_delete_period", "Choose a period from zero through 365 days.");
        }
        auto* conversation = find_conversation(id);
        if (!conversation) return preview_error<ConversationActionResult>("unknown_conversation", "Choose a preview chat first.");
        if(std::find(conversation->participant_user_ids.begin(),conversation->participant_user_ids.end(),user_id_)==conversation->participant_user_ids.end()) return preview_error<ConversationActionResult>("preview_owner_required","You cannot change this chat from this account.");
        const auto current = auto_delete_.find(id);
        const int previous = current == auto_delete_.end() ? 0 : current->second;
        if (previous == seconds) return conversation_result(*conversation);
        auto_delete_[id] = seconds;
        SyncedMessage message;
        message.message_id = "preview_auto_delete_" + instance_id_ + "_" + std::to_string(++message_counter_);
        message.sender_user_id = user_id_;
        message.created_at_ms = preview_now();
        if (seconds == 0) {
            message.text = "[system] You disabled auto-delete";
        } else {
            int count = seconds;
            std::string unit = "second";
            for (const auto& [size, name] : std::vector<std::pair<int, std::string>> {
                    {604800, "week"}, {86400, "day"}, {3600, "hour"}, {60, "minute"}}) {
                if (seconds % size == 0) { count = seconds / size; unit = name; break; }
            }
            message.text = "[system] You set messages to auto-delete in " + std::to_string(count)
                + " " + unit + (count == 1 ? "" : "s");
        }
        conversation->messages.push_back(std::move(message));
        ++conversation->version;
        return conversation_result(*conversation);
    }

    ConversationActionResult add_conversation_participant(const std::string& id, const std::string& user) override {
        std::lock_guard lock(mutex_);
        auto* conversation = find_conversation(id);
        if (!conversation) return preview_error<ConversationActionResult>("unknown_conversation", "Choose a preview chat first.");
        if (user.empty()) return preview_error<ConversationActionResult>("unknown_user", "Choose a sample member.");
        if (std::find(conversation->participant_user_ids.begin(), conversation->participant_user_ids.end(), user) == conversation->participant_user_ids.end()) {
            conversation->participant_user_ids.push_back(user);
            ++conversation->version;
        }
        return conversation_result(*conversation);
    }

    ConversationActionResult remove_conversation_participant(const std::string& id, const std::string& user) override {
        std::lock_guard lock(mutex_);
        auto* conversation = find_conversation(id);
        if (!conversation) return preview_error<ConversationActionResult>("unknown_conversation", "Choose a preview chat first.");
        std::erase(conversation->participant_user_ids, user);
        ++conversation->version;
        return conversation_result(*conversation);
    }

    ConversationActionResult leave_conversation(const std::string& id, bool confirmed) override {
        std::lock_guard lock(mutex_);
        if (!confirmed) return preview_error<ConversationActionResult>("leave_confirmation_required", "Confirm leaving this sample chat.");
        const auto* conversation = find_conversation(id);
        if (!conversation) return preview_error<ConversationActionResult>("unknown_conversation", "This preview chat does not exist.");
        auto result = conversation_result(*conversation);
        std::erase(result.conversation.participant_user_ids, user_id_);
        std::erase_if(conversations_, [&](const auto& entry) { return entry.conversation_id == id; });
        return result;
    }

    int default_history_ttl() const { std::lock_guard lock(mutex_); return default_history_ttl_; }
    AckResult set_default_history_ttl(int seconds) {
        std::lock_guard lock(mutex_);
        if(seconds<0 || seconds>365*86400) return preview_error<AckResult>("invalid_auto_delete_period","Choose a period from zero through365days.");
        default_history_ttl_=seconds; return accepted();
    }
    AckResult apply_default_history_ttl(const std::vector<std::string>& ids) {
        std::lock_guard lock(mutex_);
        if(ids.empty()) return preview_error<AckResult>("peers_required","Choose at least one chat.");
        for(const auto& id:ids) {
            const auto* peer=find_conversation(id);
            if(!peer || id==user_id_ || std::find(peer->participant_user_ids.begin(),peer->participant_user_ids.end(),user_id_)==peer->participant_user_ids.end() || !details(id).can_manage_ttl.value_or(false)) return preview_error<AckResult>("ttl_not_allowed","Sorry, you can't set a self-destruct timer in this chat.");
        }
        for(const auto& id:std::set<std::string>(ids.begin(),ids.end())) (void)set_auto_delete(id,default_history_ttl_);
        return accepted();
    }

    AckResult remove_history(const std::string& id,bool delete_chat,bool revoke_for_other) {
        std::lock_guard lock(mutex_);
        if(revoke_for_other) return preview_error<AckResult>("preview_revoke_unavailable","Deleting for both participants isn't available yet.");
        auto* conversation=find_conversation(id);
        if(!conversation && id==user_id_) {
            if(delete_chat) return accepted();
            SyncedConversation saved; saved.conversation_id=id; saved.title="Saved Messages"; saved.peer_kind="user"; saved.participant_user_ids={user_id_}; saved.version=1; saved.full_snapshot=true;
            conversations_.push_back(std::move(saved)); conversation=&conversations_.back();
        }
        if(!conversation) return preview_error<AckResult>("unknown_conversation","This preview chat does not exist.");
        if(std::find(conversation->participant_user_ids.begin(),conversation->participant_user_ids.end(),user_id_)==conversation->participant_user_ids.end()) return preview_error<AckResult>("preview_owner_required","You cannot change this chat from this account.");
        if(delete_chat) { std::erase_if(conversations_,[&](const auto& entry) { return entry.conversation_id==id; }); drafts_.erase(id); }
        else { conversation->messages.clear(); conversation->read_markers.clear(); conversation->changes.clear(); conversation->next_before_message_id.clear(); conversation->has_more=false; conversation->full_snapshot=true; ++conversation->version; }
        return accepted();
    }

    AckResult report_conversation(const std::string& id, const std::string& reason, const std::string& comment) override {
        std::lock_guard lock(mutex_);
        report_attempts_.push_back({id,reason,comment,find_conversation(id)!=nullptr && !reason.empty()});
        if (!find_conversation(id)) return preview_error<AckResult>("unknown_conversation", "This preview chat does not exist.");
        if (reason.empty()) return preview_error<AckResult>("report_reason_required", "Select a report reason.");
        reports_.insert(id);
        return accepted();
    }

    AccountSettingsResult account_settings_get() override { std::lock_guard lock(mutex_); return settings_; }

    AccountSettingsResult account_settings_update(bool notifications, bool preview, const std::string& groups,
        const std::string& phone, bool two_step, bool passcode, const std::string& proxy,
        const std::string& host, int port, const std::string& secret) override {
        std::lock_guard lock(mutex_);
        settings_.notifications_enabled = notifications;
        settings_.message_preview_enabled = preview;
        settings_.who_can_add_to_groups = groups;
        settings_.phone_number_visibility = phone;
        own_qr_.phone_privacy=phone=="nobody"?std::optional(PreviewQrPrivacy::Nobody):phone=="contacts"?std::optional(PreviewQrPrivacy::Contacts):phone=="everybody"?std::optional(PreviewQrPrivacy::Everyone):std::nullopt;
        settings_.two_step_verification_enabled = two_step;
        settings_.passcode_lock_enabled = passcode;
        settings_.proxy_mode = proxy;
        settings_.proxy_host = host;
        settings_.proxy_port = port;
        settings_.proxy_secret = secret;
        return settings_;
    }

    AccountFeaturesResult account_features_get() override { std::lock_guard lock(mutex_); return features_; }

    AccountFeaturesResult account_features_update(const std::string& emoji, const std::string& story_title,
        const std::string&, const std::string& gift_title, const std::string& recipient) override {
        std::lock_guard lock(mutex_);
        if (!gift_title.empty() && (recipient.empty() || features_.gifts_available == 0)) {
            return preview_error<AccountFeaturesResult>("gift_unavailable", "Choose a sample recipient with a preview gift available.");
        }
        if (!emoji.empty()) features_.emoji_status = emoji;
        if (!story_title.empty()) { features_.last_story_title = story_title; ++features_.stories_count; }
        if (!gift_title.empty()) { features_.last_gift_title = gift_title; --features_.gifts_available; }
        return features_;
    }

    DeviceListResult list_devices() override { std::lock_guard lock(mutex_); DeviceListResult result; result.ok = true; result.devices = devices_; return result; }

    DeviceListResult revoke_device(const std::string& id) override {
        std::lock_guard lock(mutex_);
        if (id == current_device_id_) return preview_error<DeviceListResult>("current_device_revoke_denied", "The current preview device cannot be revoked.");
        std::erase_if(devices_, [&](const auto& device) { return device.device_id == id; });
        return list_devices();
    }

    DeviceListResult update_device_trust(const std::string& id, bool trusted) override {
        std::lock_guard lock(mutex_);
        for (auto& device : devices_) if (device.device_id == id) device.trusted = trusted;
        return list_devices();
    }

    PresenceResult presence_query(const std::vector<std::string>& users) override {
        std::lock_guard lock(mutex_);
        PresenceResult result;
        result.ok = true;
        for (const auto& id : users) result.users.push_back({id, id == user_id_ || id == "blake" || id == "charlie", preview_now() - 180000});
        return result;
    }

    AckResult heartbeat_ping() override { return accepted(); }
    AccountExportResult account_export() override {
        std::lock_guard lock(mutex_);
        AccountExportResult result;
        result.ok = true;
        result.user_id = user_id_;
        result.exported_at_ms = preview_now();
        result.devices = static_cast<int>(devices_.size());
        result.sessions = connected_ ? 1 : 0;
        result.contacts = static_cast<int>(contacts_.size());
        for (const auto& conversation : conversations_) {
            result.authored_messages += static_cast<int>(std::count_if(conversation.messages.begin(), conversation.messages.end(),
                [&](const auto& message) { return message.sender_user_id == user_id_; }));
        }
        return result;
    }
    AckResult block_user(const std::string& id) override { std::lock_guard lock(mutex_); blocked_.insert(id); return accepted(); }
    AckResult unblock_user(const std::string& id) override { std::lock_guard lock(mutex_); blocked_.erase(id); return accepted(); }

    std::vector<PreviewReportAttempt> report_attempts() const { std::lock_guard lock(mutex_); return report_attempts_; }
    std::vector<ContactEntry> blocked_users() const {
        std::lock_guard lock(mutex_);
        std::vector<ContactEntry> result;
        const auto known = known_users();
        for (const auto& id : blocked_) {
            const auto contact = std::find_if(contacts_.begin(), contacts_.end(), [&](const auto& entry) { return entry.user_id == id; });
            if (contact != contacts_.end()) { result.push_back(*contact); continue; }
            const auto user = std::find_if(known.begin(), known.end(), [&](const auto& entry) { return entry.user_id == id; });
            result.push_back(user != known.end() ? *user : ContactEntry{id, id, false});
        }
        return result;
    }
    AckResult save_draft(const std::string& id, const std::string& text, const std::string&) override {
        std::lock_guard lock(mutex_); drafts_[id] = text; return accepted();
    }
    AckResult clear_draft(const std::string& id) override { std::lock_guard lock(mutex_); drafts_.erase(id); return accepted(); }

    AckResult set_conversation_pinned(const std::string& id, bool pinned) override {
        std::lock_guard lock(mutex_); auto* conversation = find_conversation(id);
        if (!conversation) return preview_error<AckResult>("unknown_conversation", "Choose a preview chat first.");
        conversation->pinned = pinned; ++conversation->version; return accepted();
    }
    AckResult set_conversation_archived(const std::string& id, bool archived) override {
        std::lock_guard lock(mutex_); auto* conversation = find_conversation(id);
        if (!conversation) return preview_error<AckResult>("unknown_conversation", "Choose a preview chat first.");
        conversation->archived = archived; ++conversation->version; return accepted();
    }
    AckResult set_conversation_mute(const std::string& id, long long muted_until) override {
        std::lock_guard lock(mutex_); auto* conversation = find_conversation(id);
        if (!conversation) return preview_error<AckResult>("unknown_conversation", "Choose a preview chat first.");
        conversation->muted_until_ms = muted_until; ++conversation->version; return accepted();
    }

    AckResult set_sharing_disabled(const std::string& id,bool disabled,bool byPeer) {
        std::lock_guard lock(mutex_); const auto current=details(id);
        if(!current.sharing_disabled.has_value()) return preview_error<AckResult>("sharing_not_allowed","Choose a private preview chat with another participant.");
        if(disabled && !byPeer && !features_.premium) return preview_error<AckResult>("premium_required","Premium is required to disable sharing.");
        if(!disabled && current.sharing_disabled_by_peer) { sharing_requests_.insert(id); return accepted(); }
        sharing_disabled_[id]=disabled; if(disabled && byPeer) sharing_disabled_by_peer_.insert(id); else sharing_disabled_by_peer_.erase(id);
        sharing_requests_.erase(id); return accepted();
    }


    std::optional<PreviewQrShareCapabilities> qr_share_capabilities(const std::string& recipient)const {
        std::lock_guard lock(mutex_);const auto* peer=find_conversation(recipient);const bool self=recipient==user_id_;if(!peer&&!self)return std::nullopt;
        const auto metadata=details(recipient);PreviewQrShareCapabilities value;
        if(const auto seeded=qr_share_capabilities_.find(recipient);seeded!=qr_share_capabilities_.end())value=seeded->second;
        const bool blocked=blocked_.contains(recipient)||blocked_.contains(metadata.user_id);
        const bool permitted=self||(peer&&metadata.can_send.value_or(false)&&peer->peer_kind!="service"&&!blocked);
        value.can_send_photos=value.can_send_photos&&permitted;value.can_send_text=value.can_send_text&&permitted;
        if(peer&&(peer->peer_kind=="group"||peer->peer_kind=="supergroup")&&!metadata.is_creator.value_or(false)){
            if(const auto permissions=group_permissions_.find(recipient);permissions!=group_permissions_.end()){
                value.can_send_text=value.can_send_text&&(permissions->second.allowed&1u);
                value.can_send_photos=value.can_send_photos&&(permissions->second.allowed&2u);
            }
        }
        value.message_price=std::max(0,value.message_price);return value;
    }
    bool seed_qr_share_capabilities(const std::string& actor,const std::string& recipient,PreviewQrShareCapabilities value){
        std::lock_guard lock(mutex_);if(actor!=user_id_||(!find_conversation(recipient)&&recipient!=user_id_))return false;qr_share_capabilities_[recipient]=value;return true;
    }
    bool plan_qr_image_share(const std::string& recipient,std::string error,std::string message){
        std::lock_guard lock(mutex_);if(!find_conversation(recipient)&&recipient!=user_id_)return false;qr_image_errors_[recipient]={std::move(error),std::move(message)};return true;
    }
    PreviewQrImageShareResult send_qr_image(const std::string& actor,const std::string& recipient,const std::string& caption,const std::string& comment,const std::string& png,PreviewQrShareOptions options){
        std::lock_guard lock(mutex_);const auto cap=qr_share_capabilities(recipient);
        if(actor!=user_id_)return preview_error<PreviewQrImageShareResult>("stale_actor","This preview account has changed.");
        if(!cap||!cap->can_send_photos||(!comment.empty()&&!cap->can_send_text))return preview_error<PreviewQrImageShareResult>("photo_send_forbidden","You can't send this photo or comment to this chat.");
        if(cap->message_price>0)return preview_error<PreviewQrImageShareResult>("paid_send_unavailable","Paid photo sharing isn't available for this account yet.");
        if((options.when_online&&!cap->can_schedule_until_online)||(options.when_online&&options.scheduled_at_ms)||options.scheduled_at_ms<0||(options.scheduled_at_ms>0&&options.scheduled_at_ms<=preview_now()))return preview_error<PreviewQrImageShareResult>("send_options_unavailable","These photo sending options are unavailable.");
        if(png.size()<8||png.compare(0,8,std::string("\x89PNG\r\n\x1a\n",8))||png.size()>25u*1024u*1024u)return preview_error<PreviewQrImageShareResult>("invalid_qr_image","The QR image couldn't be prepared.");
        if(const auto failed=qr_image_errors_.find(recipient);failed!=qr_image_errors_.end()){
            auto error=std::move(failed->second);qr_image_errors_.erase(failed);if(!error.first.empty())return preview_error<PreviewQrImageShareResult>(error.first,error.second);
        }
        // The isolated preview validates before mutation. This is not a
        // transaction guarantee for an eventual remote photo provider.
        if(recipient==user_id_&&!find_conversation(recipient)){SyncedConversation saved;saved.conversation_id=user_id_;saved.title="Saved Messages";saved.peer_kind="user";saved.participant_user_ids={user_id_};conversations_.push_back(std::move(saved));}
        PreviewQrImageShareResult result;const auto when=options.when_online?kPreviewQrUntilOnlineMs:options.scheduled_at_ms;
        if(!comment.empty()){const auto sent=send_message(recipient,comment,options.silent,when);if(!sent.ok)return preview_error<PreviewQrImageShareResult>(sent.error_code,sent.error_message);result.comment_message_id=sent.message_id;}
        const auto image=send_attachment(recipient,caption,"qr-code.png","image/png",png);
        if(!image.ok)return preview_error<PreviewQrImageShareResult>(image.error_code,image.error_message);
        auto* message=find_message(recipient,image.message_id);message->silent=options.silent;message->scheduled_at_ms=when;message->scheduled=when>preview_now();
        result.ok=true;result.image_message_id=image.message_id;return result;
    }
    bool business_templates_available()const{std::lock_guard lock(mutex_);return business_templates_available_;}
    bool configure_business_templates(bool available,std::optional<bool> premium){std::lock_guard lock(mutex_);business_templates_available_=available;business_template_premium_=premium;return true;}
    std::optional<PreviewBusinessChatLinksSnapshot> business_chat_links(const std::string& actor)const {
        std::lock_guard lock(mutex_); if(!business_links_available_ || actor!=user_id_) return std::nullopt;
        PreviewBusinessChatLinksSnapshot result; result.actor=user_id_; result.account_scope=business_links_scope_; result.revision=business_links_revision_; result.premium=business_links_premium_.value_or(features_.premium); result.limit=business_links_limit_;
        result.personal_links={QString("https://preview.invalid/user/")+QString::fromLatin1(QUrl::toPercentEncoding(QString::fromStdString(user_id_)))}; result.links=business_links_; return result;
    }
    PreviewBusinessChatLinkResult mutate_business_chat_link(const PreviewBusinessChatLinksSnapshot& expected,PreviewBusinessChatLinkMutation request) {
        std::lock_guard lock(mutex_); PreviewBusinessChatLinkResult result;
        const auto reject=[&](const char* code,const std::string& message,bool snapshot=true) { result.ack.error_code=code; result.ack.error_message=message; if(snapshot && expected.actor==user_id_ && expected.account_scope==business_links_scope_) result.snapshot=business_chat_links(user_id_); return result; };
        if(!business_links_available_) return reject("business_links_unavailable","Chat links are unavailable for this account.",false);
        if(expected.actor!=user_id_ || expected.account_scope!=business_links_scope_) return reject("business_links_context_changed","This link belongs to another account context.",false);
        if(expected.revision!=business_links_revision_) return reject("business_links_conflict","Chat links changed. Review your draft and try again.");
        const auto index=std::find_if(business_links_.begin(),business_links_.end(),[&](const auto& link) { return link.id==request.id; });
        if(request.operation==PreviewBusinessChatLinkOperation::Create) {
            if(!request.id.empty()) return reject("business_links_invalid","New links cannot reuse an identifier.");
            if(!business_links_premium_.value_or(features_.premium)) return reject("premium_required","Premium is required to create chat links.");
            if(int(business_links_.size())>=business_links_limit_) return reject("business_links_limit","The chat link limit has been reached.");
        } else if(request.operation==PreviewBusinessChatLinkOperation::Update || request.operation==PreviewBusinessChatLinkOperation::Delete) {
            if(request.id.empty() || index==business_links_.end()) return reject("business_link_missing","This chat link was deleted.");
        } else return reject("business_links_invalid","Invalid chat link action.");
        if(request.operation!=PreviewBusinessChatLinkOperation::Delete && (request.message.text.size()>4096 || !valid_rich_body_bounds(request.message))) return reject("business_link_text_invalid","The preset message has invalid text or formatting.");
        if(!business_links_error_.empty()) { const auto message=std::exchange(business_links_error_,{}); return reject("business_links_failed",message); }
        if(request.operation==PreviewBusinessChatLinkOperation::Create) {
            PreviewBusinessChatLink link; do { link.id="preview-link-"+std::to_string(++business_links_serial_); } while(std::any_of(business_links_.begin(),business_links_.end(),[&](const auto& value) { return value.id==link.id; }));
            link.url="https://preview.invalid/business/"+business_links_scope_+"/"+link.id; link.title=request.title.trimmed(); link.message=std::move(request.message); result.changed_id=link.id; business_links_.insert(business_links_.begin(),std::move(link));
        } else if(request.operation==PreviewBusinessChatLinkOperation::Update) { index->title=request.title.trimmed(); index->message=std::move(request.message); result.changed_id=index->id; }
        else { result.changed_id=index->id; business_links_.erase(index); }
        ++business_links_revision_; result.ack.ok=true; result.snapshot=business_chat_links(user_id_); return result;
    }
    bool configure_business_chat_links(bool available,std::optional<bool> premium,int limit) { std::lock_guard lock(mutex_); if(limit < -1 || limit>10000) return false; business_links_available_=available; business_links_premium_=premium; if(limit>=0) business_links_limit_=limit; ++business_links_revision_; return true; }
    bool plan_business_chat_link_error(std::string error) { std::lock_guard lock(mutex_); business_links_error_=std::move(error); return true; }
    bool seed_business_chat_links(const std::string& actor,std::vector<PreviewBusinessChatLink> values) {
        std::lock_guard lock(mutex_); if(actor!=user_id_ || int(values.size())>business_links_limit_) return false; std::set<std::string> ids;
        for(const auto& value:values) { const QUrl url(QString::fromStdString(value.url)); if(value.id.empty() || !ids.insert(value.id).second || value.clicks<0 || value.message.text.size()>4096 || !valid_rich_body_bounds(value.message) || !url.isValid() || url.scheme()!="https" || url.host()!="preview.invalid") return false; }
        business_links_=std::move(values); ++business_links_revision_; return true;
    }

    bool template_premium()const{return business_template_premium_.value_or(features_.premium);}
    PreviewBusinessTemplateSnapshot template_snapshot(const PreviewBusinessTemplateSnapshot& value)const{
        auto result=value;result.premium=template_premium();result.max_text_length=result.premium?8192:4096;return result;
    }
    bool bind_template_scope(const std::string& actor,const std::string& scope){
        if(actor!=user_id_||scope.empty())return false;
        if(business_template_scope_.empty())business_template_scope_=scope;
        return scope==business_template_scope_;
    }
    std::optional<std::vector<PreviewBusinessTemplateSnapshot>> business_templates(const std::string& actor,const std::string& scope){
        std::lock_guard lock(mutex_);if(!business_templates_available_||!bind_template_scope(actor,scope))return std::nullopt;
        std::vector<PreviewBusinessTemplateSnapshot> result;for(const auto& id:business_template_order_)result.push_back(template_snapshot(business_templates_.at(id)));return result;
    }
    PreviewBusinessTemplateResult open_business_template(const std::string& actor,const std::string& scope,const std::string& id,const QString& name){
        std::lock_guard lock(mutex_);
        if(!business_templates_available_)return template_error("template_provider_unavailable","Template messages are unavailable on this server.");
        if(id.empty()||!nativeBusinessShortcutNameValid(name))return template_error("template_invalid","Invalid template name or identifier.");
        if(!bind_template_scope(actor,scope))return template_error("template_context_changed","This template is unavailable in this account context.");
        if(deleted_business_templates_.contains(id))return template_error("template_deleted","This Quick Reply has been deleted.");
        auto found=business_templates_.find(id);
        if(found==business_templates_.end()){
            for(const auto& [key,value]:business_templates_)if(value.name==name)return template_error("shortcut_occupied","This shortcut name is already in use.");
            PreviewBusinessTemplateSnapshot value;value.actor=user_id_;value.account_scope=scope;value.id=id;value.name=name;value.revision=++business_template_revision_;
            found=business_templates_.emplace(id,std::move(value)).first;business_template_order_.push_back(id);
        }
        PreviewBusinessTemplateResult result;result.ack.ok=true;result.snapshot=template_snapshot(found->second);return result;
    }
    bool seed_business_template(const std::string& actor,PreviewBusinessTemplateSnapshot value){
        std::lock_guard lock(mutex_);
        if(actor!=user_id_||value.actor!=actor||value.account_scope.empty()||value.id.empty()||value.message_limit<0||!nativeBusinessShortcutNameValid(value.name))return false;
        if(!business_template_scope_.empty()&&value.account_scope!=business_template_scope_)return false;
        std::set<std::string> ids;for(const auto& message:value.messages)if(message.id.empty()||!ids.insert(message.id).second||!valid_template_body(message.body))return false;
        for(const auto& [id,other]:business_templates_)if(id!=value.id&&other.name==value.name)return false;
        business_template_scope_=value.account_scope;const auto id=value.id;value.revision=++business_template_revision_;
        if(!business_templates_.contains(id))business_template_order_.push_back(id);deleted_business_templates_.erase(id);business_templates_[id]=std::move(value);return true;
    }
    bool fail_next_business_template(const std::string& actor,const std::string& scope,const std::string& error){
        std::lock_guard lock(mutex_);if(actor!=user_id_||scope.empty()||scope!=business_template_scope_)return false;next_business_template_error_=error;return true;
    }
    PreviewBusinessTemplateResult mutate_business_template(const std::string& actor,const std::string& scope,const std::string& id,unsigned long long revision,PreviewBusinessTemplateMutation request){
        std::lock_guard lock(mutex_);
        if(!business_templates_available_)return template_error("template_provider_unavailable","Template messages are unavailable on this server.");
        if(actor!=user_id_||scope.empty()||scope!=business_template_scope_)return template_error("template_context_changed","This template is unavailable in this account context.");
        const auto found=business_templates_.find(id);if(found==business_templates_.end())return template_error("template_deleted","This Quick Reply is no longer available.");
        if(revision!=found->second.revision)return template_error("template_changed","This Quick Reply changed. Open it again before editing.");
        if(!next_business_template_error_.empty()){const auto error=std::exchange(next_business_template_error_,{});return template_error(error,error);}
        using Op=PreviewBusinessTemplateOperation;
        if((request.operation==Op::Append||request.operation==Op::Rename)&&!template_premium())return template_error("premium_required","Telegram Premium is required for this action.");
        auto next=found->second;
        if(request.operation==Op::Append||request.operation==Op::Edit){
            if(!valid_template_body(request.body))return template_error("template_text_invalid","This message has invalid text or formatting.");
            if(request.body.text.size()>(template_premium()?8192:4096))return template_error("message_too_long","This message is too long.");
        }
        if(request.operation==Op::Append){
            if(next.messages.size()>=static_cast<std::size_t>(next.message_limit))return template_error("template_limit_reached","This Quick Reply has reached its message limit.");
            const auto count=std::count_if(business_templates_.begin(),business_templates_.end(),[](const auto& pair){return !pair.second.messages.empty();});
            if(next.messages.empty()&&count>=100)return template_error("shortcut_limit_reached","The Quick Reply limit has been reached.");
            std::string messageId;do{messageId="preview-template-message-"+std::to_string(++business_template_message_serial_);}while(std::any_of(next.messages.begin(),next.messages.end(),[&](const auto& message){return message.id==messageId;}));
            next.messages.push_back({std::move(messageId),std::move(request.body)});
        }else if(request.operation==Op::Edit||request.operation==Op::DeleteMessage){
            const auto message=std::find_if(next.messages.begin(),next.messages.end(),[&](const auto& value){return value.id==request.message_id;});
            if(message==next.messages.end())return template_error("template_message_deleted","This message is no longer available.");
            if(request.operation==Op::Edit)message->body=std::move(request.body);else next.messages.erase(message);
        }else if(request.operation==Op::DeleteMessages){
            std::set<std::string> ids;
            for(const auto& messageId:request.message_ids){
                if(messageId.empty()||!ids.insert(messageId).second)return template_error("template_selection_invalid","Invalid message selection.");
                if(std::none_of(next.messages.begin(),next.messages.end(),[&](const auto& message){return message.id==messageId;}))return template_error("template_message_deleted","This message is no longer available.");
            }
            if(ids.empty())return template_error("template_selection_invalid","No messages are selected.");
            std::erase_if(next.messages,[&](const auto& message){return ids.contains(message.id);});
        }else if(request.operation==Op::Rename){
            if(!nativeBusinessShortcutNameValid(request.name))return template_error("template_name_invalid","Invalid shortcut name.");
            for(const auto& [otherId,other]:business_templates_)if(otherId!=id&&other.name==request.name)return template_error("shortcut_occupied","This shortcut name is already in use.");
            next.name=std::move(request.name);
        }else if(request.operation==Op::DeleteShortcut){
            business_templates_.erase(found);deleted_business_templates_.insert(id);std::erase(business_template_order_,id);++business_template_revision_;
            PreviewBusinessTemplateResult result;result.ack.ok=true;result.deleted_id=id;return result;
        }else return template_error("template_operation_invalid","This action is unavailable.");
        next.revision=++business_template_revision_;found->second=std::move(next);PreviewBusinessTemplateResult result;result.ack.ok=true;result.snapshot=template_snapshot(found->second);return result;
    }

    std::optional<PreviewOwnPhotosMetadata> own_photos_metadata(const std::string& actor,const std::string& scope)const {std::lock_guard lock(mutex_);if(actor!=user_id_||(!own_photos_.account_scope.empty()&&scope!=own_photos_.account_scope))return std::nullopt;return own_photos_;}
    bool seed_own_photos(const std::string& actor,PreviewOwnPhotosMetadata value){
        std::lock_guard lock(mutex_);if(actor!=user_id_)return false;
        if(!value.photos.empty()&&value.account_scope.empty())return false;
        if(value.photos.size()>static_cast<std::size_t>(std::numeric_limits<int>::max()))return false;
        if((value.full_count&&*value.full_count<0)||(value.skipped_before&&*value.skipped_before<0))return false;
        if(value.full_count&&value.photos.size()>static_cast<std::size_t>(*value.full_count))return false;
        if(value.full_count&&value.skipped_before&&static_cast<unsigned long long>(*value.skipped_before)+value.photos.size()>static_cast<unsigned long long>(*value.full_count))return false;
        std::set<std::string> ids;
        for(auto& photo:value.photos){if(photo.id.empty()||!ids.insert(photo.id).second)return false;photo.delay_ms=std::clamp(photo.delay_ms,0,5000);}
        if((!value.current_id.empty()&&!ids.contains(value.current_id))||(!value.photos.empty()&&value.current_id.empty()))return false;
        value.revision=own_photos_.revision+1;own_photos_=std::move(value);return true;
    }
    AckResult change_own_photo(const std::string& actor,const std::string& scope,const std::string& id,unsigned long long revision,PreviewOwnPhotoOperation operation){
        std::lock_guard lock(mutex_);
        const auto reject=[&](const std::string& code,const std::string& message){own_photo_attempts_.push_back({id,operation,false});return preview_error<AckResult>(code,message);};
        if(actor!=user_id_)return reject("photo_actor_mismatch","This photo is unavailable for this account.");
        if(scope!=own_photos_.account_scope)return reject("photo_scope_mismatch","This photo is unavailable in this account context.");
        if(revision!=own_photos_.revision)return reject("photo_changed","This photo collection has changed. Open it again.");
        auto photo=std::find_if(own_photos_.photos.begin(),own_photos_.photos.end(),[&](const auto& value){return value.id==id;});
        if(photo==own_photos_.photos.end())return reject("photo_unavailable","This photo is no longer available.");
        if(operation==PreviewOwnPhotoOperation::SetMain){
            if(!own_photos_.can_set_main||id==own_photos_.current_id)return reject("photo_set_main_unavailable","Setting this photo as main is unavailable.");
            own_photos_.current_id=id; // Preserve provider order, as source storage replacement does.
        }else if(operation==PreviewOwnPhotoOperation::Delete){
            if(!own_photos_.can_delete||!own_photos_.full_count||!own_photos_.skipped_before)return reject("photo_delete_unavailable","Deleting this photo is unavailable.");
            own_photos_.photos.erase(photo);--*own_photos_.full_count;
            if(own_photos_.current_id==id)own_photos_.current_id=own_photos_.photos.empty()?std::string():own_photos_.photos.front().id;
        }else return reject("photo_operation_unavailable","This photo action is unavailable.");
        ++own_photos_.revision;own_photo_attempts_.push_back({id,operation,true});AckResult result;result.ok=true;return result;
    }
    std::vector<PreviewOwnPhotoAttempt> own_photo_attempts()const{std::lock_guard lock(mutex_);return own_photo_attempts_;}
    std::optional<PreviewOwnStoriesEmptyMetadata> own_stories_empty_metadata(const std::string& actor,const std::string& scope)const {std::lock_guard lock(mutex_);if(actor!=user_id_||((own_stories_empty_.state==PreviewOwnStoriesEmptyState::KnownPhotos||own_stories_empty_.archive_count.has_value()||own_stories_empty_.current.has_value()||own_stories_empty_.albums.has_value()||own_stories_empty_.grid.has_value())&&scope!=own_stories_empty_.account_scope))return std::nullopt;return own_stories_empty_;}
    bool seed_own_stories_empty(const std::string& actor,PreviewOwnStoriesEmptyMetadata value){
        std::lock_guard lock(mutex_);if(actor!=user_id_)return false;
        if(!valid_story_albums(value.albums)||!valid_story_grid(value)||(value.albums&&value.account_scope.empty()))return false;
        const auto archived=std::count_if(value.photos.begin(),value.photos.end(),[](const auto& photo){return photo.in_archive;});
        if(value.archive_count&&(*value.archive_count<0||*value.archive_count<archived||value.account_scope.empty()))return false;
        if(value.current){
            if(value.account_scope.empty())return false;std::vector<std::string> ids;
            for(const auto& id:value.current->ids){if(id.empty()||std::find(ids.begin(),ids.end(),id)!=ids.end())return false;ids.push_back(id);}
            if(!value.current->first_unread_id.empty()&&std::find(ids.begin(),ids.end(),value.current->first_unread_id)==ids.end())return false;
        }
        if(value.state==PreviewOwnStoriesEmptyState::KnownPhotos){
            if(value.account_scope.empty()||value.photos.empty())return false;
            std::vector<std::string> ids;for(const auto& photo:value.photos){if((photo.video&&(!photo.video_duration_seconds||photo.posted_at_ms<=0||!photo.image.isNull()||!native_valid_story_video(*photo.video)))||(photo.video_can_be_played&&!photo.video_duration_seconds)||(photo.video_duration_seconds&&*photo.video_duration_seconds<0)||photo.id.empty()||photo.thumbnail.isNull()||!valid_story_media(photo.media_state,photo.download_progress)||!valid_story_views(photo.viewers)||((!photo.image.isNull()||photo.media_state!=PreviewStoryMediaState::ThumbnailOnly)&&photo.posted_at_ms<=0)||(photo.views&&*photo.views<0)||std::find(ids.begin(),ids.end(),photo.id)!=ids.end())return false;ids.push_back(photo.id);}
        }else if((value.state!=PreviewOwnStoriesEmptyState::Loading&&value.state!=PreviewOwnStoriesEmptyState::KnownEmpty)||!value.photos.empty())return false;
        value.delay_ms=std::clamp(value.delay_ms,0,5000);value.revision=own_stories_empty_.revision+1;value.media_revision=own_stories_empty_.media_revision+1;value.views_revision=own_stories_empty_.views_revision+1;own_stories_empty_=std::move(value);return true;
    }
    AckResult update_own_story_media(const std::string& actor,const std::string& scope,const std::string& id,unsigned long long contentRevision,QImage image,PreviewStoryMediaState state,std::optional<double> progress){
        std::lock_guard lock(mutex_);const auto photo=std::find_if(own_stories_empty_.photos.begin(),own_stories_empty_.photos.end(),[&](const auto& item){return item.id==id;});
        if(actor!=user_id_||scope.empty()||scope!=own_stories_empty_.account_scope||contentRevision!=own_stories_empty_.revision||photo==own_stories_empty_.photos.end())return preview_error<AckResult>("story_media_unavailable","This story is no longer available for this account.");
        if(photo->video&&!image.isNull())return preview_error<AckResult>("story_media_invalid","Video frames belong to the decoder, not the photo download snapshot.");
        if(!valid_story_media(state,progress)||photo->posted_at_ms<=0||(image.isNull()&&state==PreviewStoryMediaState::ThumbnailOnly))return preview_error<AckResult>("story_media_invalid","Invalid story media snapshot.");
        if(!photo->image.isNull()&&(image.isNull()||image!=photo->image))return preview_error<AckResult>("story_media_stale","Decoded story pixels cannot be replaced by a download update.");
        if(photo->image!=image||photo->media_state!=state||photo->download_progress!=progress){photo->image=std::move(image);photo->media_state=state;photo->download_progress=progress;++own_stories_empty_.media_revision;}
        AckResult result;result.ok=true;return result;
    }
    AckResult update_own_story_views(const std::string& actor,const std::string& scope,const std::string& id,unsigned long long contentRevision,unsigned long long viewsRevision,int views,PreviewStoryViewsSnapshot snapshot){
        std::lock_guard lock(mutex_);const auto photo=std::find_if(own_stories_empty_.photos.begin(),own_stories_empty_.photos.end(),[&](const auto& item){return item.id==id;});
        if(actor!=user_id_||scope.empty()||scope!=own_stories_empty_.account_scope||contentRevision!=own_stories_empty_.revision||viewsRevision!=own_stories_empty_.views_revision||photo==own_stories_empty_.photos.end())return preview_error<AckResult>("story_views_unavailable","These story views are no longer available for this account.");
        if(views<0||!valid_story_views(snapshot))return preview_error<AckResult>("story_views_invalid","Invalid story views snapshot.");
        snapshot.revision=photo->viewers?photo->viewers->revision:0;
        if(!photo->viewers||*photo->viewers!=snapshot||photo->views!=views){++snapshot.revision;photo->viewers=std::move(snapshot);photo->views=views;++own_stories_empty_.views_revision;}
        AckResult result;result.ok=true;return result;
    }
    bool story_viewer_known(const std::string& actor,const std::string& scope,const std::string& peer)const{
        std::lock_guard lock(mutex_);if(actor!=user_id_||scope.empty()||scope!=own_stories_empty_.account_scope||peer.empty())return false;
        const auto users=known_users();return peer==user_id_||contact_exists(peer)||std::any_of(users.begin(),users.end(),[&](const auto& user){return user.user_id==peer;});
    }
    AckResult change_own_story(const std::string& actor,const std::string& scope,const std::string& id,unsigned long long revision,PreviewOwnStoryOperation operation){
        std::lock_guard lock(mutex_);const auto photo=std::find_if(own_stories_empty_.photos.begin(),own_stories_empty_.photos.end(),[&](const auto& item){return item.id==id;});
        const auto fail=[&](const char* text){own_story_attempts_.push_back({id,operation,false});return preview_error<AckResult>("story_unavailable",text);};
        if(actor!=user_id_||scope.empty()||scope!=own_stories_empty_.account_scope||revision!=own_stories_empty_.revision||photo==own_stories_empty_.photos.end())return fail("This story is no longer available for this account.");
        PreviewStoryGridOperation mapped;
        if(operation==PreviewOwnStoryOperation::Delete)mapped=PreviewStoryGridOperation::Delete;
        else if(operation==PreviewOwnStoryOperation::Archive)mapped=PreviewStoryGridOperation::Archive;
        else if(operation==PreviewOwnStoryOperation::PostProfile)mapped=PreviewStoryGridOperation::PostProfile;
        else return fail("This story action is unavailable.");
        auto copy=own_stories_empty_;const auto result=mutate_story_data(copy,{mapped,{id}});
        if(!result.ok){own_story_attempts_.push_back({id,operation,false});return result;}
        own_stories_empty_=std::move(copy);
        ++own_stories_empty_.revision;own_story_attempts_.push_back({id,operation,true});AckResult acceptedResult;acceptedResult.ok=true;return acceptedResult;
    }
    bool plan_story_grid_error(std::string error){std::lock_guard lock(mutex_);next_story_grid_error_=std::move(error);return true;}
    std::vector<PreviewStoryGridAttempt> story_grid_attempts()const{std::lock_guard lock(mutex_);return story_grid_attempts_;}
    AckResult mutate_story_grid(const std::string& actor,const std::string& scope,unsigned long long revision,PreviewStoryGridMutation request){
        std::lock_guard lock(mutex_);
        const auto finish=[&](AckResult result){story_grid_attempts_.push_back({request,result.ok});return result;};
        if(actor!=user_id_||scope.empty()||scope!=own_stories_empty_.account_scope||revision!=own_stories_empty_.revision||!own_stories_empty_.grid)return finish(preview_error<AckResult>("story_unavailable","These stories are no longer available for this account."));
        auto copy=own_stories_empty_;const auto result=mutate_story_data(copy,request);
        if(!result.ok)return finish(result);
        if(!next_story_grid_error_.empty()){const auto error=std::exchange(next_story_grid_error_,{});return finish(preview_error<AckResult>(error,error));}
        ++copy.revision;own_stories_empty_=std::move(copy);return finish(result);
    }
    std::optional<PreviewStoryShareCapabilities> story_share_capabilities(const std::string& recipient)const{
        std::lock_guard lock(mutex_);const auto seeded=story_share_capabilities_.find(recipient);
        if(seeded==story_share_capabilities_.end())return std::nullopt;
        const auto* peer=find_conversation(recipient);const bool self=recipient==user_id_;if(!peer&&!self)return std::nullopt;
        auto value=seeded->second;const auto metadata=details(recipient);
        const bool permitted=self||(peer&&metadata.can_send.value_or(false)&&peer->peer_kind!="service"&&!blocked_.contains(recipient)&&!blocked_.contains(metadata.user_id));
        value.can_send_photos&=permitted;value.can_send_videos&=permitted;value.can_send_text&=permitted;
        if(peer&&(peer->peer_kind=="group"||peer->peer_kind=="supergroup")&&!metadata.is_creator.value_or(false))if(const auto permissions=group_permissions_.find(recipient);permissions!=group_permissions_.end()){
            value.can_send_text=value.can_send_text&&(permissions->second.allowed&1u);
            value.can_send_photos=value.can_send_photos&&(permissions->second.allowed&2u);
            value.can_send_videos=value.can_send_videos&&(permissions->second.allowed&4u);
        }
        return value;
    }
    bool seed_story_share_capabilities(const std::string& actor,const std::string& recipient,PreviewStoryShareCapabilities value){
        std::lock_guard lock(mutex_);if(actor!=user_id_||value.message_price<0||(!find_conversation(recipient)&&recipient!=user_id_))return false;
        story_share_capabilities_[recipient]=value;return true;
    }
    bool plan_story_share_error(const std::string& recipient,std::string error){
        std::lock_guard lock(mutex_);if(!find_conversation(recipient)&&recipient!=user_id_)return false;story_share_errors_[recipient]=std::move(error);return true;
    }
    std::vector<PreviewStoryShareAttempt> story_share_attempts()const{std::lock_guard lock(mutex_);return story_share_attempts_;}
    AckResult share_story(const std::string& actor,const std::string& scope,unsigned long long revision,const std::string& id,const std::string& recipient,QString comment,PreviewStoryShareOptions options){
        std::lock_guard lock(mutex_);
        const auto finish=[&](AckResult result){story_share_attempts_.push_back({id,recipient,comment,options,result.ok});return result;};
        const auto photo=std::find_if(own_stories_empty_.photos.begin(),own_stories_empty_.photos.end(),[&](const auto& item){return item.id==id;});
        if(actor!=user_id_||scope.empty()||scope!=own_stories_empty_.account_scope||revision!=own_stories_empty_.revision||photo==own_stories_empty_.photos.end()||!photo->can_share)return finish(preview_error<AckResult>("story_share_unavailable","This story is no longer available for sharing."));
        const auto cap=story_share_capabilities(recipient);
        if(!cap||!cap->can_send_photos||!cap->can_send_videos||(!comment.isEmpty()&&!cap->can_send_text))return finish(preview_error<AckResult>("story_send_forbidden","You can't send this story or comment to this chat."));
        if(comment.size()>4096)return finish(preview_error<AckResult>("story_comment_too_long","This comment is too long."));
        if(cap->message_price>0)return finish(preview_error<AckResult>("paid_send_unavailable","Paid story sharing isn't available for this account yet."));
        if((options.when_online&&!cap->can_schedule_until_online)||(options.when_online&&options.scheduled_at_ms)||options.scheduled_at_ms<0||(options.scheduled_at_ms&&options.scheduled_at_ms<=preview_now()))return finish(preview_error<AckResult>("send_options_unavailable","These story sending options are unavailable."));
        if(const auto failure=story_share_errors_.find(recipient);failure!=story_share_errors_.end()){const auto error=std::move(failure->second);story_share_errors_.erase(failure);if(!error.empty())return finish(preview_error<AckResult>(error,error));}
        // This UI-local adapter records an accepted fixture attempt. It does not
        // send a text link or photo in place of a story, or imply remote delivery.
        AckResult result;result.ok=true;return finish(result);
    }
    bool plan_story_album_error(std::string error){std::lock_guard lock(mutex_);next_story_album_error_=std::move(error);return true;}
    std::vector<PreviewStoryAlbumAttempt> story_album_attempts()const{std::lock_guard lock(mutex_);return story_album_attempts_;}
    PreviewStoryAlbumResult mutate_story_album(const std::string& actor,const std::string& scope,unsigned long long revision,PreviewStoryAlbumMutation request){
        std::lock_guard lock(mutex_);const auto fail=[&](const std::string& code,const std::string& text){story_album_attempts_.push_back({request,false});return preview_error<PreviewStoryAlbumResult>(code,text);};
        if(actor!=user_id_||scope.empty()||scope!=own_stories_empty_.account_scope||revision!=own_stories_empty_.revision||!own_stories_empty_.albums||!own_stories_empty_.albums->can_manage)return fail("story_album_unavailable","This album is no longer available for this account.");
        auto& albums=*own_stories_empty_.albums;auto found=std::find_if(albums.entries.begin(),albums.entries.end(),[&](const auto& album){return album.id==request.id;});const auto creating=request.operation==PreviewStoryAlbumOperation::Create,reordering=request.operation==PreviewStoryAlbumOperation::Reorder;
        if(!creating&&!reordering&&found==albums.entries.end())return fail("story_album_unavailable","This album is no longer available.");
        if(creating||request.operation==PreviewStoryAlbumOperation::Rename){request.title=request.title.trimmed();if(request.title.isEmpty()||request.title.size()>12)return fail("story_album_title_invalid","Choose an album title of up to12 characters.");}
        if(creating&&(!own_stories_empty_.archive_count||*own_stories_empty_.archive_count<=0))return fail("story_album_unavailable","Archived stories are unavailable.");
        if(creating&&albums.create_limit&&int(albums.entries.size())>=*albums.create_limit)return fail("ALBUMS_TOO_MANY","Please remove one of the existing albums to add a new one.");
        std::set<std::string> selected;
        if(request.operation==PreviewStoryAlbumOperation::SetStories)for(const auto& id:request.ids){const auto photo=std::find_if(own_stories_empty_.photos.begin(),own_stories_empty_.photos.end(),[&](const auto& photo){return photo.id==id&&photo.in_archive;});if(id.empty()||!selected.insert(id).second||photo==own_stories_empty_.photos.end())return fail("story_album_selection_invalid","This story is no longer available in your archive.");}
        if(reordering){std::set<int> ids(request.order.begin(),request.order.end());if(ids.size()!=request.order.size()||ids.size()!=albums.entries.size()||!std::all_of(albums.entries.begin(),albums.entries.end(),[&](const auto& album){return ids.contains(album.id);}))return fail("story_album_order_invalid","The album order has changed.");}
        if(!next_story_album_error_.empty()){const auto error=std::exchange(next_story_album_error_,{});return fail(error,error);}
        PreviewStoryAlbumResult result;result.album_id=request.id;
        if(creating){int next=0;for(const auto& album:albums.entries)next=std::max(next,album.id);if(next==std::numeric_limits<int>::max())return fail("ALBUMS_TOO_MANY","Please remove one of the existing albums to add a new one.");result.album_id=next+1;albums.entries.push_back({result.album_id,request.title,{},0});}
        else if(request.operation==PreviewStoryAlbumOperation::Rename)found->title=request.title;
        else if(request.operation==PreviewStoryAlbumOperation::Delete)albums.entries.erase(found);
        else if(request.operation==PreviewStoryAlbumOperation::SetStories){
            const auto oldSize=found->ids.size();std::erase_if(found->ids,[&](const auto& id){return !selected.contains(id)&&std::any_of(own_stories_empty_.photos.begin(),own_stories_empty_.photos.end(),[&](const auto& photo){return photo.id==id&&photo.in_archive;});});
            for(const auto& id:request.ids)if(std::find(found->ids.begin(),found->ids.end(),id)==found->ids.end())found->ids.push_back(id);if(found->count)*found->count+=int(found->ids.size())-int(oldSize);
        }else if(reordering){auto old=albums.entries;for(std::size_t i=0;i<request.order.size();++i)albums.entries[i]=*std::find_if(old.begin(),old.end(),[&](const auto& album){return album.id==request.order[i];});}
        else return fail("story_album_operation_invalid","This album action is unavailable.");
        ++own_stories_empty_.revision;story_album_attempts_.push_back({request,true});result.ok=true;return result;
    }
    std::vector<PreviewOwnStoryAttempt> own_story_attempts()const{std::lock_guard lock(mutex_);return own_story_attempts_;}
    std::optional<PreviewOwnQrMetadata> own_qr_metadata(const std::string& actor)const {std::lock_guard lock(mutex_);if(actor!=user_id_)return std::nullopt;return own_qr_;}
    bool seed_own_qr(const std::string& actor,PreviewOwnQrMetadata value){std::lock_guard lock(mutex_);if(actor!=user_id_)return false;own_qr_=std::move(value);return true;}
    bool plan_qr_request(std::string error,std::string message,int delay){std::lock_guard lock(mutex_);next_qr_error_=std::move(error);next_qr_message_=std::move(message);next_qr_delay_=std::clamp(delay,0,5000);return true;}
    std::vector<PreviewQrRequestAttempt> qr_attempts()const{std::lock_guard lock(mutex_);return qr_attempts_;}
    PreviewQrTokenResult request_qr_token(const std::string& actor,PreviewQrTokenKind kind){
        std::lock_guard lock(mutex_);PreviewQrTokenResult result;
        const bool contact=kind==PreviewQrTokenKind::Contact,permanent=kind==PreviewQrTokenKind::Permanent||kind==PreviewQrTokenKind::ResetPermanent;
        if(actor!=user_id_||(contact?!own_qr_.contact_tokens_available:(!own_qr_.free_codes_available||own_qr_.message_price<=0||(permanent&&!own_qr_.permanent_codes_available)))){qr_attempts_.push_back({actor,kind,false});return preview_error<PreviewQrTokenResult>("qr_unavailable","QR link unavailable");}
        result.delay_ms=std::exchange(next_qr_delay_,0);
        if(!next_qr_error_.empty()){result.error_code=std::exchange(next_qr_error_,{});result.error_message=std::exchange(next_qr_message_,{});qr_attempts_.push_back({actor,kind,false});return result;}
        result.ok=true;result.link="https://preview.invalid/qr/"+qr_instance_+"/"+std::to_string(++qr_serial_);
        if(!permanent)result.expires=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()+own_qr_.token_lifetime_seconds;
        qr_attempts_.push_back({actor,kind,true});return result;
    }

    std::optional<PreviewQrAppearanceMetadata> qr_appearance(const std::string& actor,const std::string& target)const{
        std::lock_guard lock(mutex_);if(actor!=user_id_)return std::nullopt;const auto found=qr_appearances_.find(target);return found==qr_appearances_.end()?std::nullopt:std::make_optional(found->second);
    }
    bool seed_qr_appearance(const std::string& actor,const std::string& target,PreviewQrAppearanceMetadata value){
        std::lock_guard lock(mutex_);if(actor!=user_id_||target.empty()||(value.peer_kind==PreviewQrPeerKind::Self&&target!=actor))return false;qr_appearances_[target]=std::move(value);return true;
    }
    bool plan_qr_appearance_save(std::string error,std::string message,int delay){
        std::lock_guard lock(mutex_);next_qr_appearance_error_=std::move(error);next_qr_appearance_message_=std::move(message);next_qr_appearance_delay_=std::clamp(delay,0,5000);return true;
    }
    std::vector<PreviewQrAppearanceAttempt> qr_appearance_attempts()const{std::lock_guard lock(mutex_);return qr_appearance_attempts_;}
    PreviewQrAppearanceResult save_qr_appearance(const std::string& actor,const std::string& target,const PreviewQrThemeKey& key){
        std::lock_guard lock(mutex_);const auto found=qr_appearances_.find(target);PreviewQrAppearanceResult result;
        const auto unavailable=[&]{qr_appearance_attempts_.push_back({actor,target,key,false});return preview_error<PreviewQrAppearanceResult>("qr_appearance_unavailable","This QR appearance is unavailable.");};
        if(actor!=user_id_||found==qr_appearances_.end()||!preview_can_save_qr_appearance(found->second))return unavailable();
        auto& metadata=found->second;
        if(key.emoji.size()>6||(!metadata.with_emoji&&!key.emoji.empty())||std::set<std::string>(key.emoji.begin(),key.emoji.end()).size()!=key.emoji.size()||std::any_of(key.emoji.begin(),key.emoji.end(),[](const auto& value){return value.empty();}))return unavailable();
        if(key.kind==PreviewQrThemeKind::Gift){if(!key.emoji.empty()||!key.gift_id||std::none_of(metadata.gifts.begin(),metadata.gifts.end(),[&](const auto& gift){return gift.id==key.gift_id;}))return unavailable();}
        else if(key.gift_id)return unavailable();
        else if(key.kind==PreviewQrThemeKind::Backdrop&&std::none_of(metadata.backdrops.begin(),metadata.backdrops.end(),[&](const auto& backdrop){return backdrop.id==key.backdrop_id;}))return unavailable();
        result.delay_ms=std::exchange(next_qr_appearance_delay_,0);
        if(!next_qr_appearance_error_.empty()){result.error_code=std::exchange(next_qr_appearance_error_,{});result.error_message=std::exchange(next_qr_appearance_message_,{});qr_appearance_attempts_.push_back({actor,target,key,false});return result;}
        metadata.served=key;metadata.served_kept=true;result.ok=true;qr_appearance_attempts_.push_back({actor,target,key,true});return result;
    }

    std::optional<PreviewGiftCatalog> gift_catalog(const std::string& id) const {
        std::lock_guard lock(mutex_);
        if(!connected_ || id.empty()) return std::nullopt;
        const auto* peer=find_conversation(id);
        const bool channel=peer && peer->peer_kind=="channel";
        if(peer && peer->peer_kind!="user" && !channel) return std::nullopt;
        const auto known=known_users();
        const bool knownUser=id==user_id_ || std::any_of(known.begin(),known.end(),[&](const auto& user) { return user.user_id==id; })
            || std::any_of(conversations_.begin(),conversations_.end(),[&](const auto& conversation) { return std::find(conversation.participant_user_ids.begin(),conversation.participant_user_ids.end(),id)!=conversation.participant_user_ids.end(); });
        if(!channel && !knownUser) return std::nullopt;
        PreviewGiftCatalog result; result.recipient_id=id; result.sender_name=profile_.display_name; result.can_send=features_.gifts_available>0; result.stars_balance=features_.stars_balance;
        // These prices/conversion amounts are isolated fixture data, not live store offers.
        if(!channel && id!=user_id_) {
            result.offers.push_back({"premium3","3 months","$9.99",PreviewGiftKind::Premium,3,0});
            result.offers.push_back({"premium6","6 months","$18.99",PreviewGiftKind::Premium,6,0});
            result.offers.push_back({"premium12","12 months","$35.99",PreviewGiftKind::Premium,12,0});
        }
        for(const int cost:{15,25,50}) { result.offers.push_back({"stars"+std::to_string(cost),"Star Gift",std::to_string(cost),PreviewGiftKind::Stars,0,cost}); result.offers.back().converted_stars=cost; }
        return result;
    }
    AckResult send_gift(const std::string& actor,const std::string& recipient,const std::string& offer,const std::string& message,bool anonymous) {
        std::lock_guard lock(mutex_);
        gift_attempts_.push_back({recipient,offer,message,anonymous,false});
        if(actor!=user_id_) return preview_error<AckResult>("gift_context_changed","This action is no longer available.");
        const auto catalog=gift_catalog(recipient);
        if(!catalog || !catalog->can_send) return preview_error<AckResult>("gift_unavailable","Gifts are not available right now.");
        const auto found=std::find_if(catalog->offers.begin(),catalog->offers.end(),[&](const auto& item) { return item.id==offer; });
        if(found==catalog->offers.end() || found->sold_out) return preview_error<AckResult>("gift_unavailable","This gift is no longer available.");
        const auto count=std::count_if(message.begin(),message.end(),[](unsigned char ch) { return (ch&0xc0)!=0x80; });
        if(count>255) return preview_error<AckResult>("message_too_long","The message is too long.");
        if(found->kind==PreviewGiftKind::Premium && anonymous) return preview_error<AckResult>("gift_options_invalid","This option is not available for this gift.");
        if(found->stars>features_.stars_balance) return preview_error<AckResult>("stars_insufficient","You do not have enough Stars.");
        const auto result=account_features_update("","","",found->title,recipient);
        if(!result.ok) return preview_error<AckResult>(result.error_code,result.error_message);
        features_.stars_balance-=found->stars; gift_attempts_.back().accepted=true; return accepted();
    }
    std::vector<PreviewGiftAttempt> gift_attempts() const { std::lock_guard lock(mutex_); return gift_attempts_; }

    PreviewPeerDetails details(const std::string& id) const {
        std::lock_guard lock(mutex_);
        PreviewPeerDetails result;
        const auto* conversation = find_conversation(id);
        const bool own = id.empty() || id == user_id_;
        std::string peer = own ? user_id_ : id;
        if (conversation) {
            result.can_send=conversation->peer_kind=="channel" ? creators_.contains(id) && creators_.at(id)==user_id_ : true;
            const bool member=std::find(conversation->participant_user_ids.begin(),conversation->participant_user_ids.end(),user_id_)!=conversation->participant_user_ids.end();
            result.can_send_files=result.can_send.value_or(false) && member && conversation->peer_kind!="service";
            if(conversation->peer_kind=="user") result.can_send_files=*result.can_send_files && !blocked_.contains(id)
                && std::none_of(conversation->participant_user_ids.begin(),conversation->participant_user_ids.end(),[&](const auto& participant) { return participant!=user_id_ && blocked_.contains(participant); });
            if((conversation->peer_kind=="group" || conversation->peer_kind=="supergroup") && !(creators_.contains(id) && creators_.at(id)==user_id_)) {
                const auto permissions=group_permissions_.find(id);
                // Local bits: photos1, video files2, music4, files6, stickers/GIFs7.
                constexpr unsigned filesMask=(1u<<1)|(1u<<2)|(1u<<4)|(1u<<6)|(1u<<7);
                if(permissions!=group_permissions_.end()) result.can_send_files=*result.can_send_files && (permissions->second.allowed&filesMask)!=0;
            }
            result.is_creator=creators_.contains(id) && creators_.at(id)==user_id_ && (conversation->peer_kind=="group" || conversation->peer_kind=="supergroup" || conversation->peer_kind=="channel");
            result.can_manage=member && result.is_creator.value_or(false);
            if(result.can_manage.value_or(false)) {
                result.pending_requests_count=pending_request_count_locked(id);
                if(const auto requests=join_requests_.find(id);requests!=join_requests_.end()) result.join_requests=requests->second;
            }
            if(result.can_manage.value_or(false)) { const auto links=invite_links_.find(id); result.invite_links=links==invite_links_.end() ? std::vector<PreviewInviteLink>{} : links->second; }
            if(result.can_manage.value_or(false) && conversation->peer_kind!="channel") { const auto permissions=group_permissions_.find(id); result.group_permissions=permissions==group_permissions_.end() ? PreviewGroupPermissions{} : permissions->second; }
            const bool otherParticipant=std::any_of(conversation->participant_user_ids.begin(),conversation->participant_user_ids.end(),[&](const auto& participant) { return participant!=user_id_; });
            result.can_manage_ttl=member && id!=user_id_ && ((conversation->peer_kind=="user" && otherParticipant) || ((conversation->peer_kind=="group" || conversation->peer_kind=="supergroup") && result.can_manage.value_or(false)));
            if(member && otherParticipant && conversation->peer_kind=="user") {
                const auto state=sharing_disabled_.find(id); result.sharing_disabled=state!=sharing_disabled_.end() && state->second;
                result.sharing_disabled_by_peer=sharing_disabled_by_peer_.contains(id); result.sharing_request_pending=sharing_requests_.contains(id);
            }
            for (const auto& participant : conversation->participant_user_ids) {
                if (participant != user_id_) { peer = participant; break; }
            }
            const auto timer = auto_delete_.find(id);
            if (timer != auto_delete_.end()) result.auto_delete_seconds = timer->second;
            if (conversation->peer_kind == "channel" || conversation->peer_kind == "group") {
                const auto description = descriptions_.find(id);
                result.bio = description == descriptions_.end()
                    ? "A local sample chat for exploring the desktop interface." : description->second;
                result.username = conversation->peer_kind == "channel" ? "m_team_preview" : "";
                result.last_seen = "sample members";
                return result;
            }
        }
        peer = canonical_preview_user(peer);
        result.user_id=peer;
        result.username = own ? profile_.username : peer == "blake" || peer == "Hello Blake" ? "heyblake" : "";
        result.phone = own ? "+44 7700 900100" : preview_phone(peer);
        result.bio = own ? "Exploring the desktop preview." : "Available for a quick chat. Local preview contact.";
        result.online = own || peer == "blake" || peer == "Hello Blake" || peer == "charlie";
        result.last_seen = result.online ? "online" : "last seen recently";
        result.contact = contact_exists(peer) || (peer == "Hello Blake" && contact_exists("blake"));
        return result;
    }

private:
    static std::vector<ContactEntry> known_users() {
        return {{"blake", "Hello Blake", true}, {"michael jordan", "michael jordan", false},
                {"charlie", "Charlie", true}, {"dana", "Dana Parker", false}, {"m_team", "M-Team", false}};
    }

    bool contact_exists(const std::string& id) const {
        return std::any_of(contacts_.begin(), contacts_.end(), [&](const auto& contact) { return contact.user_id == id; });
    }

    SyncedConversation* find_conversation(const std::string& id) {
        const auto it = std::find_if(conversations_.begin(), conversations_.end(), [&](const auto& conversation) { return conversation.conversation_id == id; });
        return it == conversations_.end() ? nullptr : &*it;
    }
    const SyncedConversation* find_conversation(const std::string& id) const {
        const auto it = std::find_if(conversations_.begin(), conversations_.end(), [&](const auto& conversation) { return conversation.conversation_id == id; });
        return it == conversations_.end() ? nullptr : &*it;
    }
    SyncedMessage* find_message(const std::string& id, const std::string& message_id) {
        auto* conversation = find_conversation(id);
        if (!conversation) return nullptr;
        const auto it = std::find_if(conversation->messages.begin(), conversation->messages.end(), [&](const auto& message) { return message.message_id == message_id; });
        return it == conversation->messages.end() ? nullptr : &*it;
    }

    static ConversationActionResult conversation_result(const SyncedConversation& conversation) {
        ConversationActionResult result;
        result.ok = true;
        result.conversation = conversation;
        result.conversation.full_snapshot = true;
        return result;
    }

    ConversationActionResult create_peer(const std::vector<std::string>& members, const std::string& title,
                                          const std::string& kind, const std::string& description) {
        if (title.empty()) return preview_error<ConversationActionResult>("title_required", "Enter a sample chat title.");
        SyncedConversation conversation;
        do { conversation.conversation_id = "conv_preview_" + std::to_string(++conversation_counter_); } while(find_conversation(conversation.conversation_id));
        conversation.title = title;
        conversation.peer_kind = kind;
        conversation.participant_user_ids = {user_id_};
        for (const auto& member : members) {
            if (!member.empty() && std::find(conversation.participant_user_ids.begin(), conversation.participant_user_ids.end(), member) == conversation.participant_user_ids.end()) {
                conversation.participant_user_ids.push_back(member);
            }
        }
        if (kind == "group" && conversation.participant_user_ids.size() < 2) {
            return preview_error<ConversationActionResult>("members_required", "Select another sample member.");
        }
        conversation.version = 1;
        conversation.full_snapshot = true;
        descriptions_[conversation.conversation_id] = description.empty() ? "Created in the local UI preview." : description;
        creators_[conversation.conversation_id]=user_id_;
        invite_links_[conversation.conversation_id]={new_invite_link(true)};
        join_requests_[conversation.conversation_id]={};
        conversations_.push_back(conversation);
        if(kind=="group" && default_history_ttl_) auto_delete_[conversation.conversation_id]=default_history_ttl_;
        return conversation_result(conversation);
    }

    void seed_conversations() {
        auto add = [&](const std::string& id, const std::string& title, const std::string& kind,
                       std::vector<std::string> members, const std::string& sender, const std::string& text) {
            SyncedConversation conversation;
            conversation.conversation_id = id;
            conversation.title = title;
            conversation.peer_kind = kind;
            conversation.participant_user_ids = std::move(members);
            conversation.version = 1;
            conversation.full_snapshot = true;
            SyncedMessage message;
            message.message_id = "preview_seed_" + instance_id_ + "_" + std::to_string(++message_counter_);
            message.sender_user_id = sender;
            message.text = text;
            message.created_at_ms = preview_now() - 120000;
            conversation.messages.push_back(message);
            conversations_.push_back(std::move(conversation));
        };
        add("conv_preview_blake", "Hello Blake", "user", {user_id_, "blake"}, "blake", "Hey, are the Desktop screens ready?");
        (void)send_message("conv_preview_blake", "Yes, I am checking the interactions now.");
        add("conv_preview_group", "Design team", "group", {user_id_, "blake", "michael jordan"}, user_id_, "[system] You created this preview group");
        auto_delete_["conv_preview_group"] = 604800;
        add("conv_preview_channel", "M-Team", "channel", {user_id_, "m_team"}, "m_team", "Release notes and shared links: https://example.com/preview");
        add("conv_preview_service", "Telegram", "service", {user_id_, "telegram"}, "telegram", "Local preview notifications. No official account is connected.");
    }

    std::vector<PreviewGiftAttempt> gift_attempts_;
    PreviewArchiveSettings archive_settings_{{},{},1};
    mutable std::recursive_mutex mutex_;
    bool connected_ {true};
    const std::string session_id_ {"local-ui-preview-session"};
    const std::string user_id_;
    std::string current_device_id_ {"preview_desktop"};
    PushHandler push_handler_;
    ProfileResult profile_;
    bool business_templates_available_=true;
    bool business_links_available_=true;
    std::optional<bool> business_links_premium_;
    int business_links_limit_=100;
    std::string business_links_scope_="provider-"+std::to_string(business_link_provider_serial.fetch_add(1)),business_links_error_;
    unsigned long long business_links_revision_=1,business_links_serial_=0;
    std::vector<PreviewBusinessChatLink> business_links_;
    std::optional<bool> business_template_premium_;
    std::string business_template_scope_,next_business_template_error_;
    unsigned long long business_template_revision_=0,business_template_message_serial_=0;
    std::map<std::string,PreviewBusinessTemplateSnapshot> business_templates_;
    std::vector<std::string> business_template_order_;
    std::set<std::string> deleted_business_templates_;
    PreviewOwnPhotosMetadata own_photos_;
    std::vector<PreviewOwnPhotoAttempt> own_photo_attempts_;
    PreviewOwnStoriesEmptyMetadata own_stories_empty_;
    std::vector<PreviewOwnStoryAttempt> own_story_attempts_;
    std::vector<PreviewStoryGridAttempt> story_grid_attempts_;
    std::string next_story_grid_error_;
    std::map<std::string,PreviewStoryShareCapabilities> story_share_capabilities_;
    std::map<std::string,std::string> story_share_errors_;
    std::vector<PreviewStoryShareAttempt> story_share_attempts_;
    std::vector<PreviewStoryAlbumAttempt> story_album_attempts_;
    std::string next_story_album_error_;
    PreviewOwnQrMetadata own_qr_;
    std::map<std::string,PreviewQrShareCapabilities> qr_share_capabilities_;
    std::map<std::string,std::pair<std::string,std::string>> qr_image_errors_;
    std::map<std::string,PreviewQrAppearanceMetadata> qr_appearances_;
    std::vector<PreviewQrAppearanceAttempt> qr_appearance_attempts_;
    std::string next_qr_appearance_error_,next_qr_appearance_message_;
    int next_qr_appearance_delay_=0;
    const std::string qr_instance_=preview_instance_id();
    unsigned long long qr_serial_=0;
    std::string next_qr_error_,next_qr_message_;int next_qr_delay_=0;
    std::vector<PreviewQrRequestAttempt> qr_attempts_;
    std::string next_profile_error_,next_profile_message_;
    int next_profile_delay_ms_=0;
    AccountSettingsResult settings_;
    AccountFeaturesResult features_;
    std::vector<ContactEntry> contacts_;
    std::vector<DeviceEntry> devices_;
    std::vector<SyncedConversation> conversations_;
    std::map<std::string, std::set<std::string>> reactions_;
    std::map<std::string, AttachmentFetchResult> attachments_;
    std::map<std::string, std::string> drafts_;
    std::map<std::string, std::string> descriptions_;
    std::map<std::string, std::string> creators_;
    std::map<std::string, PreviewGroupPermissions> group_permissions_;
    std::map<std::string,std::vector<PreviewInviteLink>> invite_links_;
    std::map<std::string,std::vector<PreviewJoinRequest>> join_requests_;
    unsigned long long invite_counter_=0;
    std::map<std::string, int> auto_delete_;
    std::map<std::string,bool> sharing_disabled_;
    std::set<std::string> sharing_disabled_by_peer_,sharing_requests_;
    int default_history_ttl_=0;
    std::set<std::string> blocked_;
    std::set<std::string> reports_;
    std::vector<PreviewReportAttempt> report_attempts_;
    const std::string instance_id_=preview_instance_id();
    int message_counter_ {0};
    int conversation_counter_ {0};
    int attachment_counter_ {0};
};

}

std::shared_ptr<backend::ChatBackend> make_preview_backend(backend::SyncResult initial_state, std::string current_user) {
    return std::make_shared<PreviewBackend>(std::move(initial_state), std::move(current_user));
}

std::optional<PreviewArchiveSettings> preview_archive_settings(const backend::ChatBackend& backend,const std::string& actor) {
    if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend)) return preview->archive_settings(actor);
    return std::nullopt;
}

backend::AckResult preview_update_archive_settings(backend::ChatBackend& backend,const PreviewArchiveSettings& expected,PreviewUnarchivePolicy policy,bool archiveAndMute) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->update_archive_settings(expected,policy,archiveAndMute);
    return preview_error<backend::AckResult>("archive_settings_unavailable","Archive settings are unavailable for this account.");
}

bool is_preview_backend(const backend::ChatBackend& backend) {
    return dynamic_cast<const PreviewBackend*>(&backend) != nullptr;
}

bool preview_plan_profile_update(backend::ChatBackend& backend,std::string code,std::string message,int delay_ms) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) { preview->plan_profile_update(std::move(code),std::move(message),delay_ms); return true; }
    return false;
}

backend::ConversationActionResult preview_create_channel(backend::ChatBackend& backend,
    const std::string& title, const std::string& description) {
    if (auto* preview = dynamic_cast<PreviewBackend*>(&backend)) return preview->create_channel(title, description);
    return preview_error<backend::ConversationActionResult>("preview_required", "Channel simulation is only available in the local UI preview.");
}

PreviewInviteLinkResult preview_save_invite_link(backend::ChatBackend& backend,const std::string& id,const std::string& link,const std::string& title,long long expires,int limit,bool approval) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->save_invite_link(id,link,title,expires,limit,approval);
    return preview_error<PreviewInviteLinkResult>("preview_required","Invite-link editing is unavailable for this account service.");
}
bool preview_seed_join_requests(backend::ChatBackend& backend,const std::string& id,std::vector<PreviewJoinRequest> requests) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->seed_join_requests(id,std::move(requests));
    return false;
}
backend::ConversationActionResult preview_review_join_request(backend::ChatBackend& backend,const std::string& id,const std::string& request,bool accept) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->review_join_request(id,request,accept);
    return preview_error<backend::ConversationActionResult>("preview_required","Join requests are unavailable for this account.");
}

bool preview_seed_invite_activity(backend::ChatBackend& backend,const std::string& id,const std::string& link,int usage,int requests,long long created,long long expires) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->seed_invite_activity(id,link,usage,requests,created,expires);
    return false;
}
backend::AckResult preview_revoke_invite_link(backend::ChatBackend& backend,const std::string& id,const std::string& link) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->revoke_invite_link(id,link);
    return preview_error<backend::AckResult>("preview_required","Invite-link editing is unavailable for this account service.");
}
backend::AckResult preview_delete_invite_link(backend::ChatBackend& backend,const std::string& id,const std::string& link) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->delete_invite_link(id,link);
    return preview_error<backend::AckResult>("preview_required","Invite-link editing is unavailable for this account service.");
}

backend::ConversationActionResult preview_set_group_permissions(backend::ChatBackend& backend,const std::string& id,PreviewGroupPermissions permissions) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->set_group_permissions(id,permissions);
    return preview_error<backend::ConversationActionResult>("preview_required","Group permissions are unavailable for this account service.");
}

backend::ConversationActionResult preview_edit_peer(backend::ChatBackend& backend,const std::string& id,const std::string& title,const std::string& description) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->edit_peer(id,title,description);
    return preview_error<backend::ConversationActionResult>("preview_required","Chat information editing is unavailable for this account service.");
}

backend::ConversationActionResult preview_set_auto_delete(backend::ChatBackend& backend,
    const std::string& id, int seconds) {
    if (auto* preview = dynamic_cast<PreviewBackend*>(&backend)) return preview->set_auto_delete(id, seconds);
    return preview_error<backend::ConversationActionResult>("preview_required", "Auto-delete simulation is only available in the local UI preview.");
}

backend::AckResult preview_set_sharing_disabled(backend::ChatBackend& backend,const std::string& id,bool disabled,bool byPeer) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->set_sharing_disabled(id,disabled,byPeer);
    return preview_error<backend::AckResult>("preview_required","Sharing simulation is only available in the local UI preview.");
}


std::optional<PreviewQrShareCapabilities> preview_qr_share_capabilities(const backend::ChatBackend& backend,const std::string& recipient){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->qr_share_capabilities(recipient);return std::nullopt;}
bool preview_seed_qr_share_capabilities(backend::ChatBackend& backend,const std::string& actor,const std::string& recipient,PreviewQrShareCapabilities value){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->seed_qr_share_capabilities(actor,recipient,value);return false;}
bool preview_plan_qr_image_share(backend::ChatBackend& backend,const std::string& recipient,std::string error,std::string message){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->plan_qr_image_share(recipient,std::move(error),std::move(message));return false;}
PreviewQrImageShareResult preview_send_qr_image(backend::ChatBackend& backend,const std::string& actor,const std::string& recipient,const std::string& caption,const std::string& comment,const std::string& png,PreviewQrShareOptions options){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->send_qr_image(actor,recipient,caption,comment,png,options);return preview_error<PreviewQrImageShareResult>("qr_image_share_unavailable","Photo sharing isn't available for this account service.");}
bool preview_can_save_qr_appearance(const PreviewQrAppearanceMetadata& value){return value.peer_kind==PreviewQrPeerKind::Self||(value.peer_kind==PreviewQrPeerKind::Channel&&value.public_username&&value.can_edit_emoji);}
std::optional<PreviewQrAppearanceMetadata> preview_qr_appearance_metadata(const backend::ChatBackend& backend,const std::string& actor,const std::string& target){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->qr_appearance(actor,target);return std::nullopt;}
bool preview_seed_qr_appearance(backend::ChatBackend& backend,const std::string& actor,const std::string& target,PreviewQrAppearanceMetadata value){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->seed_qr_appearance(actor,target,std::move(value));return false;}
bool preview_plan_qr_appearance_save(backend::ChatBackend& backend,std::string error,std::string message,int delay){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->plan_qr_appearance_save(std::move(error),std::move(message),delay);return false;}
PreviewQrAppearanceResult preview_save_qr_appearance(backend::ChatBackend& backend,const std::string& actor,const std::string& target,const PreviewQrThemeKey& key){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->save_qr_appearance(actor,target,key);return preview_error<PreviewQrAppearanceResult>("qr_appearance_unavailable","This QR appearance is unavailable.");}
std::vector<PreviewQrAppearanceAttempt> preview_qr_appearance_attempts(const backend::ChatBackend& backend){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->qr_appearance_attempts();return {};}

std::optional<PreviewBusinessChatLinksSnapshot> preview_business_chat_links(const backend::ChatBackend& backend,const std::string& actor) { if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend)) return preview->business_chat_links(actor); return std::nullopt; }
PreviewBusinessChatLinkResult preview_mutate_business_chat_link(backend::ChatBackend& backend,const PreviewBusinessChatLinksSnapshot& expected,PreviewBusinessChatLinkMutation request) { if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->mutate_business_chat_link(expected,std::move(request)); PreviewBusinessChatLinkResult result; result.ack.error_code="business_links_unavailable"; result.ack.error_message="Chat links are unavailable for this account."; return result; }
bool preview_configure_business_chat_links(backend::ChatBackend& backend,bool available,std::optional<bool> premium,int limit) { if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->configure_business_chat_links(available,premium,limit); return false; }
bool preview_plan_business_chat_link_error(backend::ChatBackend& backend,std::string error) { if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->plan_business_chat_link_error(std::move(error)); return false; }
bool preview_seed_business_chat_links(backend::ChatBackend& backend,const std::string& actor,std::vector<PreviewBusinessChatLink> values) { if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->seed_business_chat_links(actor,std::move(values)); return false; }

std::optional<std::vector<PreviewBusinessTemplateSnapshot>> preview_business_templates(backend::ChatBackend& backend,const std::string& actor,const std::string& scope){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->business_templates(actor,scope);return std::nullopt;}
bool preview_business_templates_available(const backend::ChatBackend& backend){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->business_templates_available();return false;}
PreviewBusinessTemplateResult preview_open_business_template(backend::ChatBackend& backend,const std::string& actor,const std::string& scope,const std::string& id,const QString& name){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->open_business_template(actor,scope,id,name);return template_error("template_provider_unavailable","Template messages are unavailable on this server.");}
PreviewBusinessTemplateResult preview_mutate_business_template(backend::ChatBackend& backend,const std::string& actor,const std::string& scope,const std::string& id,unsigned long long revision,PreviewBusinessTemplateMutation request){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->mutate_business_template(actor,scope,id,revision,std::move(request));return template_error("template_provider_unavailable","Template messages are unavailable on this server.");}
bool preview_seed_business_template(backend::ChatBackend& backend,const std::string& actor,PreviewBusinessTemplateSnapshot value){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->seed_business_template(actor,std::move(value));return false;}
bool preview_configure_business_templates(backend::ChatBackend& backend,bool available,std::optional<bool> premium){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->configure_business_templates(available,premium);return false;}
bool preview_fail_next_business_template(backend::ChatBackend& backend,const std::string& actor,const std::string& scope,const std::string& error){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->fail_next_business_template(actor,scope,error);return false;}
std::optional<PreviewOwnPhotosMetadata> preview_own_photos_metadata(const backend::ChatBackend& backend,const std::string& actor,const std::string& scope){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->own_photos_metadata(actor,scope);return std::nullopt;}
bool preview_seed_own_photos(backend::ChatBackend& backend,const std::string& actor,PreviewOwnPhotosMetadata value){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->seed_own_photos(actor,std::move(value));return false;}
backend::AckResult preview_change_own_photo(backend::ChatBackend& backend,const std::string& actor,const std::string& scope,const std::string& photo,unsigned long long revision,PreviewOwnPhotoOperation operation){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->change_own_photo(actor,scope,photo,revision,operation);return preview_error<backend::AckResult>("photo_provider_unavailable","Profile photo actions are unavailable for this account.");}
std::vector<PreviewOwnPhotoAttempt> preview_own_photo_attempts(const backend::ChatBackend& backend){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->own_photo_attempts();return {};}
std::optional<PreviewOwnStoriesEmptyMetadata> preview_own_stories_empty_metadata(const backend::ChatBackend& backend,const std::string& actor,const std::string& scope){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->own_stories_empty_metadata(actor,scope);return std::nullopt;}
bool preview_seed_own_stories_empty(backend::ChatBackend& backend,const std::string& actor,PreviewOwnStoriesEmptyMetadata value){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->seed_own_stories_empty(actor,value);return false;}
backend::AckResult preview_update_own_story_media(backend::ChatBackend& backend,const std::string& actor,const std::string& scope,const std::string& id,unsigned long long revision,QImage image,PreviewStoryMediaState state,std::optional<double> progress){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->update_own_story_media(actor,scope,id,revision,std::move(image),state,progress);return preview_error<backend::AckResult>("story_media_unavailable","Story media is unavailable for this account.");}
backend::AckResult preview_update_own_story_views(backend::ChatBackend& backend,const std::string& actor,const std::string& scope,const std::string& id,unsigned long long revision,unsigned long long viewsRevision,int views,PreviewStoryViewsSnapshot snapshot){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->update_own_story_views(actor,scope,id,revision,viewsRevision,views,std::move(snapshot));return preview_error<backend::AckResult>("story_views_unavailable","Story views are unavailable for this account.");}
bool preview_story_viewer_known(const backend::ChatBackend& backend,const std::string& actor,const std::string& scope,const std::string& peer){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->story_viewer_known(actor,scope,peer);return false;}
std::vector<std::string> preview_own_profile_story_order(const PreviewOwnStoriesEmptyMetadata& value){
    std::vector<std::string> result;
    if(value.grid)for(const auto& id:value.grid->pinned_ids)if(std::any_of(value.photos.begin(),value.photos.end(),[&](const auto& photo){return photo.id==id&&photo.in_profile;}))result.push_back(id);
    for(const auto& photo:value.photos)if(photo.in_profile&&std::find(result.begin(),result.end(),photo.id)==result.end())result.push_back(photo.id);
    return result;
}
backend::AckResult preview_mutate_story_grid(backend::ChatBackend& backend,const std::string& actor,const std::string& scope,unsigned long long revision,PreviewStoryGridMutation request){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->mutate_story_grid(actor,scope,revision,std::move(request));return preview_error<backend::AckResult>("story_provider_unavailable","Story actions are unavailable for this account.");}
bool preview_plan_story_grid_error(backend::ChatBackend& backend,std::string error){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->plan_story_grid_error(std::move(error));return false;}
std::vector<PreviewStoryGridAttempt> preview_story_grid_attempts(const backend::ChatBackend& backend){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->story_grid_attempts();return {};}
std::optional<PreviewStoryShareCapabilities> preview_story_share_capabilities(const backend::ChatBackend& backend,const std::string& recipient){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->story_share_capabilities(recipient);return std::nullopt;}
bool preview_seed_story_share_capabilities(backend::ChatBackend& backend,const std::string& actor,const std::string& recipient,PreviewStoryShareCapabilities value){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->seed_story_share_capabilities(actor,recipient,value);return false;}
bool preview_plan_story_share_error(backend::ChatBackend& backend,const std::string& recipient,std::string error){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->plan_story_share_error(recipient,std::move(error));return false;}
backend::AckResult preview_share_story(backend::ChatBackend& backend,const std::string& actor,const std::string& scope,unsigned long long revision,const std::string& id,const std::string& recipient,QString comment,PreviewStoryShareOptions options){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->share_story(actor,scope,revision,id,recipient,std::move(comment),options);return preview_error<backend::AckResult>("story_provider_unavailable","Story sharing is unavailable for this account.");}
std::vector<PreviewStoryShareAttempt> preview_story_share_attempts(const backend::ChatBackend& backend){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->story_share_attempts();return {};}
PreviewStoryAlbumResult preview_mutate_story_album(backend::ChatBackend& backend,const std::string& actor,const std::string& scope,unsigned long long revision,PreviewStoryAlbumMutation request){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->mutate_story_album(actor,scope,revision,std::move(request));return preview_error<PreviewStoryAlbumResult>("story_album_provider_unavailable","Story albums are unavailable for this account.");}
bool preview_plan_story_album_error(backend::ChatBackend& backend,std::string error){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->plan_story_album_error(std::move(error));return false;}
std::vector<PreviewStoryAlbumAttempt> preview_story_album_attempts(const backend::ChatBackend& backend){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->story_album_attempts();return {};}
backend::AckResult preview_change_own_story(backend::ChatBackend& backend,const std::string& actor,const std::string& scope,const std::string& id,unsigned long long revision,PreviewOwnStoryOperation operation){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->change_own_story(actor,scope,id,revision,operation);return preview_error<backend::AckResult>("story_provider_unavailable","Story actions are unavailable for this account.");}
std::vector<PreviewOwnStoryAttempt> preview_own_story_attempts(const backend::ChatBackend& backend){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->own_story_attempts();return {};}
std::optional<PreviewOwnQrMetadata> preview_own_qr_metadata(const backend::ChatBackend& backend,const std::string& actor){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->own_qr_metadata(actor);return std::nullopt;}
bool preview_seed_own_qr(backend::ChatBackend& backend,const std::string& actor,PreviewOwnQrMetadata value){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->seed_own_qr(actor,std::move(value));return false;}
bool preview_plan_qr_request(backend::ChatBackend& backend,std::string error,std::string message,int delay){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->plan_qr_request(std::move(error),std::move(message),delay);return false;}
PreviewQrTokenResult preview_request_qr_token(backend::ChatBackend& backend,const std::string& actor,PreviewQrTokenKind kind){if(auto* preview=dynamic_cast<PreviewBackend*>(&backend))return preview->request_qr_token(actor,kind);return preview_error<PreviewQrTokenResult>("qr_unavailable","QR link unavailable");}
std::vector<PreviewQrRequestAttempt> preview_qr_request_attempts(const backend::ChatBackend& backend){if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend))return preview->qr_attempts();return {};}

std::optional<PreviewGiftCatalog> preview_gift_catalog(const backend::ChatBackend& backend,const std::string& recipient) {
    if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend)) return preview->gift_catalog(recipient);
    return std::nullopt;
}
backend::AckResult preview_send_gift(backend::ChatBackend& backend,const std::string& actor,const std::string& recipient,const std::string& offer,const std::string& message,bool anonymous) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->send_gift(actor,recipient,offer,message,anonymous);
    return preview_error<backend::AckResult>("gift_unavailable","Gifts are not available right now.");
}
std::vector<PreviewGiftAttempt> preview_gift_attempts(const backend::ChatBackend& backend) {
    if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend)) return preview->gift_attempts();
    return {};
}

PreviewPeerDetails preview_peer_details(const backend::ChatBackend& backend, const std::string& id) {
    if (const auto* preview = dynamic_cast<const PreviewBackend*>(&backend)) return preview->details(id);
    return {};
}

int preview_default_history_ttl(const backend::ChatBackend& backend) {
    if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend)) return preview->default_history_ttl();
    return 0;
}
backend::AckResult preview_set_default_history_ttl(backend::ChatBackend& backend,int seconds) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->set_default_history_ttl(seconds);
    return preview_error<backend::AckResult>("preview_required","Default history timers are only available in the local UI preview.");
}
backend::AckResult preview_apply_default_history_ttl(backend::ChatBackend& backend,const std::vector<std::string>& ids) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->apply_default_history_ttl(ids);
    return preview_error<backend::AckResult>("preview_required","Default history timers are only available in the local UI preview.");
}

backend::AckResult preview_remove_history(backend::ChatBackend& backend,const std::string& id,bool delete_chat,bool revoke_for_other) {
    if(auto* preview=dynamic_cast<PreviewBackend*>(&backend)) return preview->remove_history(id,delete_chat,revoke_for_other);
    return preview_error<backend::AckResult>("preview_required","History removal simulation is only available in the local UI preview.");
}

std::vector<PreviewReportAttempt> preview_report_attempts(const backend::ChatBackend& backend) {
    if(const auto* preview=dynamic_cast<const PreviewBackend*>(&backend)) return preview->report_attempts();
    return {};
}

std::vector<backend::ContactEntry> preview_blocked_users(const backend::ChatBackend& backend) {
    if (const auto* preview = dynamic_cast<const PreviewBackend*>(&backend)) return preview->blocked_users();
    return {};
}

}

