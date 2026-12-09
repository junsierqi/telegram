#pragma once

#include "backend/backend_models.h"

#include <cstdint>
#include <span>

namespace telegram_like::client::chat {

[[nodiscard]] bool valid_mention_status(const backend::MessageMentionStatus& status,
                                       const std::string& owner);
[[nodiscard]] bool valid_mention_state(const backend::ConversationMentionState& state,
                                      const std::string& owner, const std::string& conversation_id);

struct MentionBadgeItem {
    std::uint64_t messages {0};
    bool muted {false};
    bool unread_mark {false};
    long long mentions {0};
    long long pinned_mentions {0};
};

struct MentionBadgeState {
    std::uint64_t count {0};
    bool muted {true};
    bool operator==(const MentionBadgeState&) const = default;
};

// This operates on ONE account, matching Session::unreadWithMentionsBadge.
// Callers sum the returned per-account counts, rather than clamping across accounts.
[[nodiscard]] MentionBadgeState mention_badge_state(std::span<const MentionBadgeItem> items,
    bool count_messages, bool include_muted, bool notify_pinned);

} // namespace telegram_like::client::chat
