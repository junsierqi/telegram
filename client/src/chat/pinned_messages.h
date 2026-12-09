#pragma once

#include "backend/backend_models.h"

#include <map>
#include <string>
#include <vector>

namespace telegram_like::client::chat {

[[nodiscard]] bool valid_message_pins_query(const backend::MessagePinsQuery& query);
[[nodiscard]] bool valid_pin_token(const std::string& value);

// A derived, account-scoped subset. It never owns the ordinary history cursor.
class PinnedMessagesState {
public:
    void reset(std::string account_scope, std::string conversation_id);
    [[nodiscard]] bool apply(const std::string& account_scope, const backend::MessagePinsResult& result);
    [[nodiscard]] const backend::MessagePinsResult* metadata() const;
    [[nodiscard]] std::vector<backend::SyncedMessage> messages() const;
    [[nodiscard]] std::string before_cursor() const;
    [[nodiscard]] std::string after_cursor() const;
    [[nodiscard]] int first_index() const { return messages_.empty() ? 0 : messages_.begin()->first; }

private:
    std::string account_scope_;
    std::string conversation_id_;
    backend::MessagePinsResult metadata_;
    std::map<int, backend::SyncedMessage> messages_;
};

} // namespace telegram_like::client::chat
