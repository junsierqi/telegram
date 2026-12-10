#include "app_desktop/accounts/account_window_registry.h"

#include <utility>

namespace telegram_like::client::app_desktop {

AccountWindowRegistry::AccountWindowRegistry(QObject* parent) : QObject(parent) {}

AccountWindowResource::AccountWindowResource(std::shared_ptr<accounts::AccountSession> account_session,
        QObject* presenter_object)
    : account(std::move(account_session)), presenter(presenter_object), operation_owner(presenter_object) {}

bool AccountWindowRegistry::bind(const QString& account_key, QObject* window) {
    if (account_key.isEmpty() || !window) {
        return false;
    }
    if (const auto existing = find(account_key); existing && existing != window) {
        return false;
    }
    if (accounts_.value(window) == account_key) {
        return true;
    }
    unbind(window);
    windows_.insert(account_key, window);
    accounts_.insert(window, account_key);
    destruction_connections_.insert(window, QObject::connect(window, &QObject::destroyed, this,
        [this, window] { unbind(window); }));
    return true;
}

void AccountWindowRegistry::unbind(QObject* window) {
    const auto account = accounts_.find(window);
    if (account == accounts_.end()) {
        return;
    }
    const auto existing = windows_.value(account.value());
    // QPointer may already be cleared when QObject::destroyed is delivered.
    // A reentrant binding of a different presenter must survive that delivery.
    if (!existing || existing == window) {
        windows_.remove(account.value());
    }
    accounts_.erase(account);
    QObject::disconnect(destruction_connections_.take(window));
    if (last_active_ == window) {
        last_active_.clear();
    }
}

QObject* AccountWindowRegistry::find(const QString& account_key) const {
    return windows_.value(account_key).data();
}

QString AccountWindowRegistry::account_key(QObject* window) const {
    return accounts_.value(window);
}

std::vector<QPointer<QObject>> AccountWindowRegistry::windows() const {
    std::vector<QPointer<QObject>> result;
    result.reserve(windows_.size());
    for (const auto& window : windows_) {
        if (window) {
            result.push_back(window);
        }
    }
    return result;
}

void AccountWindowRegistry::note_active(QObject* window) {
    if (accounts_.contains(window)) {
        last_active_ = window;
    }
}

QObject* AccountWindowRegistry::last_active() const {
    return last_active_.data();
}

std::shared_ptr<AccountWindowResource> AccountWindowRegistry::reserve_resource(AccountResourceKind kind,
        QObject* presenter, const std::shared_ptr<accounts::AccountSession>& account) {
    if (!presenter || !account || !account->owns_identity()) {
        return {};
    }
    if (const auto existing = resource(kind)) {
        return existing->presenter == presenter && existing->account == account ? existing : nullptr;
    }
    if (account_key(presenter) != QString::fromStdString(account->key())) {
        return {};
    }
    auto reservation = std::make_shared<AccountWindowResource>(account, presenter);
    resources_.insert(int(kind), reservation);
    return reservation;
}

std::shared_ptr<AccountWindowResource> AccountWindowRegistry::resource(AccountResourceKind kind) const {
    return resources_.value(int(kind)).lock();
}

std::shared_ptr<AccountWindowResource> AccountWindowRegistry::handoff_resource(AccountResourceKind kind,
        QObject* presenter, const std::shared_ptr<accounts::AccountSession>& account,
        const std::shared_ptr<AccountWindowResource>& stopped) {
    // Only an explicitly stopped viewer/player can be handed over. Calls and
    // capture retain their reservation through the original cleanup operation.
    if ((kind != AccountResourceKind::Viewer && kind != AccountResourceKind::Playback)
            || resource(kind) != stopped || !presenter || !account || !account->owns_identity()
            || account_key(presenter) != QString::fromStdString(account->key())) {
        return {};
    }
    auto reservation = std::make_shared<AccountWindowResource>(account, presenter);
    resources_.insert(int(kind), reservation);
    return reservation;
}

bool AccountWindowRegistry::resource_pinned(const QString& account_key) const {
    for (const auto& weak : resources_) {
        if (const auto reservation = weak.lock(); reservation
                && QString::fromStdString(reservation->account->key()) == account_key) {
            return true;
        }
    }
    return false;
}

} // namespace telegram_like::client::app_desktop
