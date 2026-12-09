#include "chat/pinned_messages.h"
#include "transport/control_plane_client.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
namespace transport = telegram_like::client::transport;
using backend::ChatBackend;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

backend::MessagePinsResult fixture() {
    backend::MessagePinsResult result;
    result.ok = true;
    result.query.conversation_id = "peer";
    result.query.limit = 1;
    result.conversation.conversation_id = "peer";
    result.state_token = std::string(64, 'a');
    result.page_token = std::string(64, 'b');
    result.count = result.matched_count = 2;
    result.start_index = result.selected_index = 1;
    backend::SyncedMessage message;
    message.message_id = "random-old-looking-id";
    message.sender_user_id = "actor";
    message.pinned = true;
    result.selected_message = message;
    result.conversation.messages.push_back(message);
    result.top_message_id = message.message_id;
    result.oldest_message_id = "zz-random-new-looking-id";
    result.next_before_message_id = message.message_id;
    return result;
}

void units() {
    transport::ControlPlaneClient api;
    require(api.ChatBackend::message_pins({}).error_code == "unsupported_provider", "Unknown provider guessed pins");
    require(api.ChatBackend::clear_message_pins("peer", {}, 0).error_code == "unsupported_provider",
            "Unknown provider cleared pins");
    require(api.message_pins({}).error_code == "invalid_input_payload", "Empty peer escaped query validation");
    chat::PinnedMessagesState state;
    state.reset("account-a", "peer");
    auto first = fixture();
    require(!state.apply("account-b", first) && !state.metadata(), "Cross-account subset accepted");
    require(state.apply("account-a", first) && state.messages().size() == 1, "Initial subset rejected");
    auto older = first;
    older.query.before_message_id = first.top_message_id;
    older.query.expected_token = first.page_token;
    older.start_index = 0;
    older.conversation.messages.front().message_id = first.oldest_message_id;
    older.next_before_message_id.clear();
    older.next_after_message_id = first.oldest_message_id;
    require(state.apply("account-a", older), "Stable earlier page rejected");
    require(state.messages().size() == 2 && state.messages().front().message_id == first.oldest_message_id,
            "Opaque identifiers sorted lexically");
    auto invalid = older;
    invalid.conversation.messages.front().message_id = first.top_message_id;
    invalid.next_after_message_id = first.top_message_id;
    require(!state.apply("account-a", invalid) && state.messages().size() == 2, "Duplicate crossed page position");
    invalid = older;
    invalid.page_token.assign(64, 'c');
    require(!state.apply("account-a", invalid), "Changed set mixed into existing pages");
    invalid = first;
    invalid.conversation.messages.front().deleted = true;
    require(!state.apply("account-a", invalid), "Deleted pin accepted");
    state.reset("account-b", "peer");
    require(state.messages().empty() && !state.metadata(), "Account reset retained pin preview");
    std::cout << "[ok] portable account-scoped pinned subsets and opaque ordering\n";
}

void service(int argc, char** argv) {
    require(argc == 3, "Expected port and case");
    transport::ControlPlaneClient api;
    require(api.connect("127.0.0.1", static_cast<unsigned short>(std::stoi(argv[1]))), "Connection failed");
    require(api.login("alice", "alice_pw", "pinned-messages-sdk").ok, "Login failed");
    const std::string mode = argv[2];
    backend::MessagePinsQuery query;
    query.conversation_id = "conv_alice_bob";
    query.limit = 2;
    const auto first = api.message_pins(query);
    if (mode != "normal" && !mode.starts_with("clear-")) {
        require(!first.ok && first.count == 0 && first.conversation.messages.empty()
                && first.error_code == (mode == "drop" ? "transport_error" : "bad_response"),
                "Unconfirmed pins escaped strict parser");
    } else {
        require(first.ok && first.count == 5 && first.selected_index == 4, "Authoritative pin query failed");
    }
    const auto current = api.message_pins(query);
    require(current.ok && current.count == 5 && current.conversation.messages.size() == 2,
            "Query did not recover intact authoritative stream");
    auto by_sender = query;
    by_sender.sender_user_id = "u_bob";
    const auto absent = api.message_pins(by_sender);
    require(absent.ok && absent.count == 5 && absent.matched_count == 0 && absent.conversation.messages.empty(),
            "Actual sender filter changed the global pinned count");
    auto by_date = query;
    by_date.around_created_at_ms = current.selected_message->created_at_ms;
    const auto dated = api.message_pins(by_date);
    require(dated.ok && dated.selected_message && dated.selected_message->message_id == current.top_message_id,
            "Actual opaque date anchor failed");
    chat::PinnedMessagesState state;
    state.reset("owned-account", query.conversation_id);
    require(state.apply("owned-account", current), "Actual subset rejected");
    auto before = query;
    before.before_message_id = current.next_before_message_id;
    before.expected_token = current.page_token;
    const auto page = api.message_pins(before);
    require(page.ok && page.start_index == 1 && state.apply("owned-account", page), "Actual earlier page failed");
    const auto clear = api.clear_message_pins(query.conversation_id, current.state_token, current.count);
    if (mode.starts_with("clear-")) {
        require(!clear.ok && clear.conversation_id.empty()
                && clear.error_code == (mode == "clear-drop" ? "transport_error" : "bad_response"),
                "Malformed clear acknowledgment escaped parser");
    } else {
        require(clear.ok && clear.affected_count == 5 && clear.remaining_count == 0, "Atomic clear failed");
    }
    const auto confirmed = api.message_pins(query);
    require(confirmed.ok && confirmed.count == 0 && !confirmed.selected_message, "Clear readback failed");
    require(api.clear_message_pins(query.conversation_id, current.state_token, 5).ok, "Uncertain clear retry unsafe");
    require(api.profile_get().ok, "Authenticated stream damaged");
    std::cout << "[ok] actual pin metadata/page/clear SDK: " << mode << '\n';
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            units();
        } else {
            service(argc, argv);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
