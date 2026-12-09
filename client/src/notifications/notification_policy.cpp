#include "notifications/notification_policy.h"

#include <algorithm>

namespace telegram_like::client::notifications {
namespace {

long long active_deadline(long long until, long long now_ms) {
    return until < 0 ? -1 : until > now_ms ? until : 0;
}

long long combined_deadline(long long left, long long right) {
    return left < 0 || right < 0 ? -1 : std::max(left, right);
}

} // namespace

PeerMutePolicy peer_mute_policy(
        const backend::NotificationRules* rules,
        const std::string& conversation_id,
        const std::string& category,
        long long explicit_muted_until_ms,
        long long now_ms) {
    PeerMutePolicy result;
    const auto explicit_until = active_deadline(explicit_muted_until_ms, now_ms);
    const auto next_change = [&result, now_ms](long long until) {
        if (until > now_ms && (!result.next_change_ms || until < result.next_change_ms)) {
            result.next_change_ms = until;
        }
    };
    next_change(explicit_until);
    if (!rules || !rules->ok || !rules->categories.contains(category)) {
        result.known = explicit_until != 0;
        result.muted = explicit_until != 0;
        // Unknown defaults may outlast a finite explicit mute. Do not promise
        // a finite effective duration until those defaults have been loaded.
        result.muted_until_ms = result.muted ? -1 : 0;
        return result;
    }
    result.known = true;
    long long inherited_until = rules->categories.at(category)
        ? active_deadline(rules->muted_until(category), now_ms) : -1;
    next_change(rules->muted_until(category));
    for (const auto& entry : rules->exceptions) {
        if (entry.conversation_id != conversation_id) {
            continue;
        }
        if (entry.muted_until_ms) {
            inherited_until = active_deadline(*entry.muted_until_ms, now_ms);
            next_change(*entry.muted_until_ms);
        }
        break;
    }
    result.muted_until_ms = combined_deadline(explicit_until, inherited_until);
    result.muted = result.muted_until_ms != 0;
    return result;
}

std::optional<bool> message_notification_allowed(
        const PeerMutePolicy& peer, const backend::NotificationActorPolicyResult* actor,
        const backend::PinMessageAction* pin_action, bool notify_about_pinned, bool unread_personal_mention) {
    if (!peer.known) {
        return std::nullopt;
    }
    if (!peer.muted) {
        return true;
    }
    if (!unread_personal_mention && (!pin_action || !pin_action->notify_members || !notify_about_pinned)) {
        return false;
    }
    if (!actor || !actor->ok) {
        return std::nullopt;
    }
    return actor->enabled;
}

} // namespace telegram_like::client::notifications
