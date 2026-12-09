#include "transport/control_plane_client.h"
#include "transport/pin_action_codec.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace backend = telegram_like::client::backend;
namespace transport = telegram_like::client::transport;
using backend::ChatBackend;

void require(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

void units() {
    transport::ControlPlaneClient api;
    require(api.ChatBackend::set_message_pin_notify("peer", "message", false).error_code == "unsupported_provider",
            "Optional group provider fabricated support");
    require(api.set_message_pin_notify("peer", "message", false).error_code == "transport_error",
            "Disconnected group pin fabricated success");
    require(api.set_message_pin_notify("", "message", false).error_code == "invalid_input_payload",
            "Empty group pin target escaped SDK");
    for (const auto& text : {"{}", "{\"pin_action\":null}"}) {
        transport::JsonValue value;
        require(transport::JsonParser(text).parse(value) && transport::valid_pin_action_metadata(value)
                && transport::valid_pin_action_message(*value.as_object())
                && !transport::read_pin_action(*value.as_object()), "Legacy absent pin action rejected");
    }
    const std::string valid = R"({"message_id":"event","reply_to_message_id":"target","silent":true,"pin_action":{"message_id":"target","notify_members":false}})";
    transport::JsonValue value;
    require(transport::JsonParser(valid).parse(value) && transport::valid_pin_action_metadata(value)
            && transport::valid_pin_action_message(*value.as_object()), "Valid pin action codec rejected");
    require(transport::read_pin_action(*value.as_object())->message_id == "target", "Typed action target lost");
    for (const auto& bad : {
        R"({"pin_action":{"message_id":"target","notify_members":1}})",
        R"({"pin_action":{"message_id":"","notify_members":true}})",
        R"({"pin_action":{"message_id":"target","notify_members":true,"user_id":"other"}})",
        R"({"pin_action":[]})",
    }) {
        transport::JsonValue malformed;
        require(transport::JsonParser(bad).parse(malformed) && !transport::valid_pin_action_metadata(malformed),
                "Malformed action escaped recursive codec");
    }
    std::cout << "[ok] optional group notify and strict portable action codec\n";
}

backend::SyncedConversation conversation(transport::ControlPlaneClient& api, const std::string& id) {
    const auto result = api.conversation_sync();
    require(result.ok, "Actual group SDK sync failed");
    for (const auto& peer : result.conversations) {
        if (peer.conversation_id == id) {
            return peer;
        }
    }
    throw std::runtime_error("Actual group SDK conversation missing");
}

std::size_t action_count(const backend::SyncedConversation& peer) {
    std::size_t count = 0;
    for (const auto& message : peer.messages) {
        count += message.pin_action.has_value();
    }
    return count;
}

void bad_sync(const backend::SyncResult& result) {
    require(!result.ok && result.error_code == "bad_response" && result.conversations.empty(),
            "Malformed service action escaped as a partial successful snapshot");
}

void service(int argc, char** argv) {
    require(argc == 3, "Expected local service port and fault");
    const auto port = static_cast<std::uint16_t>(std::stoi(argv[1]));
    const std::string mode = argv[2];
    transport::ControlPlaneClient alice, bob, mirror;
    require(alice.connect("127.0.0.1", port) && bob.connect("127.0.0.1", port)
            && mirror.connect("127.0.0.1", port), "Owned group SDK connection failed");
    require(alice.login("alice", "alice_pw", "group-pin-sdk").ok
            && bob.login("bob", "bob_pw", "group-pin-peer").ok
            && mirror.login("alice", "alice_pw", "group-pin-sdk").ok, "Owned group SDK login failed");
    const auto created = alice.create_conversation({"u_bob"}, "Actual group notify SDK");
    require(created.ok && created.conversation.peer_kind == "group", "Actual SDK group create failed");
    const auto id = created.conversation.conversation_id;
    const auto sent = bob.send_message(id, "Portable pin service action target");
    require(sent.ok, "Actual group SDK target send failed");
    backend::ChatBackend& provider = alice;
    const auto first = provider.set_message_pin_notify(id, sent.message_id, false);
    if (mode.starts_with("ack-")) {
        const auto fault = mode.substr(4);
        const auto expected = fault == "drop" ? "transport_error" : fault == "error" ? "unknown"
            : fault == "unsupported" ? "unsupported_provider" : "bad_response";
        require(!first.ok && first.error_code == expected && first.message_id.empty()
                && first.actor_user_id.empty(), "Bad group pin acknowledgment escaped SDK");
    } else {
        require(first.ok && first.pinned, "Actual silent group pin failed");
    }
    if (mode.starts_with("action-")) {
        bad_sync(alice.conversation_sync());
    }
    const auto initial = conversation(alice, id);
    require(action_count(initial) == (mode == "ack-unsupported" ? 0 : 1),
            "Committed action or unsupported no-fallback guarantee lost");
    require(provider.set_message_pin_notify(id, sent.message_id, false).ok, "Group notify retry failed");
    const auto quiet = conversation(alice, id);
    require(action_count(quiet) == 1, "Idempotent group retry duplicated action");
    const auto& action = quiet.messages.back();
    require(action.pin_action && action.pin_action->message_id == sent.message_id
            && !action.pin_action->notify_members && action.silent && action.reply_to_message_id == sent.message_id,
            "Typed silent service action lost fields");
    require(action_count(conversation(mirror, id)) == 1, "Own alternate authorization lost group action");
    require(conversation(bob, id).unread_count == 1, "Actual group service action unread count incorrect");
    require(provider.set_message_pin(id, sent.message_id, false).ok
            && provider.set_message_pin_notify(id, sent.message_id, true).ok, "Actual notify-all pin failed");
    const auto loud = conversation(alice, id);
    require(action_count(loud) == 2 && loud.messages.back().pin_action
            && loud.messages.back().pin_action->notify_members && !loud.messages.back().silent,
            "Typed notify service action lost flags");
    auto page = alice.conversation_history_page(id, {}, 1);
    if (mode.starts_with("page-")) {
        bad_sync(page);
        page = alice.conversation_history_page(id, {}, 1);
    }
    require(page.ok && page.conversations.size() == 1 && page.conversations.front().messages.size() == 1
            && page.conversations.front().messages.front().pin_action
            && page.conversations.front().messages.front().pin_action->notify_members,
            "Typed pin action history page failed");
    const std::vector<backend::SyncCursor> cursors{{id, action.message_id, quiet.version, 0}};
    auto delta = alice.conversation_sync_since(cursors);
    if (mode.starts_with("delta-")) {
        bad_sync(delta);
        delta = alice.conversation_sync_since(cursors);
    }
    require(delta.ok, "Typed pin action delta failed");
    bool found = false;
    for (const auto& peer : delta.conversations) {
        if (peer.conversation_id != id) {
            continue;
        }
        for (const auto& change : peer.changes) {
            found = found || (change.kind == "message_deliver" && change.pin_action
                && change.pin_action->message_id == sent.message_id && change.pin_action->notify_members);
        }
    }
    require(found, "Incremental action projection lost typed metadata");
    require(provider.set_message_pin(id, sent.message_id, false).ok
            && provider.set_message_pin_notify(id, sent.message_id, false).ok && alice.profile_get().ok,
            "Final quiet action or authenticated stream damaged");
    require(action_count(conversation(bob, id)) == 3, "Final durable action count mismatch");
    std::cout << "[ok] actual Qt-free group notify/silent/action/full/page/delta/mirror/retry: " << mode << '\n';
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
