#include "app_desktop/accounts/account_runtime.h"

#include "transport/json_value.h"
#include "app_desktop/history/message_mentions_controller.h"

#include <QPointer>
#include <QTimer>
#include <QVariant>
#include <algorithm>
#include <chrono>
#include <exception>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {
long long read_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool retryable_read_error(const std::string& code) {
    return code != "bad_response" && code != "unsupported_provider" && code != "unknown_message_type"
        && code != "unknown_message" && code != "unknown_conversation"
        && code != "conversation_access_denied" && code != "invalid_session" && code != "stale_account";
}
} // namespace

AccountRuntime::AccountRuntime(std::shared_ptr<accounts::AccountSession> session,
        AccountConnection connection, std::string identifier)
    : session_(std::move(session)), connection_(std::move(connection)),
      identifier_(std::move(identifier)), events_(this) {
    read_retry_timer_ = new QTimer(this);
    read_retry_timer_->setSingleShot(true);
    read_retry_timer_->setObjectName("accountReadRetry");
    mention_reads = new MessageMentionsController(this, session_, [this] {
        if (mention_settled) {
            mention_settled();
        }
    });
}

AccountRuntime::~AccountRuntime() {
    events_.invalidate();
    prepared_.reset();
    session_->retire();
}

AccountRuntimes::AccountRuntimes(QObject* parent) : QObject(parent), activation_requests_(this) {}
AccountRuntimes::~AccountRuntimes() {
    activation_requests_.invalidate();
    push = {};
    retired = {};
    draft_error = {};
    persist_drafts = {};
    drafts_settled = {};
    read_settled = {};
    view_pinned = {};
    clear();
}

std::shared_ptr<AccountRuntime> AccountRuntimes::find(const QString& key) const {
    return accounts_.value(key);
}
std::shared_ptr<AccountRuntime> AccountRuntimes::find(
        const std::shared_ptr<backend::ChatBackend>& provider) const {
    for (const auto& runtime : accounts_) {
        if (runtime->session()->provider() == provider) {
            return runtime;
        }
    }
    return {};
}
std::vector<std::shared_ptr<AccountRuntime>> AccountRuntimes::all() const {
    std::vector<std::shared_ptr<AccountRuntime>> result;
    result.reserve(accounts_.size());
    for (const auto& runtime : accounts_) {
        result.push_back(runtime);
    }
    std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
        return left->last_used_ > right->last_used_;
    });
    return result;
}

std::optional<QString> AccountRuntimes::admission_eviction(const QString& key) const {
    if (key.isEmpty()) {
        return std::nullopt;
    }
    const auto existing = find(key);
    if (existing && existing->property("logoutPending").toBool()) {
        return std::nullopt;
    }
    constexpr qsizetype maximum_live_accounts = 16;
    if (existing || accounts_.size() < maximum_live_accounts) {
        return QString();
    }
    QString eviction_key;
    std::uint64_t oldest_used = 0;
    for (auto current = accounts_.cbegin(); current != accounts_.cend(); ++current) {
        if (current.key() != active_ && !current.value()->property("logoutPending").toBool()
                && !current.value()->session()->store().has_dirty_local_drafts()
                && (!view_pinned || !view_pinned(current.key()))
                && (eviction_key.isEmpty() || current.value()->last_used_ < oldest_used)) {
            eviction_key = current.key();
            oldest_used = current.value()->last_used_;
        }
    }
    if (eviction_key.isEmpty()) {
        return std::nullopt;
    }
    return eviction_key;
}

bool AccountRuntimes::can_adopt(const QString& key) const {
    return admission_eviction(key).has_value();
}

