#pragma once

#include "backend/chat_backend.h"
#include "chat/chat_store.h"

namespace telegram_like::client::chat {

struct MarkAllReadOptions {
    bool archive_only {false};
    bool include_muted {true};
    bool notify_pinned {true};
    long long now_ms {0};
    std::optional<backend::NotificationRules> notification_rules;
};

struct MarkAllReadPlan {
    std::vector<std::string> conversation_ids;
    unsigned int unread_messages {0}; // Saturates at the confirmation threshold plus one.
    MarkAllReadOptions options;
    [[nodiscard]] bool confirmation_required() const { return unread_messages > 1000; }
};

struct MarkAllReadOutcome {
    std::string conversation_id;
    backend::ConversationReadResult result;
    bool reminder_only {false};
    bool unchanged {false};
};

[[nodiscard]] MarkAllReadPlan plan_mark_all_read(const ChatStore& store, MarkAllReadOptions options);
// Runs off the UI thread. Does not mutate the store or consume message contents.
// Each returned receipt must still pass the owning AccountSession's settlement.
[[nodiscard]] std::vector<MarkAllReadOutcome> execute_mark_all_read(
    backend::ChatBackend& provider, const MarkAllReadPlan& plan,
    const std::string& owner, const std::string& session_id);

} // namespace telegram_like::client::chat
