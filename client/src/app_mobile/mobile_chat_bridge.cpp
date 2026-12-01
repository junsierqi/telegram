#include "presentation/message_media_summary.h"
#include "app_mobile/mobile_chat_bridge.h"

#include <QMetaObject>
#include <QVariantMap>

#include <unordered_map>
#include <utility>

using telegram_like::client::async::QtRequestContext;

namespace {

QString to_q(const std::string& s) { return QString::fromStdString(s); }
std::string to_std(const QString& s) { return s.toStdString(); }

}  // namespace

MobileChatBridge::MobileChatBridge(QObject* parent) : QObject(parent), requests_(this) {
    setStatus(QStringLiteral("Disconnected"));
}

MobileChatBridge::~MobileChatBridge() {
    requests_.invalidate();
    shutting_down_ = true;
    auto previous = std::move(client_);
    if (previous) requests_.run([previous] { previous->disconnect(); });
}

QString MobileChatBridge::currentUserId() const {
    if (!client_) return {};
    return to_q(client_->user_id());
}

QString MobileChatBridge::currentDisplayName() const {
    return display_name_;
}

QString MobileChatBridge::selectedConversationId() const {
    return to_q(store_.selected_conversation_id());
}

bool MobileChatBridge::connected() const noexcept {
    return client_ != nullptr && client_->is_connected();
}

QString MobileChatBridge::statusText() const {
    return status_;
}

void MobileChatBridge::setStatus(const QString& s) {
    if (status_ == s) return;
    status_ = s;
    emit statusChanged();
}

void MobileChatBridge::emitStoreChanged() {
    emit storeChanged();
}

void MobileChatBridge::connectAndLogin(const QString& host, int port,
                                       const QString& user, const QString& password,
                                       const QString& device) {
    requests_.next_generation();
    const bool had_identity = client_ != nullptr || !display_name_.isEmpty();
    auto previous = std::move(client_);
    if (previous) requests_.run([previous] { previous->disconnect(); });
    store_.clear();
    display_name_.clear();
    device_id_.clear();
    if (had_identity) emit identityChanged();
    emit connectedChanged();
    emitStoreChanged();
    setStatus(QStringLiteral("Connecting..."));
    const auto h = to_std(host);
    const auto u = to_std(user);
    const auto pw = to_std(password);
    const auto dev = to_std(device);
    const auto port16 = static_cast<unsigned short>(port);

    requests_.run([this, token = requests_.capture(), h, port16, u, pw, dev] {
        auto next_client = telegram_like::client::backend::make_backend();
        if (next_client) next_client->set_timeout_ms(5000);
        if (!next_client || !next_client->connect(h, port16)) {
            QtRequestContext::post(token, [this] {
                if (shutting_down_) return;
                setStatus(QStringLiteral("Connect failed"));
                emit errorReported(QStringLiteral("connect failed"));
            });
            return;
        }
        const auto auth = next_client->login(u, pw, dev);
        if (!auth.ok) {
            QtRequestContext::post(token, [this, code = auth.error_code, msg = auth.error_message] {
                if (shutting_down_) return;
                setStatus(QStringLiteral("Login failed"));
                emit errorReported(to_q(code + " " + msg));
            });
            return;
        }
        next_client->set_push_handler([this, token](const std::string& type, const std::string& env_json) {
            QtRequestContext::post(token, [this, type, env_json] {
                if (shutting_down_) return;
                store_.apply_push(type, env_json);
                emitStoreChanged();
            });
        });
        next_client->start_heartbeat(10000);
        const auto sync = next_client->conversation_sync();

        QtRequestContext::post(token, [this, auth, sync, h, port16, dev, client = std::move(next_client)] {
            if (shutting_down_) return;
            client_ = client;
            store_.set_account_scope("project://" + h + ":" + std::to_string(port16) + "/" + auth.user_id);
            store_.set_current_user(auth.user_id);
            display_name_ = to_q(auth.display_name);
            device_id_ = to_q(dev);
            if (sync.ok) store_.apply_sync(sync);
            // Auto-select the first conversation so the UI lands somewhere useful.
            const auto convs = store_.conversations();
            if (!convs.empty()) {
                store_.set_selected_conversation(convs.front().conversation_id);
            }
            setStatus(to_q(std::string("Connected as ") + auth.user_id));
            emit identityChanged();
            emit connectedChanged();
            emitStoreChanged();
        });
    });
}

