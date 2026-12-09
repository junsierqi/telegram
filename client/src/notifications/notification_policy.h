#pragma once

#include "backend/backend_models.h"

#include <optional>
#include <string>

namespace telegram_like::client::notifications {

struct PeerMutePolicy {
    bool known = false;
    bool muted = false;
    long long muted_until_ms = 0;
    long long next_change_ms = 0;
};

// Account-wide notification delivery is separate from a peer's mute status.
// Callers supply rules authenticated for the same account as the peer snapshot.
[[nodiscard]] PeerMutePolicy peer_mute_policy(
    const backend::NotificationRules* rules,
    const std::string& conversation_id,
    const std::string& category,
    long long explicit_muted_until_ms,
    long long now_ms);

// A message-level exception never changes the peer's visible mute state.
// Apply the account master switch separately and bind actor to this sender/account.
// No value means required peer or sender policy has not been confirmed yet.
[[nodiscard]] std::optional<bool> message_notification_allowed(
    const PeerMutePolicy& peer, const backend::NotificationActorPolicyResult* actor,
    const backend::PinMessageAction* pin_action, bool notify_about_pinned,
    bool unread_personal_mention = false);

} // namespace telegram_like::client::notifications
