#include "notifications/activity_state.h"

#include <algorithm>
#include <utility>

namespace telegram_like::client::notifications {

NotificationActivityState::Key NotificationActivityState::key(const backend::NotificationActivity& activity) {
    return {activity.conversation_id, activity.message_id, activity.kind, activity.actor_user_id};
}

bool NotificationActivityState::merge(Records& destination, const backend::NotificationActivity& activity) {
    if (removed_targets_.contains({activity.conversation_id, activity.message_id})) {
        return false;
    }
    const auto identifier = key(activity);
    const auto previous = destination.find(identifier);
    if (previous != destination.end() && activity.version <= previous->second.version) {
        return false;
    }
    destination[identifier] = activity;
    return true;
}

void NotificationActivityState::reset() {
    records_.clear();
    snapshot_.clear();
    live_during_refresh_.clear();
    observed_ids_.clear();
    removed_targets_.clear();
    refreshing_ = false;
}

void NotificationActivityState::begin_refresh() {
    snapshot_.clear();
    live_during_refresh_.clear();
    refreshing_ = true;
}

void NotificationActivityState::append_snapshot(const backend::NotificationActivityPage& page) {
    if (!refreshing_ || !page.ok) {
        return;
    }
    for (const auto& activity : page.items) {
        merge(snapshot_, activity);
    }
}

void NotificationActivityState::finish_refresh() {
    if (!refreshing_) {
        return;
    }
    for (const auto& [identifier, activity] : records_) {
        if (snapshot_.contains(identifier)) {
            merge(snapshot_, activity);
        }
    }
    // The list includes read tombstones. A delayed unread push cannot replace
    // a newer read marker; equal-version live policy never overrides a fresh
    // authoritative snapshot produced after a settings/block change.
    for (const auto& [identifier, activity] : live_during_refresh_) {
        merge(snapshot_, activity);
    }
    records_ = std::move(snapshot_);
    for (const auto& [identifier, activity] : records_) {
        observed_ids_.insert(activity.event_id);
    }
    live_during_refresh_.clear();
    refreshing_ = false;
}

void NotificationActivityState::fail_refresh() {
    snapshot_.clear();
    live_during_refresh_.clear();
    refreshing_ = false;
}

std::vector<backend::NotificationActivity>
NotificationActivityState::apply_live(const backend::NotificationActivityPage& page, bool allow_alerts) {
    std::vector<backend::NotificationActivity> alerts;
    if (!page.ok) {
        return alerts;
    }
    for (const auto& activity : page.items) {
        if (!merge(records_, activity)) {
            continue;
        }
        if (refreshing_) {
            merge(live_during_refresh_, activity);
        }
        const bool first_observation = observed_ids_.insert(activity.event_id).second;
        if (allow_alerts && first_observation && activity.unread && activity.can_notify && activity.notify) {
            alerts.push_back(activity);
        }
    }
    return alerts;
}

void NotificationActivityState::forget_target(const std::string& conversation_id, const std::string& message_id) {
    removed_targets_.insert({conversation_id, message_id});
    const auto remove = [&](Records& records) {
        std::erase_if(records, [&](const auto& item) {
            return item.second.conversation_id == conversation_id && item.second.message_id == message_id;
        });
    };
    remove(records_);
    remove(snapshot_);
    remove(live_during_refresh_);
}

bool NotificationActivityState::apply_verified(const backend::NotificationActivityPage& page) {
    if (!page.ok || refreshing_) {
        return false;
    }
    for (const auto& activity : page.items) {
        if (removed_targets_.contains({activity.conversation_id, activity.message_id})) {
            continue;
        }
        const auto identifier = key(activity);
        const auto previous = records_.find(identifier);
        if (previous != records_.end() && activity.version == previous->second.version &&
            activity.event_id == previous->second.event_id) {
            previous->second = activity;
        } else {
            merge(records_, activity);
        }
        observed_ids_.insert(activity.event_id);
    }
    return true;
}

void NotificationActivityState::forget_event(const std::string& event_id) {
    for (auto& [identifier, activity] : records_) {
        if (activity.event_id == event_id) {
            activity.unread = activity.can_notify = activity.notify = false;
        }
    }
}

const backend::NotificationActivity* NotificationActivityState::find(const std::string& event_id) const {
    for (const auto& [identifier, activity] : records_) {
        if (activity.event_id == event_id) {
            return &activity;
        }
    }
    return nullptr;
}

std::vector<backend::NotificationActivity> NotificationActivityState::unread() const {
    std::vector<backend::NotificationActivity> result;
    for (const auto& [identifier, activity] : records_) {
        if (activity.unread) {
            result.push_back(activity);
        }
    }
    std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
        return std::tie(left.created_at_ms, left.event_id) < std::tie(right.created_at_ms, right.event_id);
    });
    return result;
}

bool NotificationActivityState::refreshing() const { return refreshing_; }

} // namespace telegram_like::client::notifications