void MobileChatBridge::selectChat(const QString& conversationId) {
    store_.set_selected_conversation(to_std(conversationId));
    emitStoreChanged();
}

void MobileChatBridge::sendMessage(const QString& text) {
    if (!client_ || text.trimmed().isEmpty()) return;
    const auto conv = store_.selected_conversation_id();
    if (conv.empty()) return;
    const auto body = to_std(text);
    const auto pending_id = store_.add_pending_message(conv, body);
    emitStoreChanged();
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, conv, body, pending_id] {
        const auto sent = client->send_message(conv, body);
        QtRequestContext::post(token, [this, conv, pending_id, sent] {
            if (shutting_down_) return;
            if (!sent.ok) {
                store_.fail_pending_message(conv, pending_id, sent.error_code + " " + sent.error_message);
            } else {
                store_.resolve_pending_message(conv, pending_id, sent);
            }
            emitStoreChanged();
        });
    });
}

QVariantList MobileChatBridge::conversationList() const {
    QVariantList out;
    for (const auto& c : store_.conversations()) {
        QVariantMap row;
        row["conversationId"] = to_q(c.conversation_id);
        row["title"] = to_q(c.title.empty() ? c.conversation_id : c.title);
        row["unread"] = static_cast<int>(c.unread_count);
        if (!c.messages.empty()) {
            const auto& last = c.messages.back();
            row["lastSnippet"] = to_q(last.text.size() > 60
                ? last.text.substr(0, 60) + "..." : last.text);
        } else {
            row["lastSnippet"] = QStringLiteral("");
        }
        out.append(row);
    }
    return out;
}

// ---- M120: profile / contacts / devices ----

namespace {
template <typename Result>
QVariantMap remote_error(const Result& r) {
    QVariantMap m;
    m["error_code"] = to_q(r.error_code);
    m["error_message"] = to_q(r.error_message);
    return m;
}
}  // namespace

void MobileChatBridge::refreshProfile() {
    if (!client_) return;
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client] {
        const auto r = client->profile_get();
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("profile " + r.error_code + " " + r.error_message)); return; }
            QVariantMap p;
            p["userId"] = to_q(r.user_id);
            p["username"] = to_q(r.username);
            p["displayName"] = to_q(r.display_name);
            display_name_ = to_q(r.display_name);
            emit identityChanged();
            emit profileReady(p);
        });
    });
}

void MobileChatBridge::saveProfile(const QString& displayName) {
    if (!client_) return;
    const auto name = to_std(displayName);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, name] {
        const auto r = client->profile_update(name);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("save_profile " + r.error_code + " " + r.error_message)); return; }
            QVariantMap p;
            p["userId"] = to_q(r.user_id);
            p["username"] = to_q(r.username);
            p["displayName"] = to_q(r.display_name);
            display_name_ = to_q(r.display_name);
            emit identityChanged();
            emit profileReady(p);
        });
    });
}

void MobileChatBridge::refreshContacts() {
    if (!client_) return;
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client] {
        const auto r = client->list_contacts();
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("contacts " + r.error_code + " " + r.error_message)); return; }
            QVariantList out;
            for (const auto& c : r.contacts) {
                QVariantMap row;
                row["userId"] = to_q(c.user_id);
                row["displayName"] = to_q(c.display_name);
                row["online"] = c.online;
                out.append(row);
            }
            emit contactsReady(out);
        });
    });
}

void MobileChatBridge::addContact(const QString& userId) {
    if (!client_) return;
    const auto uid = to_std(userId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, uid] {
        const auto r = client->add_contact(uid);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("contact_add " + r.error_code + " " + r.error_message)); return; }
            refreshContacts();
        });
    });
}

void MobileChatBridge::removeContact(const QString& userId) {
    if (!client_) return;
    const auto uid = to_std(userId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, uid] {
        const auto r = client->remove_contact(uid);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("contact_remove " + r.error_code + " " + r.error_message)); return; }
            refreshContacts();
        });
    });
}

