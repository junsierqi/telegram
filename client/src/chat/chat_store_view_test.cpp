#include "chat/chat_store.h"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace chat = telegram_like::client::chat;
namespace backend = telegram_like::client::backend;

namespace {
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

chat::ChatStore fixture(std::size_t message_count = 1) {
    chat::ChatStore store;
    store.set_account_scope("views");
    store.set_current_user("alice");
    store.set_selected_read_active(false);
    backend::SyncResult sync;
    sync.ok = true;
    for (const auto* id : {"room-a", "room-b"}) {
        backend::SyncedConversation peer;
        peer.conversation_id = id;
        peer.title = id;
        peer.participant_user_ids = {"alice", "bob"};
        peer.unread_count = 4;
        for (std::size_t index = 0; index != message_count; ++index) {
            backend::SyncedMessage message;
            message.message_id = "remote-" + std::to_string(index);
            message.sender_user_id = "bob";
            message.text = "Original " + std::to_string(index);
            message.created_at_ms = 1000 + static_cast<long long>(index);
            peer.messages.push_back(std::move(message));
        }
        sync.conversations.push_back(std::move(peer));
    }
    store.apply_sync(sync);
    store.set_selected_conversation("room-a");
    return store;
}

const chat::Message& message(const chat::ChatStore& store, const std::string& peer, const std::string& id) {
    for (const auto& conversation : store.conversation_view()) {
        if (conversation.conversation_id == peer) {
            for (const auto& candidate : conversation.messages) {
                if (candidate.message_id == id) {
                    return candidate;
                }
            }
        }
    }
    throw std::runtime_error("Expected shared message missing");
}

std::string encoded(const chat::ChatStore& store) {
    std::ostringstream out;
    require(store.save_to_stream(out), "Could not serialize view");
    return out.str();
}

void selection_and_mutations() {
    auto owner = fixture();
    auto child = owner.fork_view();
    require(&owner.conversation_view() == &child.conversation_view(), "Fork copied canonical history");
    require(child.selected_conversation_id().empty() && !child.selected_read_active(),
            "New view inherited selection or active read policy");
    child.set_selected_conversation("room-b");
    child.set_selected_read_active(true);
    require(owner.selected_conversation_id() == "room-a" && !owner.selected_read_active() &&
                owner.selected_conversation()->unread_count == 4 && child.selected_conversation()->unread_count == 0,
            "Independent selection/read policy coupled the views");
    child.apply_push(
        "message_deliver",
        R"({"payload":{"conversation_id":"room-b","message_id":"incoming-to-secondary","sender_user_id":"bob","text":"Incoming","created_at_ms":1500}})");
    require(message(owner, "room-b", "incoming-to-secondary").text == "Incoming" &&
                child.selected_conversation()->unread_count == 0 && owner.selected_conversation()->unread_count == 4,
            "Active secondary push changed another view's read context");
    const auto pending = child.add_pending_text_send("room-b", "From secondary view");
    const auto intent = owner.pending_text_send("room-b", pending);
    require(intent && intent->text == "From secondary view", "Owner did not see secondary outbox intent");
    const auto another = owner.add_pending_message("room-a", "From primary view", 2000);
    require(another != pending, "Views allocated the same pending ID");
    backend::MessageResult accepted;
    accepted.ok = true;
    accepted.message_id = "shared-ack";
    accepted.conversation_id = "room-b";
    accepted.sender_user_id = "alice";
    accepted.text = intent->text;
    accepted.request_id = intent->request_id;
    accepted.created_at_ms = 3000;
    owner.resolve_pending_message("room-b", pending, accepted);
    require(!child.pending_text_send("room-b", pending) && message(child, "room-b", "shared-ack").text == intent->text,
            "Cross-view ACK did not resolve one shared intent");
    child.apply_message_edited("room-b", "shared-ack", "Edited");
    require(message(owner, "room-b", "shared-ack").edited, "Cross-view edit was not canonical");
    owner.apply_message_deleted("room-b", "shared-ack");
    child.apply_sent_message("room-b", accepted);
    require(message(owner, "room-b", "shared-ack").deleted && message(child, "room-b", "shared-ack").text.empty(),
            "Cross-view stale ACK resurrected deleted content");
    require(owner.selected_conversation_id() == "room-a" && child.selected_conversation_id() == "room-b",
            "Shared mutation changed view selection");
}

void copies_moves_and_lifetime() {
    auto owner = fixture(5000);
    const auto* original_messages = owner.conversation_view().front().messages.data();
    auto child = owner.fork_view();
    const auto* shared_messages = owner.conversation_view().front().messages.data();
    require(original_messages == shared_messages &&
                shared_messages == child.conversation_view().front().messages.data(),
            "Large fork promotion copied messages");
    auto copy = child;
    require(copy.conversation_view().front().messages.data() != shared_messages, "Ordinary copy aliased account data");
    copy.apply_message_edited("room-a", "remote-0", "Snapshot edit");
    require(message(owner, "room-a", "remote-0").text == "Original 0", "Snapshot edit changed shared account");
    child = copy;
    child.apply_message_deleted("room-a", "remote-0");
    require(!message(copy, "room-a", "remote-0").deleted && !message(owner, "room-a", "remote-0").deleted,
            "Value assignment retained a shared binding");
    auto sibling = owner.fork_view();
    auto moved = std::move(owner);
    owner.clear();
    require(&moved.conversation_view() == &sibling.conversation_view() && moved.current_user_id() == "alice",
            "Move or moved-from clear invalidated existing views");
    auto survivor = [] {
        auto source = fixture();
        return source.fork_view();
    }();
    require(survivor.current_user_id() == "alice" && survivor.conversation_view().size() == 2,
            "Shared model died with its original view");
}

void cache_and_identity() {
    auto owner = fixture();
    auto child = owner.fork_view();
    child.set_selected_conversation("room-b");
    owner.apply_message_deleted("room-a", "remote-0");
    const auto before_owner = encoded(owner), before_child = encoded(child);
    std::istringstream rejected(
        R"({"version":2,"account_scope":"views","current_user_id":"alice","conversations":[{"conversation_id":"room-a","deleted_message_ids":["rejected-only"],"messages":[{"message_id":"bad","sender_user_id":"bob","text":"bad","send_request_id":3}]}]})");
    std::string error;
    require(!child.load_from_stream(rejected, &error) && error == "invalid_text_send_intent" &&
                encoded(owner) == before_owner && encoded(child) == before_child,
            "Rejected cache changed one of the shared views");
    backend::MessageResult incoming;
    incoming.ok = true;
    incoming.message_id = "rejected-only";
    incoming.sender_user_id = "bob";
    incoming.text = "Not deleted";
    owner.apply_sent_message("room-a", incoming);
    require(!message(child, "room-a", "rejected-only").deleted, "Rejected cache polluted shared tombstones");
    auto replacement = fixture();
    replacement.apply_message_edited("room-b", "remote-0", "Reloaded");
    replacement.set_selected_conversation("room-b");
    std::istringstream valid(encoded(replacement));
    require(child.load_from_stream(valid) && &owner.conversation_view() == &child.conversation_view() &&
                message(owner, "room-b", "remote-0").text == "Reloaded" &&
                message(owner, "room-a", "remote-0").deleted && owner.selected_conversation_id() == "room-a" &&
                child.selected_conversation_id() == "room-b",
            "Valid cache detached shared data, lost deletion protection or changed another view selection");
    const auto first = child.add_pending_message("room-b", "Before scope change", 5000);
    owner.set_account_scope("other-account");
    require(child.account_scope() == "other-account" && child.current_user_id().empty() &&
                child.conversation_view().empty() && !child.selected_conversation(),
            "Account scope change retained canonical content");
    owner.set_current_user("carol");
    owner.ensure_local_conversation("new-room", "New room", {"carol"});
    require(owner.add_pending_message("new-room", "After reset", 6000) == "local_1" && !first.empty(),
            "Shared allocator did not reset with account data");
}
} // namespace

int main() {
    static_assert(std::is_move_constructible_v<chat::ChatStore>);
    static_assert(std::is_nothrow_move_assignable_v<chat::ChatStore>);
    try {
        selection_and_mutations();
        copies_moves_and_lifetime();
        cache_and_identity();
        std::cout << "[ok] explicit shared account views, independent selection/read, pending/ACK/edit/delete, "
                     "large history identity, value snapshots, move/lifetime, atomic cache and scope reset\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
