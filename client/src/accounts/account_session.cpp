#include "accounts/account_session.h"

#include "transport/json_value.h"
#include "transport/control_plane_client.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace telegram_like::client::accounts {
namespace {
const chat::Conversation* find_conversation(const chat::ChatStore& store, const std::string& id) {
    const auto& peers = store.conversation_view();
    const auto found = std::find_if(peers.begin(), peers.end(), [&](const auto& peer) {
        return peer.conversation_id == id;
    });
    return found == peers.end() ? nullptr : &*found;
}
} // namespace

std::shared_ptr<AccountSession> AccountSession::adopt(std::string key,
        std::shared_ptr<backend::ChatBackend> provider, backend::LoginResult authentication,
        chat::ChatStore canonical_view) {
    if (key.empty() || key.size() > 512 || !provider || !authentication.ok
            || authentication.user_id.empty() || authentication.session_id.empty()
            || provider->user_id() != authentication.user_id
            || provider->session_id() != authentication.session_id || !provider->is_connected()
            || canonical_view.current_user_id() != authentication.user_id
            || canonical_view.account_scope().empty()) {
        return {};
    }
    return std::shared_ptr<AccountSession>(new AccountSession(std::move(key), std::move(provider),
        std::move(authentication), std::move(canonical_view)));
}

AccountSession::AccountSession(std::string key, std::shared_ptr<backend::ChatBackend> provider,
        backend::LoginResult authentication, chat::ChatStore canonical_view)
    : key_(std::move(key)), provider_(std::move(provider)), authentication_(std::move(authentication)),
      store_(std::move(canonical_view)) {
    store_.set_selected_read_active(false);
    store_.set_selected_conversation({});
}

AccountSession::~AccountSession() {
    retire();
}

bool AccountSession::binding_matches() const {
    return provider_ && provider_->user_id() == authentication_.user_id
        && provider_->session_id() == authentication_.session_id;
}

bool AccountSession::owns_identity() const {
    return !retired_ && binding_matches() && store_.current_user_id() == authentication_.user_id;
}

bool AccountSession::owns_local_identity() const {
    const bool closed = provider_ && !provider_->is_connected()
        && provider_->user_id().empty() && provider_->session_id().empty();
    return !retired_ && (binding_matches() || closed) && store_.current_user_id() == authentication_.user_id;
}

const backend::AccountFeaturesResult* AccountSession::account_features() const {
    return owns_local_identity() && account_features_.ok && account_features_scope_ == store_.account_scope()
        ? &account_features_ : nullptr;
}

bool AccountSession::settle_account_features(
        const std::string& scope, const backend::AccountFeaturesResult& features) {
    if (!valid() || scope != store_.account_scope() || !features.ok || features.user_id != authentication_.user_id) {
        return false;
    }
    account_features_ = features;
    account_features_scope_ = scope;
    return true;
}

bool AccountSession::valid() const {
    return owns_identity() && provider_->is_connected();
}

const backend::NotificationRules* AccountSession::notification_rules() const {
    return owns_identity() && notification_rules_.ok && notification_rules_scope_ == store_.account_scope()
        ? &notification_rules_ : nullptr;
}

bool AccountSession::settle_notification_rules(const std::string& scope,
        const backend::NotificationRules& rules) {
    if (!owns_identity() || scope.empty() || scope != store_.account_scope() || !rules.ok || rules.revision < 0) {
        return false;
    }
    const auto* previous = notification_rules();
    if (previous && rules.revision < previous->revision) {
        return false;
    }
    notification_rules_ = rules;
    notification_rules_scope_ = scope;
    return true;
}

bool AccountSession::inbox_tail_loaded(const std::string& conversation_id) const {
    const auto* peer = find_conversation(store_, conversation_id);
    return peer && (peer->last_message_id.empty()
        || std::any_of(peer->messages.begin(), peer->messages.end(), [&](const auto& message) {
            return message.message_id == peer->last_message_id;
        }));
}

std::string AccountSession::read_target(const std::string& conversation_id) const {
    if (!valid() || !inbox_tail_loaded(conversation_id)) {
        return {};
    }
    const auto* peer = find_conversation(store_, conversation_id);
    const auto incoming = std::find_if(peer->messages.rbegin(), peer->messages.rend(), [&](const auto& message) {
        return !message.scheduled && !message.deleted && !message.message_id.empty()
            && message.sender_user_id != authentication_.user_id && !message.message_id.starts_with("local_")
            && message.delivery_state != "pending" && message.delivery_state != "failed";
    });
    if (incoming == peer->messages.rend()) {
        return {};
    }
    for (const auto& marker : peer->read_markers) {
        if (marker.user_id == authentication_.user_id
                && std::any_of(std::prev(incoming.base()), peer->messages.end(), [&](const auto& message) {
                    return message.message_id == marker.last_read_message_id;
                })) {
            return {};
        }
    }
    return incoming->message_id;
}

