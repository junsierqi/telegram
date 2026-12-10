#include "chat/mark_all_read.h"

#include "chat/message_mentions.h"
#include "notifications/notification_policy.h"

#include <algorithm>
#include <set>

namespace telegram_like::client::chat {
namespace {

bool eligible(bool archived, long long muted_until_ms, long long mentions,
        const std::string& cid, const std::string& kind, const std::vector<std::string>& participants,
        const std::string& owner, const MarkAllReadOptions& options) {
    if (options.archive_only && !archived) {
        return false;
    }
    // AddChatListAction uses Include for Archive; AddAllChatsAction uses the counter preference.
    if (options.archive_only || options.include_muted || mentions > 0) {
        return true;
    }
    const bool self = kind == "user" && !participants.empty()
        && std::all_of(participants.begin(), participants.end(), [&](const auto& id) { return id == owner; });
    if (self) {
        return true;
    }
    const auto category = kind == "channel" ? "channels"
        : kind == "group" || kind == "supergroup" ? "groups" : "private";
    const auto policy = notifications::peer_mute_policy(options.notification_rules
        ? &*options.notification_rules : nullptr, cid, category, muted_until_ms, options.now_ms);
    return policy.known && !policy.muted;
}

long long mentions(const std::optional<backend::ConversationMentionState>& state,
        const std::string& owner, const std::string& cid, bool notify_pinned) {
    return state && valid_mention_state(*state, owner, cid)
        ? state->unread_count - (notify_pinned ? 0 : state->pinned_unread_count) : 0;
}

bool valid_receipt(const backend::ConversationReadResult& result,
        const std::string& owner, const std::string& cid, bool reminder_only) {
    const auto& preferences = result.preferences_state;
    const auto& unread = result.unread_state;
    return result.ok && result.conversation_id == cid && preferences
        && preferences->user_id == owner && preferences->conversation_id == cid
        && preferences->version >= 0 && (reminder_only
            || (!result.last_read_message_id.empty() && unread && unread->user_id == owner
                && unread->conversation_id == cid && unread->unread_count >= 0 && unread->version >= 0));
}

} // namespace

MarkAllReadPlan plan_mark_all_read(const ChatStore& store, MarkAllReadOptions options) {
    MarkAllReadPlan result;
    result.options = options;
    for (const auto& peer : store.conversation_view()) {
        if (peer.conversation_id.empty() || (!peer.unread_count && !peer.unread_mark)
                || !eligible(peer.archived, peer.muted_until_ms,
                    mentions(peer.mention_state, store.current_user_id(), peer.conversation_id,
                        options.notify_pinned), peer.conversation_id, peer.peer_kind, peer.participant_user_ids,
                    store.current_user_id(), options)) {
            continue;
        }
        result.conversation_ids.push_back(peer.conversation_id);
        result.unread_messages += static_cast<unsigned int>((std::min)(peer.unread_count,
            static_cast<std::size_t>(1001 - result.unread_messages)));
    }
    return result;
}

std::vector<MarkAllReadOutcome> execute_mark_all_read(backend::ChatBackend& provider,
        const MarkAllReadPlan& plan, const std::string& owner, const std::string& session_id) {
    std::vector<MarkAllReadOutcome> outcomes;
    std::set<std::string> seen;
    for (const auto& cid : plan.conversation_ids) {
        if (cid.empty() || !seen.insert(cid).second) {
            continue;
        }
        MarkAllReadOutcome outcome;
        outcome.conversation_id = cid;
        outcome.result.error_code = "bad_response";
        const auto bound = [&] {
            return !owner.empty() && !session_id.empty() && provider.is_connected()
                && provider.user_id() == owner && provider.session_id() == session_id;
        };
        try {
            if (!bound()) {
                outcome.result.error_code = "account_changed";
            } else {
                const auto page = provider.conversation_history_page(cid, {}, 1);
                if (!page.ok) {
                    outcome.result.error_code = page.error_code;
                    outcome.result.error_message = page.error_message;
                } else if (page.conversations.size() == 1 && page.conversations.front().conversation_id == cid) {
                    const auto& peer = page.conversations.front();
                    const auto& preferences = peer.preferences_state;
                    if (peer.unread_count && *peer.unread_count >= 0 && preferences
                            && preferences->user_id == owner && preferences->conversation_id == cid
                            && preferences->version >= 0 && preferences->unread_mark.has_value()
                            && peer.messages.size() <= 1 && bound()) {
                        if (!eligible(preferences->archived, preferences->muted_until_ms,
                                    mentions(peer.mention_state, owner, cid, plan.options.notify_pinned), cid,
                                    peer.peer_kind, peer.participant_user_ids, owner, plan.options)) {
                            outcome.unchanged = true;
                            outcome.result.ok = true;
                            outcome.result.error_code.clear();
                        } else if (!*peer.unread_count && *preferences->unread_mark
                                && provider.capabilities().unread_mark) {
                            // A manual reminder is independent of the inbox read position.
                            outcome.reminder_only = true;
                            static_cast<backend::AckResult&>(outcome.result)
                                = provider.set_conversation_unread_mark(cid, false);
                            outcome.result.conversation_id = cid;
                        } else if (!peer.messages.empty()) {
                            const auto& tail = peer.messages.back();
                            if (!tail.message_id.empty() && !tail.message_id.starts_with("local_")
                                    && !tail.scheduled) {
                                // The service retains visible deletion tombstones as valid inbox positions.
                                // Reading that exact position consumes no message contents.
                                outcome.result = provider.mark_read_with_state(cid, tail.message_id);
                            }
                        } else if (!*peer.unread_count && provider.capabilities().unread_mark) {
                            outcome.reminder_only = true;
                            static_cast<backend::AckResult&>(outcome.result)
                                = provider.set_conversation_unread_mark(cid, false);
                            outcome.result.conversation_id = cid;
                        }
                        if (!outcome.unchanged && !valid_receipt(outcome.result, owner, cid, outcome.reminder_only)) {
                            outcome.result.ok = false;
                            if (outcome.result.error_code.empty()) {
                                outcome.result.error_code = "bad_response";
                            }
                        }
                    }
                }
            }
        } catch (...) {
            outcome.result = {};
            outcome.result.error_code = "transport_error";
        }
        outcomes.push_back(std::move(outcome));
    }
    return outcomes;
}

} // namespace telegram_like::client::chat
