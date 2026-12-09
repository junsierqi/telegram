#include "chat/chat_store.h"

#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;

void require(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

backend::SyncResult snapshot(bool action = true) {
    backend::SyncedMessage message;
    message.message_id = "event";
    message.sender_user_id = "alice";
    message.text = "Pinned a message";
    message.reply_to_message_id = "target";
    message.silent = true;
    if (action) {
        message.pin_action = backend::PinMessageAction{"target", false};
    }
    backend::SyncedConversation peer;
    peer.conversation_id = "group";
    peer.peer_kind = "group";
    peer.participant_user_ids = {"alice", "bob"};
    peer.messages.push_back(message);
    backend::SyncResult sync;
    sync.ok = true;
    sync.conversations.push_back(peer);
    return sync;
}

const chat::Message& event(const chat::ChatStore& store) {
    require(store.conversation_view().size() == 1 && store.conversation_view().front().messages.size() == 1,
            "Unexpected Store shape");
    return store.conversation_view().front().messages.front();
}

std::string cache(const chat::ChatStore& store) {
    std::ostringstream stream;
    require(store.save_to_stream(stream), "Store cache encode failed");
    return stream.str();
}

bool load(chat::ChatStore& store, const std::string& data) {
    std::istringstream stream(data);
    return store.load_from_stream(stream);
}

std::string replace(std::string data, const std::string& from, const std::string& to) {
    const auto offset = data.find(from);
    require(offset != std::string::npos, "Owned corruption fixture did not match cache");
    data.replace(offset, from.size(), to);
    return data;
}

void verify() {
    const backend::PinMessageAction action{"target", false};
    chat::ChatStore store;
    store.set_account_scope("account");
    store.set_current_user("alice");
    store.apply_sync(snapshot());
    require(event(store).pin_action == action, "Full sync lost pin action");
    auto updated = snapshot();
    updated.full_snapshot = false;
    updated.conversations.front().messages.front().pin_action->notify_members = true;
    updated.conversations.front().messages.front().silent = false;
    store.apply_incremental_sync(updated);
    require(event(store).pin_action->notify_members && !event(store).silent, "Delta lost pin notify intent");
    store.apply_history_page(snapshot());
    require(event(store).pin_action->notify_members, "Old history overwrote loaded action");
    chat::ChatStore paged;
    paged.apply_history_page(snapshot());
    require(event(paged).pin_action == action, "New history page lost action");
    backend::MessageResult result;
    result.ok = true;
    result.message_id = "event";
    result.sender_user_id = "alice";
    result.text = "Pinned a message";
    result.reply_to_message_id = "target";
    result.pin_action = action;
    result.silent = true;
    store.apply_sent_message("group", result);
    require(event(store).pin_action == action, "Message result lost pin action");
    const auto encoded = cache(store);
    chat::ChatStore restored;
    restored.set_account_scope("account");
    restored.set_current_user("alice");
    require(load(restored, encoded) && event(restored).pin_action == action, "Cache lost service identity");
    const auto forged_pending = replace(
        replace(encoded, "\"message_id\":\"event\"", "\"message_id\":\"local_event\""),
        "\"delivery_state\":\"sent\"",
        "\"delivery_state\":\"failed\",\"send_request_id\":\"0123456789abcdef0123456789abcdef\"");
    require(!load(restored, forged_pending) && event(restored).pin_action == action,
            "Pin service action became a retryable local text intent");
    const auto unchanged = cache(restored);
    for (const auto& malformed : {
        replace(encoded, "\"notify_members\":false", "\"notify_members\":1"),
        replace(encoded, "\"notify_members\":false", "\"notify_members\":true"),
        replace(encoded, "\"reply_to_message_id\":\"target\"", "\"reply_to_message_id\":\"other\""),
        replace(encoded, "\"peer_kind\":\"group\"", "\"peer_kind\":\"user\""),
        replace(encoded, "\"deleted\":false", "\"deleted\":true"),
        replace(encoded, "\"scheduled\":false", "\"scheduled\":true"),
    }) {
        require(!load(restored, malformed) && cache(restored) == unchanged,
                "Malformed pin cache partially replaced published model");
    }
    restored.set_account_scope("other");
    require(!load(restored, encoded) && restored.conversation_view().empty(), "Cache crossed account boundary");
    const auto push = R"({"payload":{"conversation_id":"group","message_id":"event","sender_user_id":"alice","text":"Pinned a message","reply_to_message_id":"target","silent":true,"pin_action":{"message_id":"target","notify_members":false}}})";
    chat::ChatStore pushed;
    pushed.set_selected_read_active(false);
    auto empty = snapshot();
    empty.conversations.front().messages.clear();
    pushed.apply_sync(empty);
    pushed.set_current_user("bob");
    const auto before = cache(pushed);
    pushed.apply_push("message_deliver", replace(push, "\"notify_members\":false", "\"notify_members\":1"));
    require(cache(pushed) == before, "Malformed service push changed message or unread state");
    pushed.apply_push("message_deliver", push);
    require(event(pushed).pin_action == action && pushed.conversation_view().front().unread_count == 1,
            "Actual delivery model lost service action/unread");
    chat::ChatStore unknown;
    unknown.apply_push("message_deliver", push);
    require(unknown.conversation_view().empty(), "Unknown group push invented peer identity");
    auto private_peer = empty;
    private_peer.conversations.front().peer_kind = "user";
    unknown.apply_sync(private_peer);
    const auto private_before = cache(unknown);
    unknown.apply_push("message_deliver", push);
    require(cache(unknown) == private_before, "Service push entered private conversation");
    auto copy = pushed;
    auto fork = pushed.fork_view();
    fork.apply_message_deleted("group", "event");
    pushed.apply_push("message_deliver", push);
    pushed.apply_incremental_sync(snapshot());
    require(event(pushed).deleted && !event(pushed).pin_action && event(copy).pin_action == action,
            "Shared fork tombstone or independent copy semantics changed");
    require(cache(pushed).find("pin_action") == std::string::npos, "Deleted cache retained action");
    chat::ChatStore deleted;
    require(load(deleted, cache(pushed)) && event(deleted).deleted && !event(deleted).pin_action,
            "Deleted cache resurrected service identity");
    chat::ChatStore plain;
    plain.apply_sync(snapshot(false));
    require(!event(plain).pin_action && load(deleted, cache(plain)) && !event(deleted).pin_action,
            "Legacy ordinary text became typed service action");
    auto escaped = snapshot();
    const std::string target = "quote\"slash\\target";
    escaped.conversations.front().messages.front().pin_action->message_id = target;
    escaped.conversations.front().messages.front().reply_to_message_id = target;
    plain.apply_sync(escaped);
    chat::ChatStore escaped_loaded;
    require(load(escaped_loaded, cache(plain)) && event(escaped_loaded).pin_action->message_id == target,
            "Typed target cache escaping failed");
    std::cout << "[ok] pin service Store sync/page/delta/result/push/cache/atomic rejection/fork/tombstone/account\n";
}
} // namespace

int main() {
    try {
        verify();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
