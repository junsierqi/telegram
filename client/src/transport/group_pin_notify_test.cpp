#include "transport/control_plane_client.h"
#include "transport/pin_action_codec.h"
#include "chat/chat_store.h"

#include <memory>
#include <mutex>
#include <sstream>

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace backend = telegram_like::client::backend;
namespace transport = telegram_like::client::transport;
using backend::ChatBackend;

void require(bool condition, const std::string& reason) {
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

void verify_store(const backend::SyncResult& source, const std::string& actor, int path = 0) {
    telegram_like::client::chat::ChatStore store;
    store.set_account_scope("actual-group-store");
    store.set_current_user(actor);
    if (path == 1) {
        store.apply_history_page(source);
    } else if (path == 2) {
        store.apply_incremental_sync(source);
    } else {
        store.apply_sync(source);
    }
    std::stringstream encoded;
    require(store.save_to_stream(encoded), "Actual SDK Store cache failed");
    telegram_like::client::chat::ChatStore restored;
    restored.set_account_scope("actual-group-store");
    restored.set_current_user(actor);
    require(restored.load_from_stream(encoded), "Actual SDK Store cache reload failed");
    for (const auto& peer : source.conversations) {
        for (const auto& message : peer.messages) {
            bool found = false;
            for (const auto& current : restored.conversation_view()) {
                if (current.conversation_id != peer.conversation_id) {
                    continue;
                }
                for (const auto& item : current.messages) {
                    found = found || (item.message_id == message.message_id && item.pin_action == message.pin_action
                        && item.silent == message.silent && item.reply_to_message_id == message.reply_to_message_id);
                }
            }
            require(found, "Actual SDK full/page/delta Store/cache lost typed service data");
        }
    }
}

struct Pushes {
    std::mutex mutex;
    std::vector<std::pair<std::string, std::string>> events;
};

backend::SyncedConversation conversation(transport::ControlPlaneClient& api, const std::string& id) {
    const auto result = api.conversation_sync();
    require(result.ok, "Actual group SDK sync failed");
    verify_store(result, api.user_id());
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
    auto pushes = std::make_shared<Pushes>();
    auto subscription = bob.subscribe_push([pushes](const std::string& type, const std::string& envelope) {
        if (type == "message_deliver") {
            std::lock_guard lock(pushes->mutex);
            pushes->events.emplace_back(type, envelope);
        }
    });
    require(static_cast<bool>(subscription), "Actual group push subscription missing");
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
    const auto unpinned = provider.set_message_pin(id, sent.message_id, false);
    require(unpinned.ok, "Actual legacy group unpin failed: " + unpinned.error_code);
    const auto notified = provider.set_message_pin_notify(id, sent.message_id, true);
    require(notified.ok, "Actual notify-all pin failed: " + notified.error_code);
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
    verify_store(page, alice.user_id(), 1);
    const std::vector<backend::SyncCursor> cursors{{id, action.message_id, quiet.version, 0}};
    auto delta = alice.conversation_sync_since(cursors);
    if (mode.starts_with("delta-")) {
        bad_sync(delta);
        delta = alice.conversation_sync_since(cursors);
    }
    require(delta.ok, "Typed pin action delta failed");
    verify_store(delta, alice.user_id(), 2);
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
    const auto final = conversation(bob, id);
    require(action_count(final) == 3, "Final durable action count mismatch");
    auto empty = final;
    empty.messages.clear();
    backend::SyncResult seed;
    seed.ok = true;
    seed.conversations.push_back(empty);
    telegram_like::client::chat::ChatStore pushed;
    pushed.set_current_user("u_bob");
    pushed.apply_sync(seed);
    {
        std::lock_guard lock(pushes->mutex);
        for (const auto& event : pushes->events) {
            pushed.apply_push(event.first, event.second);
        }
    }
    std::size_t delivered = 0;
    for (const auto& peer : pushed.conversation_view()) {
        if (peer.conversation_id == id) {
            for (const auto& message : peer.messages) {
                delivered += message.pin_action.has_value();
            }
        }
    }
    require(delivered == 3, "Actual peer push Store lost typed service actions");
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