void MobileChatBridge::searchUsers(const QString& query) {
    if (!client_) return;
    const auto q = to_std(query);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, q] {
        const auto r = client->search_users(q);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("user_search " + r.error_code + " " + r.error_message)); return; }
            QVariantList out;
            for (const auto& u : r.results) {
                QVariantMap row;
                row["userId"] = to_q(u.user_id);
                row["username"] = to_q(u.username);
                row["displayName"] = to_q(u.display_name);
                row["online"] = u.online;
                row["isContact"] = u.is_contact;
                out.append(row);
            }
            emit searchUsersReady(out);
        });
    });
}

void MobileChatBridge::refreshDevices() {
    if (!client_) return;
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client] {
        const auto r = client->list_devices();
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("devices " + r.error_code + " " + r.error_message)); return; }
            QVariantList out;
            for (const auto& d : r.devices) {
                QVariantMap row;
                row["deviceId"] = to_q(d.device_id);
                row["label"] = to_q(d.label);
                row["platform"] = to_q(d.platform);
                row["trusted"] = d.trusted;
                row["active"] = d.active;
                out.append(row);
            }
            emit devicesReady(out);
        });
    });
}

void MobileChatBridge::revokeDevice(const QString& deviceId) {
    if (!client_) return;
    const auto did = to_std(deviceId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, did] {
        const auto r = client->revoke_device(did);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("revoke " + r.error_code + " " + r.error_message)); return; }
            refreshDevices();
        });
    });
}

void MobileChatBridge::updateDeviceTrust(const QString& deviceId, bool trusted) {
    if (!client_) return;
    const auto did = to_std(deviceId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, did, trusted] {
        const auto r = client->update_device_trust(did, trusted);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("trust " + r.error_code + " " + r.error_message)); return; }
            refreshDevices();
        });
    });
}

// ---- M121: server message search / remote-control / attachments ----

void MobileChatBridge::searchMessages(const QString& query) {
    if (!client_) return;
    const auto conv = store_.selected_conversation_id();
    if (conv.empty()) return;
    const auto q = to_std(query);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, conv, q] {
        const auto r = client->search_messages(q, conv);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("search " + r.error_code + " " + r.error_message)); return; }
            QVariantList out;
            for (const auto& m : r.results) {
                QVariantMap row;
                row["messageId"] = to_q(m.message_id);
                row["snippet"] = to_q(m.snippet.empty() ? m.text : m.snippet);
                row["sender"] = to_q(m.sender_user_id);
                row["createdAtMs"] = static_cast<qlonglong>(m.created_at_ms);
                out.append(row);
            }
            emit searchMessagesReady(out);
        });
    });
}

void MobileChatBridge::remoteInvite(const QString& targetDevice) {
    if (!client_) return;
    const auto requester = to_std(device_id_);
    const auto target = to_std(targetDevice);
    if (requester.empty() || target.empty()) return;
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, requester, target] {
        const auto r = client->remote_invite(requester, target);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            QVariantMap p;
            p["remoteSessionId"] = to_q(r.remote_session_id);
            p["state"] = to_q(r.state);
            if (!r.ok) { p["errorCode"] = to_q(r.error_code); p["errorMessage"] = to_q(r.error_message); }
            emit remoteResult(QStringLiteral("invite"), r.ok, p);
        });
    });
}

void MobileChatBridge::remoteApprove(const QString& remoteSessionId) {
    if (!client_) return;
    const auto rs = to_std(remoteSessionId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, rs] {
        const auto r = client->remote_approve(rs);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            QVariantMap p;
            p["remoteSessionId"] = to_q(r.remote_session_id);
            p["state"] = to_q(r.state);
            p["relayEndpoint"] = to_q(r.relay_endpoint);
            if (!r.ok) { p["errorCode"] = to_q(r.error_code); p["errorMessage"] = to_q(r.error_message); }
            emit remoteResult(QStringLiteral("approve"), r.ok, p);
        });
    });
}

void MobileChatBridge::remoteTerminate(const QString& remoteSessionId) {
    if (!client_) return;
    const auto rs = to_std(remoteSessionId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, rs] {
        const auto r = client->remote_terminate(rs);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            QVariantMap p;
            p["remoteSessionId"] = to_q(r.remote_session_id);
            p["state"] = to_q(r.state);
            if (!r.ok) { p["errorCode"] = to_q(r.error_code); p["errorMessage"] = to_q(r.error_message); }
            emit remoteResult(QStringLiteral("terminate"), r.ok, p);
        });
    });
}