std::shared_ptr<AccountRuntime> AccountRuntimes::adopt(const QString& key,
        const AccountActivation& activation, chat::ChatStore canonical_view,
        std::unique_ptr<PreparedAccountSession>& prepared) {
    const auto eviction_key = admission_eviction(key);
    if (!eviction_key) {
        // Refuse before an owning AccountSession could retire the incoming provider.
        return {};
    }
    const auto existing = find(key);
    if (existing && activation.authentication.ok && existing->session()->provider() == activation.provider
            && existing->session()->authentication().user_id == activation.authentication.user_id
            && existing->session()->authentication().session_id == activation.authentication.session_id
            && activation.provider->session_id() == activation.authentication.session_id
            && activation.provider->user_id() == activation.authentication.user_id
            && canonical_view.current_user_id() == activation.authentication.user_id
            && !canonical_view.account_scope().empty()) {
        canonical_view.set_selected_read_active(false);
        canonical_view.set_selected_conversation({});
        existing->session()->store() = std::move(canonical_view);
        return existing;
    }
    if (const auto bound = find(activation.provider);
            bound && QString::fromStdString(bound->session()->key()) != key) {
        return {};
    }
    const bool preserve_pending = existing && activation.authentication.ok && activation.provider
        && activation.provider->user_id() == activation.authentication.user_id
        && activation.provider->session_id() == activation.authentication.session_id
        && existing->session()->authentication().user_id == activation.authentication.user_id
        && existing->session()->authentication().session_id == activation.authentication.session_id
        && existing->session()->store().account_scope() == canonical_view.account_scope()
        && existing->connection().provider == activation.connection.provider
        && existing->connection().host == activation.connection.host
        && existing->connection().port == activation.connection.port
        && existing->connection().tls == activation.connection.tls
        && existing->connection().insecure_skip_verify == activation.connection.insecure_skip_verify
        && existing->connection().server_name == activation.connection.server_name;
    if (preserve_pending && !existing->transport_idle()) {
        return {};
    }
    if (preserve_pending) {
        const auto local_drafts = existing->session()->store().local_drafts();
        for (const auto& [peer, local] : local_drafts) {
            if (local.dirty) {
                (void)canonical_view.stage_local_draft(local.draft);
            }
        }
    }
    auto session = accounts::AccountSession::adopt(key.toStdString(), activation.provider,
                                                  activation.authentication, std::move(canonical_view));
    if (!session) {
        return {};
    }
    auto pending_reads = preserve_pending ? std::move(existing->reads_) : sync::ReadAcknowledgementQueue{};
    auto desired_drafts = preserve_pending ? std::move(existing->desired_drafts_)
        : QHash<QString, backend::ConversationDraft>{};
    auto pending_drafts = preserve_pending ? std::move(existing->pending_drafts_)
        : QHash<QString, chat::LocalDraftState>{};
    erase(key, AccountRetirement::TransportReplacement);
    if (!eviction_key->isEmpty()) {
        erase(*eviction_key, AccountRetirement::CapacityEviction);
    }
    auto runtime = std::shared_ptr<AccountRuntime>(new AccountRuntime(std::move(session),
        activation.connection, activation.identifier));
    runtime->reads_ = std::move(pending_reads);
    runtime->desired_drafts_ = std::move(desired_drafts);
    runtime->pending_drafts_ = std::move(pending_drafts);
    runtime->last_used_ = ++sequence_;
    accounts_.insert(key, runtime);
    const QPointer<AccountRuntimes> owner(this);
    const std::weak_ptr<AccountRuntime> weak(runtime);
    runtime->mention_settled = [owner, weak] {
        if (const auto entry = weak.lock(); owner && entry
                && owner->find(QString::fromStdString(entry->session()->key())) == entry
                && owner->read_settled) {
            owner->read_settled(entry);
        }
    };
    QObject::connect(runtime->read_retry_timer_, &QTimer::timeout, this, [owner, weak] {
        if (const auto entry = weak.lock(); owner && entry
                && owner->find(QString::fromStdString(entry->session()->key())) == entry) {
            owner->drain_reads(entry);
        }
    });
    const auto forward = [owner, weak](const std::string& type, const std::string& envelope) {
        if (const auto entry = weak.lock(); owner && entry) {
            owner->receive(entry, type, envelope);
        }
    };
    if (prepared && prepared->provider() == activation.provider) {
        runtime->prepared_ = std::move(prepared);
        runtime->prepared_->accept(forward);
    } else {
        const auto token = runtime->events_.capture();
        activation.provider->set_push_handler([token, forward](const std::string& type,
                                                               const std::string& envelope) {
            async::QtRequestContext::post(token, [forward, type, envelope] { forward(type, envelope); });
        });
    }
    if (preserve_pending) {
        (void)retry_drafts(activation.provider);
        if (owner && owner->find(key) == runtime) {
            owner->drain_reads(runtime);
        }
    }
    return runtime;
}

