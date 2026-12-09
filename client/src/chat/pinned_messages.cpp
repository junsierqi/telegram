#include "chat/pinned_messages.h"

#include <algorithm>
#include <set>
#include <utility>

namespace telegram_like::client::chat {

bool valid_pin_token(const std::string& value) {
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char character) {
        return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
    });
}

bool valid_message_pins_query(const backend::MessagePinsQuery& query) {
    const int anchors = !query.around_message_id.empty() + int(!query.before_message_id.empty())
        + int(!query.after_message_id.empty()) + int(query.around_created_at_ms != 0);
    return !query.conversation_id.empty() && query.limit >= 1 && query.limit <= 100
        && query.text_query.size() <= 1024 && anchors <= 1
        && query.around_created_at_ms >= 0 && query.around_created_at_ms <= 9'007'199'254'740'991LL
        && (query.expected_token.empty() || valid_pin_token(query.expected_token))
        && ((query.before_message_id.empty() && query.after_message_id.empty()) || !query.expected_token.empty());
}

void PinnedMessagesState::reset(std::string account_scope, std::string conversation_id) {
    account_scope_ = std::move(account_scope);
    conversation_id_ = std::move(conversation_id);
    metadata_ = {};
    messages_.clear();
}

bool PinnedMessagesState::apply(const std::string& account_scope, const backend::MessagePinsResult& result) {
    if (account_scope.empty() || account_scope != account_scope_ || !result.ok
            || result.query.conversation_id != conversation_id_
            || result.conversation.conversation_id != conversation_id_
            || !valid_message_pins_query(result.query)
            || !valid_pin_token(result.state_token) || !valid_pin_token(result.page_token)
            || result.count < 0 || result.matched_count < 0 || result.matched_count > result.count
            || result.start_index < 0 || result.start_index > result.matched_count
            || result.conversation.messages.size() > static_cast<std::size_t>(result.query.limit)
            || result.conversation.messages.size() > static_cast<std::size_t>(result.matched_count - result.start_index)
            || (result.count == 0 ? (result.selected_index != -1 || result.selected_message
                    || !result.top_message_id.empty() || !result.oldest_message_id.empty())
                : (result.selected_index < 0 || result.selected_index >= result.count || !result.selected_message
                    || result.top_message_id.empty() || result.oldest_message_id.empty()))) {
        return false;
    }
    const auto valid_message = [](const backend::SyncedMessage& message) {
        return !message.message_id.empty() && !message.sender_user_id.empty() && message.pinned
            && !message.deleted && !message.scheduled && !message.pin_action && !message.call_action;
    };
    if (result.selected_message && (!valid_message(*result.selected_message)
            || (result.selected_index == result.count - 1 && result.selected_message->message_id != result.top_message_id)
            || (result.selected_index == 0 && result.selected_message->message_id != result.oldest_message_id))) {
        return false;
    }
    const auto& page = result.conversation.messages;
    if (result.query.around_message_id.empty()
            && (result.target_can_pin || result.target_pinned || result.target_is_old)) {
        return false;
    }
    if (result.query.text_query.empty() && result.query.sender_user_id.empty() && result.selected_message) {
        for (std::size_t offset = 0; offset < page.size(); ++offset) {
            if (page[offset].message_id == result.selected_message->message_id
                    && result.start_index + static_cast<int>(offset) != result.selected_index) {
                return false;
            }
        }
    }
    if ((!result.next_before_message_id.empty() && (page.empty() || result.start_index == 0
                || result.next_before_message_id != page.front().message_id))
            || (!result.next_after_message_id.empty() && (page.empty()
                || result.start_index + static_cast<int>(page.size()) >= result.matched_count
                || result.next_after_message_id != page.back().message_id))) {
        return false;
    }
    const bool continuing = !result.query.before_message_id.empty() || !result.query.after_message_id.empty();
    if (continuing && (!metadata_.ok || result.page_token != metadata_.page_token
            || result.query.expected_token != metadata_.page_token
            || result.query.text_query != metadata_.query.text_query
            || result.query.sender_user_id != metadata_.query.sender_user_id
            || result.count != metadata_.count || result.matched_count != metadata_.matched_count)) {
        return false;
    }
    auto updated = continuing ? messages_ : std::map<int, backend::SyncedMessage>{};
    std::set<std::string> identifiers;
    for (std::size_t offset = 0; offset < page.size(); ++offset) {
        const auto& message = page[offset];
        if (!valid_message(message) || !identifiers.insert(message.message_id).second) {
            return false;
        }
        const int index = result.start_index + static_cast<int>(offset);
        for (const auto& [existing_index, existing] : updated) {
            if (existing.message_id == message.message_id && existing_index != index) {
                return false;
            }
        }
        updated[index] = message;
    }
    metadata_ = result;
    messages_ = std::move(updated);
    return true;
}

const backend::MessagePinsResult* PinnedMessagesState::metadata() const {
    return metadata_.ok ? &metadata_ : nullptr;
}

std::vector<backend::SyncedMessage> PinnedMessagesState::messages() const {
    std::vector<backend::SyncedMessage> result;
    result.reserve(messages_.size());
    for (const auto& [index, message] : messages_) {
        result.push_back(message);
    }
    return result;
}

std::string PinnedMessagesState::before_cursor() const {
    return metadata_.ok && !messages_.empty() && messages_.begin()->first > 0
        ? messages_.begin()->second.message_id : std::string{};
}

std::string PinnedMessagesState::after_cursor() const {
    return metadata_.ok && !messages_.empty() && messages_.rbegin()->first + 1 < metadata_.matched_count
        ? messages_.rbegin()->second.message_id : std::string{};
}

} // namespace telegram_like::client::chat
