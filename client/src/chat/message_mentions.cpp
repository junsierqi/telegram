#include "chat/message_mentions.h"

#include <algorithm>
#include <limits>

namespace telegram_like::client::chat {
namespace {

void add(std::uint64_t& sum, std::uint64_t value) {
    sum += (std::min)(value, (std::numeric_limits<std::uint64_t>::max)() - sum);
}

} // namespace

bool valid_mention_status(const backend::MessageMentionStatus& status, const std::string& owner) {
    return !owner.empty() && status.user_id == owner && status.version >= 0
        && (!status.unread || status.mentioned);
}

bool valid_mention_state(const backend::ConversationMentionState& state,
        const std::string& owner, const std::string& conversation_id) {
    return !owner.empty() && state.user_id == owner && !conversation_id.empty()
        && state.conversation_id == conversation_id && state.version >= 0
        && state.unread_count >= 0 && state.unread_count <= 9007199254740991LL
        && state.pinned_unread_count >= 0 && state.pinned_unread_count <= state.unread_count;
}

MentionBadgeState mention_badge_state(std::span<const MentionBadgeItem> items,
        bool count_messages, bool include_muted, bool notify_pinned) {
    std::uint64_t messages = 0, muted_messages = 0, chats = 0, muted_chats = 0;
    std::uint64_t marks = 0, muted_marks = 0, mentions = 0;
    for (const auto& item : items) {
        add(messages, item.messages);
        add(chats, item.messages ? 1 : 0);
        add(marks, !item.messages && item.unread_mark ? 1 : 0);
        if (item.muted) {
            add(muted_messages, item.messages);
            add(muted_chats, item.messages ? 1 : 0);
            add(muted_marks, !item.messages && item.unread_mark ? 1 : 0);
        }
        const bool effective = item.mentions > 0
            && (notify_pinned || item.mentions > (std::max)(0LL, item.pinned_mentions));
        add(mentions, effective ? 1 : 0);
    }
    const auto subtract = [](std::uint64_t left, std::uint64_t right) {
        return left > right ? left - right : 0;
    };
    // Keep the source's aggregate order, including its mention subtraction before
    // muted-message filtering, rather than estimating from loaded message rows.
    const auto ordinary_messages = subtract(messages, mentions);
    const auto message_count = subtract(ordinary_messages, include_muted ? 0 : muted_messages);
    const auto chat_count = subtract(chats, include_muted ? 0 : muted_chats);
    auto count = subtract(marks, include_muted ? 0 : muted_marks);
    add(count, count_messages ? message_count : chat_count);
    add(count, mentions);
    const auto muted_count = count_messages ? muted_messages : muted_chats;
    const auto all_count = count_messages ? messages : chats;
    const auto ordinary_muted = !all_count || muted_count >= all_count;
    return {count, include_muted && mentions == 0 && ordinary_muted && marks == muted_marks};
}

} // namespace telegram_like::client::chat