void AccountRuntimes::receive(const std::shared_ptr<AccountRuntime>& runtime,
        const std::string& type, const std::string& envelope) {
    const auto key = QString::fromStdString(runtime->session()->key());
    if (find(key) != runtime || !runtime->session()->accepts_push(type, envelope)) {
        return;
    }
    const QPointer<AccountRuntimes> owner(this);
    const auto handler = push;
    if (handler) {
        handler(runtime, type, envelope);
    } else {
        runtime->session()->apply_background_push(type, envelope);
    }
    if (!owner || owner->find(key) != runtime) {
        return;
    }
    if (type == "conversation_access_revoked" || type == "conversation_history_updated"
            || type == "saved_messages_history_updated") {
        transport::JsonValue value;
        if (transport::JsonParser(envelope).parse(value) && value.is_object()) {
            const auto* payload = transport::find_member(*value.as_object(), "payload");
            const auto peer = payload && payload->is_object()
                ? transport::string_or_empty(*payload->as_object(), "conversation_id") : std::string();
            const auto& peers = runtime->session()->store().conversation_view();
            if (!peer.empty() && std::none_of(peers.begin(), peers.end(), [&](const auto& current) {
                    return current.conversation_id == peer;
                })) {
                runtime->reads_.forget(peer);
                owner->drain_reads(runtime);
            }
        }
    }
}

bool AccountRuntimes::dispatch(const std::shared_ptr<backend::ChatBackend>& provider,
        const std::string& type, const std::string& envelope) {
    if (const auto runtime = find(provider)) {
        receive(runtime, type, envelope);
        return true;
    }
    return false;
}
void AccountRuntimes::set_active(const QString& key) {
    active_ = key;
    if (const auto runtime = find(key)) {
        runtime->last_used_ = ++sequence_;
    }
}
void AccountRuntimes::erase(const QString& key, AccountRetirement reason) {
    if (activation_target_ == key) {
        cancel_activation();
    }
    const auto runtime = accounts_.take(key);
    if (!runtime) {
        return;
    }
    runtime->events_.invalidate();
    runtime->read_retry_timer_->stop();
    runtime->reads_ = {};
    runtime->read_worker_active_ = false;
    runtime->session()->retire();
    if (active_ == key) {
        active_.clear();
    }
    const auto notify = retired;
    if (notify) {
        notify(key, reason);
    }
}
void AccountRuntimes::clear(AccountRetirement reason) {
    cancel_activation();
    const auto keys = accounts_.keys();
    for (const auto& key : keys) {
        erase(key, reason);
    }
}
void AccountRuntimes::cancel_activation() {
    activation_requests_.next_generation();
    activation_target_.clear();
    activating_ = false;
}

bool AccountRuntimes::queue_drafts(const std::shared_ptr<backend::ChatBackend>& provider,
        const QHash<QString, backend::ConversationDraft>& drafts) {
    const auto runtime = find(provider);
    if (!runtime || !runtime->session()->owns_identity()) {
        return false;
    }
    for (const auto& draft : drafts) {
        if (!draft.conversation_id.empty()) {
            const auto peer = QString::fromStdString(draft.conversation_id);
            runtime->desired_drafts_.insert(peer, draft);
            (void)runtime->session()->store().stage_local_draft(draft);
        }
    }
    return retry_drafts(provider);
}

bool AccountRuntimes::retry_drafts(const std::shared_ptr<backend::ChatBackend>& provider) {
    const auto runtime = find(provider);
    if (!runtime || !runtime->session()->owns_identity()) {
        return false;
    }
    const QPointer<AccountRuntimes> owner(this);
    const auto persist = persist_drafts;
    const bool persisted = !persist || persist(runtime);
    if (!owner || owner->find(provider) != runtime || !runtime->session()->owns_identity()) {
        return true;
    }
    if (!persisted) {
        const auto notify = draft_error;
        if (notify) {
            notify(runtime);
        }
        return true;
    }
    for (const auto& [peer, local] : runtime->session()->store().local_drafts()) {
        if (local.dirty) {
            runtime->desired_drafts_.insert(QString::fromStdString(peer), local.draft);
            runtime->pending_drafts_.insert(QString::fromStdString(peer), local);
        }
    }
    drain_drafts(runtime);
    return true;
}

