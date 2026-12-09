#include "app_desktop/notifications/actor_policy_cache.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QPointer>
#include <algorithm>
#include <exception>
#include <thread>
#include <utility>

namespace telegram_like::client::app_desktop {

ActorPolicyCache::ActorPolicyCache(ActorPolicyCacheOptions options, QObject* parent)
    : QObject(parent), options_(std::move(options)) {
    if (options_.provider) {
        actor_ = options_.provider->user_id();
        session_ = options_.provider->session_id();
    }
}

bool ActorPolicyCache::account_valid() const {
    return options_.provider && !actor_.empty() && !session_.empty()
        && options_.provider->user_id() == actor_ && options_.provider->session_id() == session_
        && (!options_.account_valid || options_.account_valid());
}

bool ActorPolicyCache::owns(const std::shared_ptr<backend::ChatBackend>& provider) const {
    return options_.provider == provider && account_valid();
}

std::optional<backend::NotificationActorPolicyResult> ActorPolicyCache::lookup(
        const std::string& sender, int revision) {
    if (!account_valid() || sender.empty() || revision < 0) {
        return {};
    }
    if (revision_ != revision) {
        ++generation_;
        entries_.clear();
        revision_ = revision;
    }
    const auto now = QDateTime::currentMSecsSinceEpoch();
    auto found = entries_.find(sender);
    if (found == entries_.end()) {
        if (entries_.size() >= 256) {
            auto oldest = entries_.end();
            for (auto item = entries_.begin(); item != entries_.end(); ++item) {
                if (!item->second.pending && (oldest == entries_.end()
                        || item->second.last_used_ms < oldest->second.last_used_ms)) {
                    oldest = item;
                }
            }
            if (oldest == entries_.end()) {
                return {};
            }
            entries_.erase(oldest);
        }
        found = entries_.emplace(sender, Entry{}).first;
    }
    auto& entry = found->second;
    entry.last_used_ms = now;
    if (entry.policy && (entry.policy->next_change_ms == 0 || entry.policy->next_change_ms > now)) {
        return entry.policy;
    }
    entry.policy.reset();
    const auto pending = std::count_if(entries_.begin(), entries_.end(), [](const auto& item) {
        return item.second.pending;
    });
    if (!entry.pending && now >= entry.retry_after_ms && pending < 4) {
        request(sender);
    }
    return {};
}

void ActorPolicyCache::request(const std::string& sender) {
    entries_.at(sender).pending = true;
    const auto provider = options_.provider;
    const auto generation = generation_;
    const auto revision = revision_;
    const QPointer guard(this);
    std::thread([guard, provider, sender, generation, revision] {
        backend::NotificationActorPolicyResult result;
        try {
            result = provider->notification_actor_policy(sender);
        } catch (const std::exception&) {
            result.error_code = "transport_error";
        }
        QMetaObject::invokeMethod(qApp, [guard, sender, generation, revision, result = std::move(result)] {
            if (!guard || !guard->account_valid() || guard->generation_ != generation) {
                return;
            }
            const auto found = guard->entries_.find(sender);
            if (found == guard->entries_.end()) {
                return;
            }
            auto& entry = found->second;
            const auto now = QDateTime::currentMSecsSinceEpoch();
            entry.pending = false;
            entry.retry_after_ms = now + 1000;
            if (result.ok && result.sender_user_id == sender && result.revision == revision
                    && (result.next_change_ms == 0 || result.next_change_ms > now)) {
                entry.policy = result;
            }
            const bool newer_rules = result.ok && result.revision > revision;
            if (newer_rules) {
                emit guard->rules_refresh_requested();
            }
            if (guard) {
                emit guard->policy_changed();
            }
        }, Qt::QueuedConnection);
    }).detach();
}

} // namespace telegram_like::client::app_desktop
