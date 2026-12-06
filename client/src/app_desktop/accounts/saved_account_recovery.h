#pragma once

#include "app_desktop/accounts/account_cache.h"
#include "app_desktop/accounts/account_runtime.h"

#include <QSet>
#include <QTimer>
#include <deque>
#include <optional>

namespace telegram_like::client::app_desktop {

struct SavedAccountRecoveryRequest {
    SavedAccount account;
    AccountCacheRequest cache;
    QByteArray cache_key;
    ~SavedAccountRecoveryRequest();
};

// One saved credential has one recovery owner, independent of the active view.
// The UI can prioritize a queued account without starting a second transport.
class SavedAccountRecovery final : public QObject {
public:
    explicit SavedAccountRecovery(AccountRuntimes& runtimes, QObject* parent = nullptr);
    ~SavedAccountRecovery() override;
    std::function<bool(const SavedAccount&)> allowed;
    std::function<void(const QString&, const AccountActivation&)> recovered;
    std::function<void(const QString&, const AccountSignInProgress&)> failed;
    std::function<void()> changed;

    void enqueue(SavedAccountRecoveryRequest request, bool retry = false);
    bool prioritize(const QString& key);
    bool contains(const QString& key) const;
    void cancel();
    unsigned pending() const;

private:
    void pump();
    void bootstrap(std::unique_ptr<PreparedAccountSession> prepared);
    void finish(AccountCacheReadResult cache);
    void notify();
    AccountRuntimes& runtimes_;
    SecondarySignInController authentication_;
    async::QtRequestContext cache_requests_;
    QTimer timer_;
    std::deque<SavedAccountRecoveryRequest> queued_;
    std::optional<SavedAccountRecoveryRequest> active_;
    std::unique_ptr<PreparedAccountSession> prepared_;
    QSet<QString> attempted_;
    std::uint64_t generation_ = 0;
};

} // namespace telegram_like::client::app_desktop