void AccountRuntimes::drain_drafts(const std::shared_ptr<AccountRuntime>& runtime) {
    if (runtime->draft_worker_active_ || runtime->property("proxyReconnectWorking").toBool()
            || runtime->pending_drafts_.isEmpty() || !runtime->session()->valid()) {
        return;
    }
    runtime->draft_worker_active_ = true;
    auto pending = std::exchange(runtime->pending_drafts_, {});
    const auto provider = runtime->session()->provider();
    const auto token = runtime->events_.capture();
    const QPointer<AccountRuntimes> owner(this);
    const auto weak = std::weak_ptr<AccountRuntime>(runtime);
    runtime->events_.run([owner, weak, token, provider, pending = std::move(pending)] {
        bool failed = false;
        std::vector<std::pair<std::string, std::uint64_t>> acknowledged;
        try {
            for (const auto& local : pending) {
                const auto& draft = local.draft;
                const auto result = draft.formatting.empty()
                    ? provider->save_draft(draft.conversation_id, draft.text, draft.reply_to_message_id)
                    : provider->save_formatted_draft(draft);
                failed |= !result.ok;
                if (result.ok) {
                    acknowledged.emplace_back(draft.conversation_id, local.revision);
                }
            }
        } catch (const std::exception&) {
            failed = true;
        }
        async::QtRequestContext::post(token, [owner, weak, provider, failed, acknowledged = std::move(acknowledged)] {
            const auto entry = weak.lock();
            if (!owner || !entry || owner->find(QString::fromStdString(entry->session()->key())) != entry) {
                return;
            }
            entry->draft_worker_active_ = false;
            if (!entry->session()->owns_identity()) {
                return;
            }
            for (const auto& [peer, revision] : acknowledged) {
                (void)entry->session()->store().acknowledge_local_draft(peer, revision);
            }
            const auto settled = owner->drafts_settled;
            if (settled) {
                settled(entry);
            }
            if (!owner || owner->find(provider) != entry || !entry->session()->owns_identity()) {
                return;
            }
            const auto notify = owner->draft_error;
            if (failed && notify) {
                notify(entry);
            }
            if (owner && owner->find(QString::fromStdString(entry->session()->key())) == entry) {
                owner->drain_drafts(entry);
            }
        });
    });
}

bool AccountRuntimes::queue_read(const std::shared_ptr<backend::ChatBackend>& provider,
        const std::string& conversation_id, const std::string& message_id) {
    const auto runtime = find(provider);
    if (!runtime || !runtime->session()->valid() || message_id.empty()
            || runtime->session()->read_target(conversation_id) != message_id) {
        return false;
    }
    const bool queued = runtime->reads_.observe(conversation_id, message_id, read_now_ms());
    drain_reads(runtime);
    return queued;
}

void AccountRuntimes::drain_reads(const std::shared_ptr<AccountRuntime>& runtime) {
    if (runtime->read_worker_active_ || runtime->property("proxyReconnectWorking").toBool()) {
        return;
    }
    runtime->read_retry_timer_->stop();
    if (!runtime->reads_.has_pending()) {
        return;
    }
    const auto session = runtime->session();
    if (!session->valid()) {
        if (!session->provider()->is_connected()) {
            runtime->read_retry_timer_->start(1000);
        }
        return;
    }
    const auto now = read_now_ms();
    const auto attempt = runtime->reads_.begin(now);
    if (!attempt) {
        if (const auto due = runtime->reads_.next_due_ms()) {
            runtime->read_retry_timer_->start(int((std::clamp)(*due - now, 1LL, 30000LL)));
        }
        return;
    }
    runtime->read_worker_active_ = true;
    const auto provider = session->provider();
    const auto scope = session->store().account_scope();
    const auto token = runtime->events_.capture();
    const QPointer<AccountRuntimes> owner(this);
    const std::weak_ptr<AccountRuntime> weak(runtime);
    runtime->events_.run([owner, weak, token, provider, scope, attempt = *attempt] {
        backend::ConversationReadResult result;
        try {
            result = provider->mark_read_with_state(attempt.conversation_id, attempt.message_id);
        } catch (...) {
            result.ok = false;
            result.unread_state.reset();
            result.error_code = "transport_error";
        }
        async::QtRequestContext::post(token, [owner, weak, scope, attempt, result = std::move(result)] {
            const auto entry = weak.lock();
            if (!owner || !entry || owner->find(QString::fromStdString(entry->session()->key())) != entry) {
                return;
            }
            entry->read_worker_active_ = false;
            const bool current = entry->reads_.accepts(attempt);
            const bool accepted = current && entry->session()->settle_read(scope, attempt.conversation_id, result);
            const auto error = result.ok && !accepted ? std::string("stale_account") : result.error_code;
            entry->reads_.complete(attempt, accepted, retryable_read_error(error), read_now_ms());
            entry->setProperty("readSyncError", accepted ? QString() : QString::fromStdString(error));
            const auto notify = owner->read_settled;
            if (accepted && notify) {
                notify(entry);
            }
            if (owner && owner->find(QString::fromStdString(entry->session()->key())) == entry) {
                owner->drain_reads(entry);
            }
        });
    });
}