bool AccountSession::settle_mentions(const std::string& scope, const backend::MessageMentionsResult& result) {
    return valid() && scope == store_.account_scope() && store_.apply_message_mentions(result);
}

bool AccountSession::settle_read(const std::string& scope, const std::string& conversation_id,
        const backend::ConversationReadResult& result) {
    if (!valid() || store_.account_scope() != scope || conversation_id.empty() || !result.ok
            || result.conversation_id != conversation_id || result.last_read_message_id.empty()
            || !find_conversation(store_, conversation_id)) {
        return false;
    }
    if (result.unread_state) {
        const auto& state = *result.unread_state;
        if (state.user_id != authentication_.user_id || state.conversation_id != conversation_id
                || state.unread_count < 0 || state.version < 0) {
            return false;
        }
    }
    if (result.preferences_state && !settle_preferences(scope, conversation_id, result)) {
        return false;
    }
    if (result.unread_state) {
        // Independent preference ordering also preserves a newer manual mark.
        store_.apply_unread_state(*result.unread_state);
    } else if (store_.last_history_message_id(conversation_id) == result.last_read_message_id) {
        store_.mark_conversation_read(conversation_id, result.last_read_message_id);
    }
    return true;
}

bool AccountSession::settle_preferences(const std::string& scope, const std::string& conversation_id,
        const backend::AckResult& result) {
    if (!valid() || store_.account_scope() != scope || !result.ok || !result.preferences_state
            || !find_conversation(store_, conversation_id)) {
        return false;
    }
    const auto& state = *result.preferences_state;
    if (state.user_id != authentication_.user_id || state.conversation_id != conversation_id
            || state.version < 0 || state.muted_until_ms < -9007199254740991LL
            || state.muted_until_ms > 9007199254740991LL) {
        return false;
    }
    store_.apply_preferences_state(state);
    return true;
}

template <typename Intent>
bool AccountSession::settle_send(const std::string& scope, const Intent& intent,
        const backend::MessageResult& result, bool allow_disconnected) {
    if (!(allow_disconnected ? owns_local_identity() : valid())
            || store_.account_scope() != scope || intent.sender_user_id != authentication_.user_id) {
        return false;
    }
    if (result.ok) {
        if (result.request_id != intent.request_id || result.sender_user_id != authentication_.user_id
                || result.conversation_id != intent.conversation_id || result.message_id.empty()) {
            return false;
        }
        store_.resolve_pending_message(intent.conversation_id, intent.local_message_id, result);
    } else {
        store_.fail_pending_message(intent.conversation_id, intent.local_message_id,
            result.error_code + " " + result.error_message);
    }
    return true;
}

bool AccountSession::settle_text_send(const std::string& scope, const chat::PendingTextSend& intent,
        const backend::MessageResult& result) {
    const auto pending = store_.pending_text_send(intent.conversation_id, intent.local_message_id);
    return pending && pending->request_id == intent.request_id && settle_send(scope, intent, result, false);
}

bool AccountSession::settle_attachment_send(const std::string& scope, const chat::PendingAttachmentSend& intent,
        const backend::MessageResult& result) {
    const auto pending = store_.pending_attachment_send(intent.conversation_id, intent.local_message_id);
    if (!pending || pending->request_id != intent.request_id || pending->body_key != intent.body_key
            || !chat::valid_pending_attachment_send(intent)) {
        return false;
    }
    if (result.ok && !store_.attachment_comment_confirmed(*pending)) {
        return false;
    }
    return settle_send(scope, intent, result, true)
        && (!result.ok || !store_.pending_attachment_send(intent.conversation_id, intent.local_message_id));
}

bool AccountSession::settle_photo_album_send(const std::string& scope, const chat::PendingPhotoAlbumSend& intent,
        const backend::PhotoAlbumSendResult& result) {
    if (!owns_local_identity() || scope != store_.account_scope() || intent.account_scope != scope
            || intent.sender_user_id != authentication_.user_id || !chat::valid_pending_photo_album_send(intent)
            || (!result.request_id.empty() && result.request_id != intent.request_id)
            || (!result.conversation_id.empty() && result.conversation_id != intent.conversation_id)) {
        return false;
    }
    return result.ok ? store_.resolve_pending_photo_album_send(intent, result)
        : store_.fail_pending_photo_album_send(intent, result.error_code + " " + result.error_message);
}

