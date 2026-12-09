#include "chat/message_mentions.h"
#include "chat/chat_store.h"

#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
namespace chat = telegram_like::client::chat;
namespace backend = telegram_like::client::backend;

void require(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

void verify() {
    const std::vector<chat::MentionBadgeItem> muted {{4, true, false, 2, 1}};
    require(chat::mention_badge_state(muted, true, false, true).count == 1, "muted mention exception missing");
    require(!chat::mention_badge_state(muted, true, true, true).muted, "mentions became muted");
    const std::vector<chat::MentionBadgeItem> pin {{0, true, false, 1, 1}};
    require(chat::mention_badge_state(pin, true, false, true).count == 1, "mention-only chat disappeared");
    require(chat::mention_badge_state(pin, true, false, false).count == 0, "pin preference ignored");
    const std::vector<chat::MentionBadgeItem> ordinary {{10, false, false, 0, 0}};
    require(chat::mention_badge_state(ordinary, false, true, true).count == 1, "chat count changed");
    require(chat::mention_badge_state(ordinary, true, true, true).count == 10, "message count changed");

    chat::ChatStore store;
    store.set_account_scope("scope");
    store.set_current_user("owner");
    backend::SyncResult initial;
    initial.ok = true;
    backend::SyncedConversation peer;
    peer.conversation_id = "opaque-cid";
    peer.peer_kind = "group";
    peer.version = 1;
    peer.mention_state = backend::ConversationMentionState {"opaque-cid", "owner", 1, 0, 1};
    backend::SyncedMessage message;
    message.message_id = "opaque-mid";
    message.sender_user_id = "sender";
    message.text = "@public";
    message.mention_status = backend::MessageMentionStatus {"owner", true, true, false, 1};
    peer.messages.push_back(message);
    initial.conversations.push_back(peer);
    store.apply_sync(initial);
    backend::MessageMentionsResult update;
    update.ok = true;
    update.state = {"opaque-cid", "owner", 2, 0, 3};
    require(store.apply_message_mentions(update), "new counter rejected");
    // A row receipt can be older than the latest unrelated conversation count.
    update.state = {"opaque-cid", "owner", 0, 0, 2};
    update.messages = {{"opaque-mid", {"owner", true, false, false, 2}}};
    require(store.apply_message_mentions(update), "independent older row receipt rejected");
    const auto current = [&]() -> const auto& { return store.conversation_view().front(); };
    require(current().mention_state->unread_count == 2, "older counter overwrote newer count");
    require(!current().messages.front().mention_status->unread, "valid row receipt was discarded");
    update.state = {"opaque-cid", "owner", 99, 0, 4};
    update.messages.front().status.unread = true;
    require(!store.apply_message_mentions(update), "equal-version conflict accepted");
    require(current().mention_state->unread_count == 2, "conflict partly changed count");
    update.messages.front().status = {"other", true, false, false, 4};
    require(!store.apply_message_mentions(update), "foreign row accepted");
    backend::SyncResult invalid = initial;
    invalid.conversations.front().mention_state->user_id = "other";
    invalid.conversations.front().title = "Must not partly apply";
    store.apply_sync(invalid);
    require(current().title.empty(), "foreign sync partly mutated store");
    std::stringstream saved;
    require(store.save_to_stream(saved), "cache write failed");
    chat::ChatStore loaded;
    loaded.set_account_scope("scope");
    loaded.set_current_user("owner");
    require(loaded.load_from_stream(saved), "cache reload failed");
    require(loaded.conversation_view().front().mention_state == current().mention_state, "count not durable");
    require(loaded.conversation_view().front().messages.front().mention_status
            == current().messages.front().mention_status, "row not durable");
    initial.conversations.front().mention_state.reset();
    initial.conversations.front().messages.front().mention_status.reset();
    loaded.apply_sync(initial);
    require(loaded.conversation_view().front().mention_state == current().mention_state, "absence erased count");
    require(loaded.conversation_view().front().messages.front().mention_status
            == current().messages.front().mention_status, "absence erased row");
}
} // namespace

int main() {
    try {
        verify();
        std::cout << "message mention store/cache/badge tests ok\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