bool AccountRuntimes::prepare_activation(const QString& key, RetainedAccountUi ui) {
    cancel_activation();
    const auto runtime = find(key);
    if (!runtime || !runtime->session()->valid() || !ui.current || !ui.current() || !ui.ready) {
        return false;
    }
    activating_ = true;
    activation_target_ = key;
    if (ui.changed) {
        AccountSignInProgress progress;
        progress.working = true;
        ui.changed(progress);
    }
    continue_activation(key, std::move(ui));
    return true;
}

void AccountRuntimes::continue_activation(const QString& key, RetainedAccountUi ui) {
    const auto runtime = find(key);
    if (!activating_ || activation_target_ != key) {
        return;
    }
    if (!runtime || !runtime->session()->valid() || !ui.current || !ui.current()) {
        cancel_activation();
        if (ui.current && ui.current() && ui.changed) {
            AccountSignInProgress progress;
            progress.error_code = "connection_lost";
            progress.error = "The account disconnected. Try again.";
            ui.changed(progress);
        }
        return;
    }
    const auto token = activation_requests_.capture();
    const QPointer<AccountRuntimes> owner(this);
    if (activation_requests_.pending() != 0 || !runtime->drafts_idle()) {
        QTimer::singleShot(10, this, [token, owner, key, ui = std::move(ui)]() mutable {
            async::QtRequestContext::post(token, [owner, key, ui = std::move(ui)]() mutable {
                if (owner) {
                    owner->continue_activation(key, std::move(ui));
                }
            });
        });
        return;
    }
    const auto session = runtime->session();
    AccountActivation activation;
    activation.provider = session->provider();
    activation.authentication = session->authentication();
    activation.connection = runtime->connection();
    activation.identifier = runtime->identifier();
    activation.selected_conversation = runtime->view.selected_peer;
    activation.retained_session = session;
    activation.incremental = true;
    const auto cursors = session->store().sync_cursors();
    activation_requests_.run([token, owner, key, runtime = std::weak_ptr<AccountRuntime>(runtime),
                             activation = std::move(activation), cursors, ui = std::move(ui)]() mutable {
        AccountSignInProgress progress;
        try {
            const auto profile = activation.provider->profile_get();
            if (!profile.ok || profile.user_id != activation.authentication.user_id) {
                progress.error_code = profile.ok ? "account_identity_mismatch" : profile.error_code;
                progress.error = profile.ok ? "The account identity changed. Sign in again."
                                           : QString::fromStdString(profile.error_message);
            } else {
                activation.authentication.display_name = profile.display_name;
                activation.identifier = profile.email.empty() ? profile.username : profile.email;
                activation.synchronization = activation.provider->conversation_sync_since(cursors);
                if (!activation.synchronization.ok) {
                    progress.error_code = activation.synchronization.error_code;
                    progress.error = QString::fromStdString(activation.synchronization.error_message);
                } else {
                    activation.drafts = activation.provider->list_drafts();
                }
            }
        } catch (const std::exception&) {
            progress.error_code = "connection_lost";
            progress.error = "The account could not be refreshed. Try again.";
        }
        if (!activation.synchronization.ok && progress.error.isEmpty()) {
            progress.error = "The account could not be refreshed. Try again.";
        }
        async::QtRequestContext::post(token, [owner, key, runtime, activation = std::move(activation),
                                              progress = std::move(progress), ui = std::move(ui)]() mutable {
            if (!owner) {
                return;
            }
            owner->activating_ = false;
            owner->activation_target_.clear();
            const auto entry = runtime.lock();
            if (!entry || owner->find(key) != entry || !ui.current || !ui.current()) {
                return;
            }
            if (!entry->session()->valid() || !progress.error.isEmpty()) {
                if (progress.error.isEmpty()) {
                    progress.error_code = "connection_lost";
                    progress.error = "The account disconnected. Try again.";
                }
                if (ui.changed) {
                    ui.changed(progress);
                }
                return;
            }
            entry->identifier_ = activation.identifier;
            if (ui.changed) {
                ui.changed(progress);
            }
            if (ui.current()) {
                ui.ready(std::move(activation));
            }
        });
    });
}

} // namespace telegram_like::client::app_desktop