void MobileChatBridge::remoteRendezvous(const QString& remoteSessionId) {
    if (!client_) return;
    const auto rs = to_std(remoteSessionId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, rs] {
        const auto r = client->remote_rendezvous_request(rs);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            QVariantMap p;
            p["remoteSessionId"] = to_q(r.remote_session_id);
            p["state"] = to_q(r.state);
            p["relayEndpoint"] = to_q(r.relay_endpoint);
            p["relayKeySet"] = !r.relay_key_b64.empty();
            p["candidates"] = static_cast<int>(r.candidates.size());
            if (!r.ok) { p["errorCode"] = to_q(r.error_code); p["errorMessage"] = to_q(r.error_message); }
            emit remoteResult(QStringLiteral("rendezvous"), r.ok, p);
        });
    });
}

QVariantList MobileChatBridge::selectedAttachments() const {
    QVariantList out;
    const auto* conv = store_.selected_conversation();
    if (conv == nullptr) return out;
    for (const auto& m : conv->messages) {
        if (m.attachment_id.empty()) continue;
        QVariantMap row;
        row["attachmentId"] = to_q(m.attachment_id);
        row["filename"] = to_q(m.filename);
        row["mimeType"] = to_q(m.mime_type);
        row["sizeBytes"] = static_cast<qlonglong>(m.size_bytes);
        row["sender"] = to_q(m.sender_user_id);
        out.append(row);
    }
    return out;
}

void MobileChatBridge::fetchAttachment(const QString& attachmentId) {
    if (!client_) return;
    const auto aid = to_std(attachmentId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, aid] {
        const auto r = client->fetch_attachment(aid);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("fetch " + r.error_code + " " + r.error_message)); return; }
            emit attachmentReady(to_q(r.attachment_id), to_q(r.filename),
                                 to_q(r.mime_type), static_cast<qlonglong>(r.size_bytes));
        });
    });
}

// ---- M122: voice/video calls ----

void MobileChatBridge::callInvite(const QString& calleeUserId,
                                  const QString& calleeDeviceId,
                                  const QString& kind) {
    if (!client_) return;
    const auto u = to_std(calleeUserId);
    const auto d = to_std(calleeDeviceId);
    const auto k = to_std(kind.isEmpty() ? QStringLiteral("audio") : kind);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, u, d, k] {
        const auto r = client->call_invite(u, d, k);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            QVariantMap p;
            p["callId"] = to_q(r.call_id);
            p["state"] = to_q(r.state);
            p["kind"] = to_q(r.kind);
            if (!r.ok) { p["errorCode"] = to_q(r.error_code); p["errorMessage"] = to_q(r.error_message); }
            emit callStateChanged(p);
        });
    });
}

void MobileChatBridge::callAccept(const QString& callId) {
    if (!client_) return;
    const auto id = to_std(callId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, id] {
        const auto r = client->call_accept(id);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            QVariantMap p;
            p["callId"] = to_q(r.call_id);
            p["state"] = to_q(r.state);
            if (!r.ok) { p["errorCode"] = to_q(r.error_code); p["errorMessage"] = to_q(r.error_message); }
            emit callStateChanged(p);
        });
    });
}

void MobileChatBridge::callDecline(const QString& callId) {
    if (!client_) return;
    const auto id = to_std(callId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, id] {
        const auto r = client->call_decline(id);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            QVariantMap p;
            p["callId"] = to_q(r.call_id);
            p["state"] = to_q(r.state);
            if (!r.ok) { p["errorCode"] = to_q(r.error_code); p["errorMessage"] = to_q(r.error_message); }
            emit callStateChanged(p);
        });
    });
}

void MobileChatBridge::callEnd(const QString& callId) {
    if (!client_) return;
    const auto id = to_std(callId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, id] {
        const auto r = client->call_end(id);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            QVariantMap p;
            p["callId"] = to_q(r.call_id);
            p["state"] = to_q(r.state);
            if (!r.ok) { p["errorCode"] = to_q(r.error_code); p["errorMessage"] = to_q(r.error_message); }
            emit callStateChanged(p);
        });
    });
}

// ---- tdesktop account settings / account features parity ----