bool AccountSession::settle_photo_album_forward(const std::string& scope,
        const chat::PendingPhotoAlbumForward& intent, const backend::PhotoAlbumForwardResult& result) {
    if (!owns_local_identity() || scope != store_.account_scope() || intent.account_scope != scope
            || intent.sender_user_id != authentication_.user_id || !chat::valid_pending_photo_album_forward(intent)
            || (!result.request_id.empty() && result.request_id != intent.request_id)
            || (!result.conversation_id.empty() && result.conversation_id != intent.conversation_id)) {
        return false;
    }
    return result.ok ? store_.resolve_pending_photo_album_forward(intent, result)
        : store_.fail_pending_photo_album_forward(intent, result.error_code + " " + result.error_message);
}

bool AccountSession::settle_photo_album_forward_comment(const std::string& scope,
        const chat::PendingPhotoAlbumForward& intent, const backend::MessageResult& result) {
    if (!owns_local_identity() || scope != store_.account_scope() || intent.account_scope != scope
            || intent.sender_user_id != authentication_.user_id) {
        return false;
    }
    const auto comment = store_.pending_photo_album_forward_comment(intent);
    if (!comment || !settle_send(scope, *comment, result, true)) {
        return false;
    }
    return result.ok ? store_.photo_album_forward_ready(intent)
        : store_.fail_pending_photo_album_forward(intent, result.error_code + " " + result.error_message);
}

bool AccountSession::settle_message_forward(const std::string& scope,
        const chat::PendingMessageForward& intent, const backend::MessageResult& result) {
    if (!owns_local_identity() || scope != store_.account_scope() || intent.account_scope != scope
            || intent.sender_user_id != authentication_.user_id || !chat::valid_pending_message_forward(intent)
            || (!result.request_id.empty() && result.request_id != intent.request_id)
            || (!result.conversation_id.empty() && result.conversation_id != intent.conversation_id)) {
        return false;
    }
    return result.ok ? store_.resolve_pending_message_forward(intent, result)
        : store_.fail_pending_message_forward(intent, result.error_code + " " + result.error_message);
}

bool AccountSession::settle_message_forward_comment(const std::string& scope,
        const chat::PendingMessageForward& intent, const backend::MessageResult& result) {
    if (!owns_local_identity() || scope != store_.account_scope() || intent.account_scope != scope
            || intent.sender_user_id != authentication_.user_id) {
        return false;
    }
    const auto comment = store_.pending_message_forward_comment(intent);
    if (!comment || !settle_send(scope, *comment, result, true)) {
        return false;
    }
    return result.ok ? store_.message_forward_ready(intent)
        : store_.fail_pending_message_forward(intent, result.error_code + " " + result.error_message);
}

bool AccountSession::accepts_push(const std::string& type, const std::string& envelope) const {
    if (retired_) {
        return false;
    }
    const bool closed_binding = provider_ && !provider_->is_connected()
        && provider_->user_id().empty() && provider_->session_id().empty();
    if (!binding_matches() && !closed_binding) {
        return false;
    }
    transport::JsonValue value;
    if (!transport::JsonParser(envelope).parse(value) || !value.is_object()) {
        return false;
    }
    const auto& fields = *value.as_object();
    return transport::string_or_empty(fields, "type") == type
        && transport::string_or_empty(fields, "session_id") == authentication_.session_id;
}

chat::ChatStore AccountSession::fork_view() {
    return store_.fork_view();
}

void AccountSession::apply_background_push(const std::string& type, const std::string& envelope) {
    if (store_.current_user_id() != authentication_.user_id || !accepts_push(type, envelope)) {
        return;
    }
    if (type == "notification_rules_changed") {
        if (const auto rules = transport::parse_notification_rules_event(
                envelope, authentication_.session_id, authentication_.user_id)) {
            settle_notification_rules(store_.account_scope(), *rules);
        }
        return;
    }
    if (type == "conversation_access_revoked") {
        transport::JsonValue value;
        if (!transport::JsonParser(envelope).parse(value) || !value.is_object()) {
            return;
        }
        const auto* payload = transport::find_member(*value.as_object(), "payload");
        if (!payload || !payload->is_object()) {
            return;
        }
        const auto peer = transport::string_or_empty(*payload->as_object(), "conversation_id");
        if (!peer.empty()) {
            backend::SyncResult removed;
            removed.ok = true;
            removed.removed_conversation_ids.push_back(peer);
            store_.apply_incremental_sync(removed);
        }
        return;
    }
    if (type == "scheduled_messages_response") {
        store_.apply_scheduled_snapshot(transport::parse_scheduled_messages_event(envelope));
        return;
    }
    store_.apply_push(type, envelope);
}

bool AccountSession::retire() noexcept {
    if (retired_) {
        return true;
    }
    retired_ = true;
    notification_rules_ = {};
    notification_rules_scope_.clear();
    account_features_ = {};
    account_features_scope_.clear();
    try {
        // A stale owner must not disconnect a provider rebound to another identity.
        if (binding_matches()) {
            provider_->set_push_handler({});
            provider_->disconnect();
        }
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace telegram_like::client::accounts
