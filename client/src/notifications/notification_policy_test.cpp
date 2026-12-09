#include "notifications/notification_policy.h"

#include <iostream>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
using telegram_like::client::notifications::peer_mute_policy;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

void verify_pinned_mentions() {
    namespace policy = telegram_like::client::notifications;
    const policy::PeerMutePolicy unknown, unmuted{true, false, 0, 0}, muted{true, true, -1, 0};
    backend::NotificationActorPolicyResult actor;
    backend::PinMessageAction pin{"target", true}, silent{"target", false};
    require(!policy::message_notification_allowed(unknown, nullptr, &pin, true).has_value(),
            "Unknown thread guessed a notification permission");
    require(policy::message_notification_allowed(unmuted, nullptr, &pin, true).value_or(false),
            "Unmuted thread unnecessarily waited for sender policy");
    require(!policy::message_notification_allowed(muted, nullptr, nullptr, true).value_or(true),
            "Ordinary muted message bypassed thread mute");
    require(!policy::message_notification_allowed(muted, nullptr, &silent, true).value_or(true),
            "Silent pin acquired a mention override");
    require(!policy::message_notification_allowed(muted, nullptr, &pin, false).value_or(true),
            "Disabled local pinned preference acquired a mention override");
    require(!policy::message_notification_allowed(muted, &actor, &pin, true).has_value(),
            "Unconfirmed sender policy enabled a muted notification");
    actor.ok = true;
    actor.enabled = false;
    require(!policy::message_notification_allowed(muted, &actor, &pin, true).value_or(true),
            "Muted sender acquired a pinned mention override");
    actor.enabled = true;
    require(!policy::message_notification_allowed(muted, nullptr, nullptr, false, true).has_value(),
            "Personal mention skipped sender policy confirmation");
    require(policy::message_notification_allowed(muted, &actor, nullptr, false, true).value_or(false),
            "Personal mention incorrectly depended on pinned preference");
    require(policy::message_notification_allowed(muted, &actor, &pin, true).value_or(false),
            "Confirmed enabled sender lost the pinned mention override");
    require(muted.muted && muted.muted_until_ms == -1,
            "Message mention changed visible durable thread mute");
}

void verify_policy() {
    constexpr long long now = 100000;
    require(!peer_mute_policy(nullptr, "peer", "private", 0, now).known,
            "Missing private rules became a guessed enabled default");
    const auto unknown_default = peer_mute_policy(nullptr, "peer", "private", now + 10, now);
    require(unknown_default.known && unknown_default.muted && unknown_default.muted_until_ms == -1
        && unknown_default.next_change_ms == now + 10, "Known explicit mute guessed an unknown inherited duration");
    backend::NotificationRules rules;
    rules.ok = true;
    rules.categories = {{"private", false}, {"groups", true}, {"channels", true}};
    require(peer_mute_policy(&rules, "peer", "private", 0, now).muted_until_ms == -1,
            "Disabled category did not mute its peer");
    require(!peer_mute_policy(&rules, "peer", "unknown", 0, now).known,
            "Unknown category guessed a default");
    backend::NotificationException entry;
    entry.conversation_id = "peer";
    entry.category = "private";
    entry.muted_until_ms = 0;
    rules.exceptions = {entry};
    require(!peer_mute_policy(&rules, "peer", "private", 0, now).muted,
            "Explicit unmute failed to override disabled category");
    require(peer_mute_policy(&rules, "other", "private", 0, now).muted,
            "Private override leaked into another peer");
    rules.exceptions[0].muted_until_ms = now + 20;
    const auto timed = peer_mute_policy(&rules, "peer", "private", 0, now);
    require(timed.muted && timed.muted_until_ms == now + 20 && timed.next_change_ms == now + 20,
            "Explicit duration did not override indefinite category");
    require(!peer_mute_policy(&rules, "peer", "private", 0, now + 20).muted,
            "Expired explicit peer deadline incorrectly restored disabled category");
    rules.exceptions[0].muted_until_ms.reset();
    require(peer_mute_policy(&rules, "peer", "private", 0, now).muted,
            "Reset peer override failed to inherit category");
    rules.categories["private"] = true;
    rules.category_mutes["private"] = now + 30;
    require(peer_mute_policy(&rules, "peer", "private", now + 10, now).muted_until_ms == now + 30,
            "Short scalar mute hid the remaining inherited mute");
    require(peer_mute_policy(&rules, "peer", "private", -2, now).muted_until_ms == -1,
            "Legacy negative scalar mute did not remain indefinite");
    require(!peer_mute_policy(&rules, "peer", "private", now - 1, now + 30).muted,
            "Expired scalar/category deadline stayed muted");
    rules.account_enabled = false;
    require(!peer_mute_policy(&rules, "peer", "groups", 0, now).muted,
            "Account master delivery switch became a per-peer mute");
    rules.ok = false;
    require(!peer_mute_policy(&rules, "peer", "groups", 0, now).known,
            "Rejected rules were treated as authoritative");
}

} // namespace

int main() {
    try {
        verify_policy();
        verify_pinned_mentions();
        std::cout << "[ok] portable effective peer mute defaults/override/expiry/legacy/unknown policy\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[fail] " << error.what() << '\n';
        return 1;
    }
}