namespace {

QVariantMap account_settings_map(const telegram_like::client::transport::AccountSettingsResult& r) {
    QVariantMap p;
    p["userId"] = to_q(r.user_id);
    p["notificationsEnabled"] = r.notifications_enabled;
    p["messagePreviewEnabled"] = r.message_preview_enabled;
    p["whoCanAddToGroups"] = to_q(r.who_can_add_to_groups);
    p["phoneNumberVisibility"] = to_q(r.phone_number_visibility);
    p["twoStepVerificationEnabled"] = r.two_step_verification_enabled;
    p["passcodeLockEnabled"] = r.passcode_lock_enabled;
    p["proxyMode"] = to_q(r.proxy_mode);
    p["proxyHost"] = to_q(r.proxy_host);
    p["proxyPort"] = r.proxy_port;
    p["proxySecret"] = to_q(r.proxy_secret);
    return p;
}

QVariantMap account_features_map(const telegram_like::client::transport::AccountFeaturesResult& r) {
    QVariantMap p;
    p["userId"] = to_q(r.user_id);
    p["premium"] = r.premium;
    p["starsBalance"] = r.stars_balance;
    p["walletBalance"] = r.wallet_balance;
    p["giftsAvailable"] = r.gifts_available;
    p["storiesCount"] = r.stories_count;
    p["emojiStatus"] = to_q(r.emoji_status);
    p["lastStoryTitle"] = to_q(r.last_story_title);
    p["lastGiftTitle"] = to_q(r.last_gift_title);
    return p;
}

}  // namespace

void MobileChatBridge::refreshAccountSettings() {
    if (!client_) return;
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client] {
        const auto r = client->account_settings_get();
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("account_settings " + r.error_code + " " + r.error_message)); return; }
            emit accountSettingsReady(account_settings_map(r));
        });
    });
}

void MobileChatBridge::saveAccountSettings(bool notificationsEnabled,
                                           bool messagePreviewEnabled,
                                           const QString& whoCanAddToGroups,
                                           const QString& phoneNumberVisibility,
                                           bool twoStepVerificationEnabled,
                                           bool passcodeLockEnabled,
                                           const QString& proxyMode,
                                           const QString& proxyHost,
                                           int proxyPort,
                                           const QString& proxySecret) {
    if (!client_) return;
    auto client = client_;
    const auto groups = to_std(whoCanAddToGroups);
    const auto phone = to_std(phoneNumberVisibility);
    const auto mode = to_std(proxyMode);
    const auto host = to_std(proxyHost);
    const auto secret = to_std(proxySecret);
    requests_.run([this, token = requests_.capture(), client, notificationsEnabled, messagePreviewEnabled, groups, phone,
                 twoStepVerificationEnabled, passcodeLockEnabled, mode, host, proxyPort, secret] {
        const auto r = client->account_settings_update(
            notificationsEnabled, messagePreviewEnabled, groups, phone,
            twoStepVerificationEnabled, passcodeLockEnabled, mode, host, proxyPort, secret);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("account_settings_save " + r.error_code + " " + r.error_message)); return; }
            emit accountSettingsReady(account_settings_map(r));
        });
    });
}

void MobileChatBridge::refreshAccountFeatures() {
    if (!client_) return;
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client] {
        const auto r = client->account_features_get();
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("account_features " + r.error_code + " " + r.error_message)); return; }
            emit accountFeaturesReady(account_features_map(r));
        });
    });
}

void MobileChatBridge::setEmojiStatus(const QString& emojiStatus) {
    if (!client_) return;
    auto client = client_;
    const auto emoji = to_std(emojiStatus);
    requests_.run([this, token = requests_.capture(), client, emoji] {
        const auto r = client->account_features_update(emoji, "", "", "", "");
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("emoji_status " + r.error_code + " " + r.error_message)); return; }
            emit accountFeaturesReady(account_features_map(r));
        });
    });
}

void MobileChatBridge::publishStory(const QString& title, const QString& text) {
    if (!client_) return;
    auto client = client_;
    const auto t = to_std(title);
    const auto body = to_std(text);
    requests_.run([this, token = requests_.capture(), client, t, body] {
        const auto r = client->account_features_update("", t, body, "", "");
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("story " + r.error_code + " " + r.error_message)); return; }
            emit accountFeaturesReady(account_features_map(r));
        });
    });
}

