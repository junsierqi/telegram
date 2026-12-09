#pragma once

#include "backend/chat_backend.h"

#include <QObject>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>

namespace telegram_like::client::app_desktop {

struct ActorPolicyCacheOptions {
    std::shared_ptr<backend::ChatBackend> provider;
    std::function<bool()> account_valid;
};

// UI-thread cache of the current viewer's private notification policy. Unknown
// senders remain unknown while an authoritative read is pending or rejected.
class ActorPolicyCache final : public QObject {
    Q_OBJECT

public:
    explicit ActorPolicyCache(ActorPolicyCacheOptions options, QObject* parent = nullptr);
    [[nodiscard]] bool owns(const std::shared_ptr<backend::ChatBackend>& provider) const;
    [[nodiscard]] std::optional<backend::NotificationActorPolicyResult> lookup(
        const std::string& sender, int revision);

signals:
    void policy_changed();
    void rules_refresh_requested();

private:
    struct Entry {
        std::optional<backend::NotificationActorPolicyResult> policy;
        bool pending = false;
        long long retry_after_ms = 0;
        long long last_used_ms = 0;
    };
    [[nodiscard]] bool account_valid() const;
    void request(const std::string& sender);

    ActorPolicyCacheOptions options_;
    std::string actor_;
    std::string session_;
    std::map<std::string, Entry> entries_;
    int revision_ = -1;
    std::uint64_t generation_ = 0;
};

} // namespace telegram_like::client::app_desktop
