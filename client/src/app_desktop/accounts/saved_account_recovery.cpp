#include "app_desktop/accounts/saved_account_recovery.h"

#include "app_desktop/desktop_local_passcode.h"

#include <algorithm>
#include <exception>
#include <utility>

namespace telegram_like::client::app_desktop {

SavedAccountRecoveryRequest::~SavedAccountRecoveryRequest() {
    std::fill(account.session_id.begin(), account.session_id.end(), '\0');
    clear_local_passcode_key(cache_key);
}

SavedAccountRecovery::SavedAccountRecovery(AccountRuntimes& runtimes, QObject* parent)
    : QObject(parent), runtimes_(runtimes), cache_requests_(this) {
    timer_.setInterval(20);
    QObject::connect(&timer_, &QTimer::timeout, this, [this] { pump(); });
}

SavedAccountRecovery::~SavedAccountRecovery() {
    recovered = {};
    failed = {};
    changed = {};
    cache_requests_.invalidate();
    cancel();
}

unsigned SavedAccountRecovery::pending() const {
    return unsigned(queued_.size()) + unsigned(active_.has_value())
        + authentication_.pending() + cache_requests_.pending();
}

bool SavedAccountRecovery::contains(const QString& key) const {
    return (active_ && saved_account_key(active_->account) == key)
        || std::any_of(queued_.begin(), queued_.end(), [&](const auto& request) {
            return saved_account_key(request.account) == key;
        });
}

void SavedAccountRecovery::enqueue(SavedAccountRecoveryRequest request, bool retry) {
    const auto key = saved_account_key(request.account);
    const auto runtime = runtimes_.find(key);
    // Warm only unvisited accounts. A disconnected view-owned runtime needs an
    // explicit foreground retry; silently replacing it would leave that view
    // attached to its old provider.
    if (key.isEmpty() || (runtime && (!retry || runtime->session()->valid())) || contains(key)
            || (!retry && attempted_.contains(key)) || queued_.size() >= 16
            || request.account.session_id.empty() || !allowed || !allowed(request.account)) {
        return;
    }
    // QByteArrayView must never retain a caller's temporary protection key.
    request.cache.key = {};
    queued_.push_back(std::move(request));
    timer_.start();
    notify();
}

bool SavedAccountRecovery::prioritize(const QString& key) {
    if (active_ && saved_account_key(active_->account) == key) {
        return true;
    }
    const auto found = std::find_if(queued_.begin(), queued_.end(), [&](const auto& request) {
        return saved_account_key(request.account) == key;
    });
    if (found == queued_.end()) {
        return false;
    }
    std::rotate(queued_.begin(), found, std::next(found));
    return true;
}

void SavedAccountRecovery::cancel() {
    ++generation_;
    cache_requests_.next_generation();
    queued_.clear();
    active_.reset();
    prepared_.reset();
    attempted_.clear();
    authentication_.cancel();
    // Do not resume the same SID until abandoned work has closed its socket.
    timer_.start();
    notify();
}

void SavedAccountRecovery::notify() {
    const auto callback = changed;
    if (callback) {
        callback();
    }
}

void SavedAccountRecovery::pump() {
    if (active_ && (!allowed || !allowed(active_->account))) {
        cancel();
        return;
    }
    if (active_ || authentication_.pending() || cache_requests_.pending()) {
        notify();
        return;
    }
    if (queued_.empty()) {
        timer_.stop();
        notify();
        return;
    }
    active_ = std::move(queued_.front());
    queued_.pop_front();
    const auto key = saved_account_key(active_->account);
    const auto existing = runtimes_.find(key);
    if (!allowed || !allowed(active_->account) || (existing && existing->session()->valid())) {
        active_.reset();
        return;
    }
    attempted_.insert(key);
    // sign_in first cancels its previous UI callback. Even a retry of the same
    // key needs a fresh identity so that callback cannot clear this attempt.
    const auto generation = ++generation_;
    AccountSignInRequest request;
    request.connection = active_->account.connection;
    request.identifier = active_->account.identifier;
    request.saved_user_id = active_->account.user_id;
    request.saved_session_id = active_->account.session_id;
    SecondarySignInUi ui;
    ui.current = [this, generation, key] {
        return generation_ == generation && active_ && saved_account_key(active_->account) == key
            && allowed && allowed(active_->account);
    };
    ui.changed = [this, generation, key](const AccountSignInProgress& progress) {
        if (generation != generation_ || !active_ || saved_account_key(active_->account) != key) {
            return;
        }
        if (!progress.working && !progress.error_code.empty()) {
            active_.reset();
            const auto callback = failed;
            if (callback) {
                callback(key, progress);
            }
        }
    };
    ui.ready = [this](std::unique_ptr<PreparedAccountSession> prepared) {
        bootstrap(std::move(prepared));
    };
    authentication_.sign_in(std::move(request), std::move(ui));
    notify();
}

void SavedAccountRecovery::bootstrap(std::unique_ptr<PreparedAccountSession> prepared) {
    if (!active_ || !prepared || !prepared->can_activate()) {
        const auto key = active_ ? saved_account_key(active_->account) : QString();
        active_.reset();
        if (!key.isEmpty() && failed) {
            failed(key, {false, false, "account_recovery_changed",
                         "The saved account changed while loading. Try again."});
        }
        return;
    }
    prepared_ = std::move(prepared);
    auto request = active_->cache;
    request.connection = prepared_->connection();
    request.user_id = prepared_->authentication().user_id;
    request.key = {};
    const auto token = cache_requests_.capture();
    // The worker owns its key until I/O settles, even if the UI locks meanwhile.
    auto key = std::make_shared<QByteArray>(active_->cache_key.constData(), active_->cache_key.size());
    cache_requests_.run([this, token, request = std::move(request), key]() mutable {
        AccountCacheReadResult result;
        try {
            request.key = *key;
            result = read_account_cache(request);
        } catch (const std::exception&) {
            result.scope = account_cache_namespace(SavedAccount{request.connection, request.user_id});
            result.write_blocked = true;
            result.error = "Could not open the account cache. Existing data was kept.";
        }
        clear_local_passcode_key(*key);
        async::QtRequestContext::post(token, [this, result = std::move(result)]() mutable {
            finish(std::move(result));
        });
    });
}

void SavedAccountRecovery::finish(AccountCacheReadResult cache) {
    if (!active_ || !prepared_ || !allowed || !allowed(active_->account) || !prepared_->can_activate()) {
        const auto key = active_ ? saved_account_key(active_->account) : QString();
        prepared_.reset();
        active_.reset();
        if (!key.isEmpty() && failed) {
            failed(key, {false, false, "account_recovery_changed",
                         "The saved account changed while loading. Try again."});
        }
        notify();
        return;
    }
    const auto key = saved_account_key(active_->account);
    if (const auto existing = runtimes_.find(key); existing && existing->session()->valid()) {
        prepared_.reset();
        active_.reset();
        if (failed) {
            failed(key, {false, false, "account_recovery_changed",
                         "The account connection changed while loading. Choose it again."});
        }
        notify();
        return;
    }
    AccountActivation activation;
    activation.provider = prepared_->provider();
    activation.authentication = prepared_->authentication();
    activation.synchronization = prepared_->synchronization();
    activation.drafts = prepared_->drafts();
    activation.connection = prepared_->connection();
    activation.identifier = prepared_->identifier();
    chat::ChatStore canonical;
    canonical.set_account_scope(cache.scope.toStdString());
    if (cache.store) {
        canonical = std::move(*cache.store);
    }
    const auto selected = canonical.selected_conversation_id();
    canonical.set_selected_read_active(false);
    canonical.set_current_user(activation.authentication.user_id);
    canonical.apply_sync(activation.synchronization);
    auto runtime = runtimes_.adopt(key, activation, std::move(canonical), prepared_);
    active_.reset();
    if (runtime && runtimes_.find(key) == runtime && runtime->session()->valid()) {
        runtime->view = {selected, cache.path.toStdString(), key, cache.write_blocked,
                         cache.migrated, cache.error, true};
        const auto callback = recovered;
        if (callback) {
            callback(key, activation);
        }
    } else if (failed) {
        // A socket may close while buffered updates are handed to the runtime.
        // Only an authoritative service error/terminal push can revoke a saved
        // credential; a failed local adoption is not proof of invalid auth.
        failed(key, {false, false, "connection_lost", "The account disconnected while loading. Try again."});
    }
    notify();
}

} // namespace telegram_like::client::app_desktop