void MobileChatBridge::sendGift(const QString& title, const QString& recipientUserId) {
    if (!client_) return;
    auto client = client_;
    const auto gift = to_std(title);
    const auto recipient = to_std(recipientUserId);
    requests_.run([this, token = requests_.capture(), client, gift, recipient] {
        const auto r = client->account_features_update("", "", "", gift, recipient);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("gift " + r.error_code + " " + r.error_message)); return; }
            emit accountFeaturesReady(account_features_map(r));
        });
    });
}

QVariantList MobileChatBridge::selectedMessages() const {
    QVariantList out;
    const auto* conv = store_.selected_conversation();
    if (conv == nullptr) return out;
    const auto self = client_ ? client_->user_id() : std::string {};
    // M143: build a quick id->text lookup so reply quotes can render the
    // referenced message inline without QML having to scan the list.
    std::unordered_map<std::string, std::string> id_to_text;
    for (const auto& m : conv->messages) id_to_text[m.message_id] = m.text;
    for (const auto& m : conv->messages) {
        QVariantMap row;
        row["messageId"] = to_q(m.message_id);
        row["sender"] = to_q(m.sender_user_id);
        row["text"] = to_q(m.deleted ? std::string("<deleted>") : m.text);
        row["outgoing"] = (m.sender_user_id == self);
        row["pending"] = (m.delivery_state == "pending");
        row["failed"] = (m.delivery_state == "failed");
        row["createdAtMs"] = static_cast<qlonglong>(m.created_at_ms);
        row["documentMediaKind"] = m.document_media?QString::fromLatin1(telegram_like::client::media::document_media_kind_name(m.document_media->kind).data(),int(telegram_like::client::media::document_media_kind_name(m.document_media->kind).size())):QString();
        row["animatedDocument"] = telegram_like::client::media::is_animation(m.document_media,m.mime_type);
        row["mediaWidth"] = m.document_media?m.document_media->width:0;
        row["mediaHeight"] = m.document_media?m.document_media->height:0;
        row["mediaDurationMs"] = static_cast<qlonglong>(m.document_media?m.document_media->duration_ms:0);
        const bool sticker = !m.deleted&&telegram_like::client::media::is_sticker(m.document_media,m.mime_type);
        row["stickerDocument"] = sticker;
        row["mediaSummary"] = telegram_like::client::presentation::message_media_summary(m).value_or(QString());
        const auto* stickerData = sticker?&*m.document_media->sticker:nullptr;
        row["stickerFormat"] = stickerData?to_q(std::string(telegram_like::client::media::sticker_format_name(stickerData->format))):QString();
        row["stickerSetKind"] = stickerData?to_q(std::string(telegram_like::client::media::sticker_set_kind_name(stickerData->set_kind))):QString();
        row["stickerAlt"] = stickerData?to_q(stickerData->alt):QString();
        row["stickerSetId"] = stickerData?to_q(stickerData->set_id):QString();
        row["stickerPremium"] = stickerData&&stickerData->premium;
        row["stickerTextColor"] = stickerData&&stickerData->text_color;
        // M137: tick category drives the ✓ / ✓✓ / ⌛ / ✕ glyph in ChatPage.qml.
        // Computed once per message via chat::ChatStore::delivery_tick so
        // mobile + desktop stay on the same state machine.
        row["deliveryTick"] = to_q(store_.delivery_tick(conv->conversation_id, m.message_id));
        // M143: surface the reply / forward / reactions / pinned / edit
        // attributes so the QML delegate can render them on parity with
        // desktop's BubbleDelegate.
        row["replyTo"]       = to_q(m.reply_to_message_id);
        row["replyToText"]   = to_q(m.reply_to_message_id.empty()
                                    ? std::string()
                                    : id_to_text.count(m.reply_to_message_id)
                                        ? id_to_text[m.reply_to_message_id]
                                        : std::string("(") + m.reply_to_message_id + ")");
        row["forwardedFrom"] = to_q(!m.forwarded_from_name.empty() ? m.forwarded_from_name : m.forwarded_from_sender_user_id.empty()
                                    ? m.forwarded_from_conversation_id
                                    : m.forwarded_from_sender_user_id);
        row["reactions"]     = to_q(m.reaction_summary);
        row["pinned"]        = m.pinned;
        row["edited"]        = m.edited;
        row["deleted"]       = m.deleted;
        out.append(row);
    }
    return out;
}

