#include "backend/chat_backend.h"
#include "chat/chat_store.h"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
constexpr auto conversation_id = "conv_alice_bob";

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

struct Client {
    std::shared_ptr<backend::ChatBackend> api = backend::make_backend();

    Client(unsigned short port, const std::string& user) {
        require(bool(api), "Project provider unavailable");
        api->set_timeout_ms(5000);
        require(api->connect("127.0.0.1", port), "Owned connection failed");
        require(api->login(user, user + "_pw", "message-deletion-" + user).ok, "Owned login failed");
    }

    ~Client() {
        api->disconnect();
    }
};

backend::SyncedConversation snapshot(Client& client) {
    const auto sync = client.api->conversation_sync();
    require(sync.ok, "Actual typed sync failed");
    const auto found = std::find_if(sync.conversations.begin(), sync.conversations.end(), [](const auto& value) {
        return value.conversation_id == conversation_id;
    });
    require(found != sync.conversations.end(), "Fixture conversation missing");
    return *found;
}

bool contains(const backend::SyncedConversation& conversation, const std::string& id) {
    return std::any_of(conversation.messages.begin(), conversation.messages.end(), [&](const auto& message) {
        return message.message_id == id;
    });
}

void basic(unsigned short port) {
    Client alice(port, "alice");
    Client bob(port, "bob");
    require(contains(snapshot(alice), "incoming_1"), "Incoming fixture missing");
    const auto local = alice.api->delete_messages(conversation_id, {"owned_1", "incoming_1"}, false);
    require(local.ok, "Own-only batch failed");
    const auto own = snapshot(alice);
    const auto other = snapshot(bob);
    require(!contains(own, "owned_1") && !contains(own, "incoming_1"), "Own-only deletion reappeared in sync");
    require(contains(other, "owned_1") && contains(other, "incoming_1"), "Own-only deletion affected another user");
    const auto denied = alice.api->delete_messages(conversation_id, {"owned_2", "incoming_1"}, true);
    require(!denied.ok && denied.error_code == "message_delete_denied", "Mixed unauthorized batch was accepted");
    const auto after_denial = snapshot(alice);
    require(std::any_of(after_denial.messages.begin(), after_denial.messages.end(), [](const auto& message) {
        return message.message_id == "owned_2" && !message.deleted && message.text == "second owned body";
    }), "Denied batch partially deleted an authorized message");
    const auto shared_result = alice.api->delete_messages(conversation_id, {"owned_2"}, true);
    if (!shared_result.ok) {
        std::cerr << "Shared deletion error code: " << shared_result.error_code << '\n';
    }
    require(shared_result.ok, "Shared batch failed");
    const auto shared = snapshot(bob);
    const auto deleted = std::find_if(shared.messages.begin(), shared.messages.end(), [](const auto& message) {
        return message.message_id == "owned_2";
    });
    require(deleted != shared.messages.end() && deleted->deleted && deleted->text.empty(),
            "Shared deletion did not produce a content-free tombstone");
    const auto duplicate = alice.api->delete_messages(conversation_id, {"incoming_1", "incoming_1"}, false);
    require(!duplicate.ok && duplicate.error_code == "invalid_input_payload", "Duplicate SDK IDs were accepted");
    const auto empty = alice.api->delete_messages(conversation_id, {}, false);
    require(!empty.ok && empty.error_code == "invalid_input_payload", "Empty SDK selection was accepted");
    chat::ChatStore store;
    store.set_account_scope("message-deletion/alice");
    store.set_current_user("u_alice");
    store.apply_sync(alice.api->conversation_sync());
    std::ostringstream encoded;
    require(store.save_to_stream(encoded), "Hidden-message cache snapshot failed");
    chat::ChatStore reopened;
    reopened.set_account_scope("message-deletion/alice");
    std::istringstream input(encoded.str());
    require(reopened.load_from_stream(input), "Shared cache codec rejected deletion snapshot");
    const auto& rows = reopened.conversation_view();
    const auto peer = std::find_if(rows.begin(), rows.end(), [](const auto& value) {
        return value.conversation_id == conversation_id;
    });
    require(peer != rows.end(), "Reopened cache lost the conversation");
    require(std::none_of(peer->messages.begin(), peer->messages.end(), [](const auto& message) {
        return message.message_id == "owned_1" || message.message_id == "incoming_1";
    }), "Cache reload resurrected an account-hidden message");
    std::cout << "[ok] typed own/shared deletion, atomic permission denial, sync and cache reload\n";
}

void retry(unsigned short port, bool dropped) {
    Client alice(port, "alice");
    if (dropped) {
        alice.api->set_timeout_ms(700);
    }
    const auto first = alice.api->delete_messages(conversation_id, {"owned_1", "owned_2"}, false);
    require(!first.ok, "Damaged or dropped confirmation was accepted");
    require(first.error_code == (dropped ? "transport_error" : "bad_response"),
            "Uncertain deletion failed before its confirmation was damaged");
    require(alice.api->delete_messages(conversation_id, {"owned_2", "owned_1"}, false).ok,
            "Uncertain deletion did not recover through the same receipt");
    const auto state = snapshot(alice);
    require(!contains(state, "owned_1") && !contains(state, "owned_2"), "Recovered deletion was not durable");
    require(contains(state, "incoming_1"), "Recovered deletion changed an unselected message");
    std::cout << "[ok] typed uncertain deletion retry and exact confirmation\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 3, "Expected owned port and scenario");
        const auto port = std::stoul(argv[1]);
        require(port > 0 && port <= 65535, "Invalid owned port");
        if (std::string(argv[2]) == "basic") {
            basic(static_cast<unsigned short>(port));
        } else {
            const auto mode = std::string(argv[2]);
            require(mode == "retry" || mode == "retry-drop", "Unknown scenario");
            retry(static_cast<unsigned short>(port), mode == "retry-drop");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
}