// ---- M143 mobile message actions ----

void MobileChatBridge::replyMessage(const QString& targetMessageId, const QString& text) {
    if (!client_ || text.trimmed().isEmpty()) return;
    const auto conv = store_.selected_conversation_id();
    if (conv.empty()) return;
    const auto target = to_std(targetMessageId);
    const auto body = to_std(text);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, conv, target, body] {
        const auto sent = client->reply_message(conv, target, body);
        QtRequestContext::post(token, [this, sent, conv] {
            if (shutting_down_) return;
            if (!sent.ok) { emit errorReported(to_q("reply " + sent.error_code + " " + sent.error_message)); return; }
            // The message gets fanned back via push; nothing more to do here.
            (void)conv;
            emitStoreChanged();
        });
    });
}

void MobileChatBridge::forwardMessage(const QString& sourceMessageId,
                                      const QString& destinationConversationId) {
    if (!client_) return;
    const auto src_conv = store_.selected_conversation_id();
    if (src_conv.empty()) return;
    const auto src_id = to_std(sourceMessageId);
    auto dest = to_std(destinationConversationId);
    if (dest.empty()) dest = src_conv;  // forward into the same chat by default
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, src_conv, src_id, dest] {
        const auto sent = client->forward_message(src_conv, src_id, dest);
        QtRequestContext::post(token, [this, sent] {
            if (shutting_down_) return;
            if (!sent.ok) { emit errorReported(to_q("forward " + sent.error_code + " " + sent.error_message)); return; }
            emitStoreChanged();
        });
    });
}

void MobileChatBridge::toggleReaction(const QString& messageId, const QString& emoji) {
    if (!client_ || emoji.isEmpty()) return;
    const auto conv = store_.selected_conversation_id();
    if (conv.empty()) return;
    const auto mid = to_std(messageId);
    const auto e = to_std(emoji);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, conv, mid, e] {
        const auto r = client->toggle_reaction(conv, mid, e);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("react " + r.error_code + " " + r.error_message)); return; }
            store_.apply_reaction_summary(r.conversation_id, r.message_id, r.reaction_summary);
            emitStoreChanged();
        });
    });
}

void MobileChatBridge::pinMessage(const QString& messageId, bool pinned) {
    if (!client_) return;
    const auto conv = store_.selected_conversation_id();
    if (conv.empty()) return;
    const auto mid = to_std(messageId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, conv, mid, pinned] {
        const auto r = client->set_message_pin(conv, mid, pinned);
        QtRequestContext::post(token, [this, r] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("pin " + r.error_code + " " + r.error_message)); return; }
            store_.apply_pin_state(r.conversation_id, r.message_id, r.pinned);
            emitStoreChanged();
        });
    });
}

void MobileChatBridge::editMessage(const QString& messageId, const QString& newText) {
    if (!client_) return;
    const auto conv = store_.selected_conversation_id();
    if (conv.empty()) return;
    const auto mid = to_std(messageId);
    const auto body = to_std(newText);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, conv, mid, body] {
        const auto r = client->edit_message(conv, mid, body);
        QtRequestContext::post(token, [this, r, conv, mid] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("edit " + r.error_code + " " + r.error_message)); return; }
            store_.apply_message_edited(conv, mid, r.text);
            emitStoreChanged();
        });
    });
}

void MobileChatBridge::deleteMessage(const QString& messageId) {
    if (!client_) return;
    const auto conv = store_.selected_conversation_id();
    if (conv.empty()) return;
    const auto mid = to_std(messageId);
    auto client = client_;
    requests_.run([this, token = requests_.capture(), client, conv, mid] {
        const auto r = client->delete_message(conv, mid);
        QtRequestContext::post(token, [this, r, conv, mid] {
            if (shutting_down_) return;
            if (!r.ok) { emit errorReported(to_q("delete " + r.error_code + " " + r.error_message)); return; }
            // Apply locally; the server fanout will redundantly land later.
            store_.apply_message_deleted(conv, mid);
            emitStoreChanged();
        });
    });
}
