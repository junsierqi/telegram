#include "calls/call_message.h"
#include "backend/chat_backend.h"
#include "chat/chat_store.h"
#include "transport/call_message_codec.h"

#include <iostream>
#include <algorithm>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
namespace calls = telegram_like::client::calls;
namespace chat = telegram_like::client::chat;
namespace backend = telegram_like::client::backend;
namespace transport = telegram_like::client::transport;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::optional<calls::CallMessage> decode(const std::string& value) {
    transport::JsonValue parsed;
    require(transport::JsonParser(value).parse(parsed) && parsed.is_object(), "Invalid test JSON");
    return transport::read_call_message(*parsed.as_object());
}

const chat::Message& message(const chat::ChatStore& store) {
    require(store.conversation_view().size() == 1 && store.conversation_view().front().messages.size() == 1,
            "Unexpected store shape");
    return store.conversation_view().front().messages.front();
}

backend::SyncResult snapshot(const calls::CallMessage& action) {
    backend::SyncedMessage item;
    item.message_id = "message-opaque";
    item.sender_user_id = "alice";
    item.call_action = action;
    backend::SyncedConversation conversation;
    conversation.conversation_id = "room";
    conversation.participant_user_ids = {"alice", "bob"};
    conversation.messages.push_back(item);
    backend::SyncResult result;
    result.ok = true;
    result.conversations.push_back(conversation);
    return result;
}

void codec_checks() {
    for (const auto& kind : {"audio", "video"}) {
        for (const auto& outcome : {"ended", "declined", "canceled", "missed"}) {
            const calls::CallMessage action{"call_fixture-1", kind, outcome, 0};
            require(decode("{\"call_action\":" + transport::call_message_json(action) + "}") == action,
                    "Valid terminal action did not roundtrip");
        }
    }
    for (const auto& value :
         {"{}", "{\"call_action\":null}", "{\"call_action\":[]}", "{\"call_action\":true}", "{\"call_action\":{}}"}) {
        require(!decode(value), "Missing or invalid action was accepted");
    }
    const std::string prefix = R"({"call_action":{"call_id":"call_x","kind":"video","outcome":"ended","duration_ms":)";
    for (const auto& number : {"true", "null", "-1", "1.5", "\"1000\"", "9007199254740992"}) {
        require(!decode(prefix + number + "}}"), "Invalid duration accepted");
    }
    const calls::CallMessage longest{std::string(128, 'a'), "audio", "ended", calls::max_call_duration_ms};
    require(decode("{\"call_action\":" + transport::call_message_json(longest) + "}") == longest,
            "Exact JSON integer boundary did not roundtrip");
    for (const auto& invalid :
         {calls::CallMessage{"", "audio", "ended", 0}, calls::CallMessage{std::string(129, 'a'), "audio", "ended", 0},
          calls::CallMessage{"bad\"identifier", "audio", "ended", 0},
          calls::CallMessage{std::string("call\0x", 6), "audio", "ended", 0},
          calls::CallMessage{"call_x", "screen", "ended", 0}, calls::CallMessage{"call_x", "video", "ringing", 0},
          calls::CallMessage{"call_x", "audio", "missed", 1000}, calls::CallMessage{"call_x", "audio", "ended", -1}}) {
        require(!calls::valid_call_message(invalid) && transport::call_message_json(invalid).empty(),
                "Invalid domain action serialized");
    }
    require(!decode(R"({"call_action":{"call_id":1,"kind":"video","outcome":"ended","duration_ms":0}})"),
            "Numeric action identifier was coerced");
    transport::JsonObject nonfinite{
        {"call_id", transport::JsonValue{std::string("call_x")}},
        {"kind", transport::JsonValue{std::string("video")}},
        {"outcome", transport::JsonValue{std::string("ended")}},
        {"duration_ms", transport::JsonValue{std::numeric_limits<double>::infinity()}},
    };
    require(!transport::read_call_message({{"call_action", transport::JsonValue{nonfinite}}}),
            "Nonfinite duration accepted");
}

void store_checks() {
    const calls::CallMessage action{"call_roundtrip", "video", "ended", 4123};
    auto sync = snapshot(action);
    chat::ChatStore store;
    store.set_account_scope("fixture-account");
    store.set_current_user("alice");
    store.apply_sync(sync);
    require(message(store).call_action == action, "Full sync lost action");
    sync.full_snapshot = false;
    sync.conversations.front().messages.front().call_action->duration_ms = 5000;
    store.apply_incremental_sync(sync);
    require(message(store).call_action->duration_ms == 5000, "Incremental sync lost action");
    store.apply_history_page(snapshot(action));
    require(message(store).call_action->duration_ms == 5000, "Older history replaced the loaded action");
    chat::ChatStore paged;
    paged.apply_history_page(snapshot(action));
    require(message(paged).call_action == action, "History page lost a newly loaded action");

    backend::MessageResult sent;
    sent.ok = true;
    sent.message_id = "message-opaque";
    sent.sender_user_id = "alice";
    sent.call_action = action;
    store.apply_sent_message("room", sent);
    require(message(store).call_action == action, "Message result lost action");
    std::stringstream cache;
    require(store.save_to_stream(cache), "Cache save failed");
    chat::ChatStore loaded;
    loaded.set_account_scope("fixture-account");
    loaded.set_current_user("alice");
    require(loaded.load_from_stream(cache) && message(loaded).call_action == action, "Cache lost action");

    const std::string push =
        R"({"payload":{"conversation_id":"room","message_id":"message-opaque","sender_user_id":"alice","text":"","call_action":)" +
        transport::call_message_json(action) + "}}";
    chat::ChatStore pushed;
    pushed.set_current_user("bob");
    pushed.apply_push("message_deliver", push);
    require(message(pushed).call_action == action, "Push lost action");
    pushed.apply_message_deleted("room", "message-opaque");
    pushed.apply_push("message_deliver", push);
    require(message(pushed).deleted && !message(pushed).call_action, "Stale push resurrected action");
    pushed.apply_incremental_sync(snapshot(action));
    require(message(pushed).deleted && !message(pushed).call_action, "Stale sync resurrected action");

    loaded.apply_message_deleted("room", "message-opaque");
    std::stringstream deleted_cache;
    require(loaded.save_to_stream(deleted_cache) && deleted_cache.str().find("call_roundtrip") == std::string::npos,
            "Deleted cache retained call identifier");
    chat::ChatStore restored;
    restored.set_account_scope("fixture-account");
    restored.set_current_user("alice");
    require(restored.load_from_stream(deleted_cache) && !message(restored).call_action,
            "Deleted cache restored action");
    loaded.set_account_scope("other-account");
    require(loaded.conversation_view().empty(), "Account switch retained call history");

    auto plain = snapshot(action);
    plain.conversations.front().messages.front().call_action.reset();
    plain.conversations.front().messages.front().text = "Incoming video call";
    chat::ChatStore ordinary;
    ordinary.apply_sync(plain);
    require(!message(ordinary).call_action, "Ordinary text became a call action");
    std::stringstream old_cache;
    require(ordinary.save_to_stream(old_cache), "Old cache fixture failed");
    chat::ChatStore old_loaded;
    require(old_loaded.load_from_stream(old_cache) && !message(old_loaded).call_action,
            "Cache without optional action failed");
    plain.conversations.front().messages.front().call_action = calls::CallMessage{"x", "bad", "ended", 0};
    ordinary.apply_sync(plain);
    require(!message(ordinary).call_action, "Invalid backend model bypassed validation");
}

// The optional port belongs to an owned fixture that injects response metadata.
// It exercises production RPC decoders, not server-side call-message generation.
void wire_checks(unsigned short port) {
    const calls::CallMessage expected{"call_wire", "video", "ended", 6789};
    auto api = backend::make_backend();
    require(bool(api), "Project provider unavailable");
    api->set_timeout_ms(5000);
    require(api->connect("127.0.0.1", port), "Owned fixture connection failed");
    require(api->login("alice", "alice_pw", "call-message-wire-fixture").ok, "Fixture login failed");
    const auto sync = api->conversation_sync();
    require(sync.ok, "Wire sync failed");
    const auto found = std::find_if(sync.conversations.begin(), sync.conversations.end(),
                                    [](const auto& value) { return value.conversation_id == "conv_alice_bob"; });
    require(found != sync.conversations.end() && found->messages.size() == 2, "Wire fixture conversation missing");
    require(found->messages.front().call_action == expected && !found->messages.back().call_action,
            "Production sync decoder lost valid metadata or accepted invalid metadata");
    const auto sent = api->send_message("conv_alice_bob", "transport fixture");
    require(sent.ok && sent.call_action == expected, "Production message-result decoder lost metadata");
    api->disconnect();
}

void service_checks(unsigned short port) {
    auto alice = backend::make_backend();
    auto bob = backend::make_backend();
    require(alice && bob, "Project provider unavailable");
    for (auto* api : {alice.get(), bob.get()}) {
        api->set_timeout_ms(5000);
        require(api->connect("127.0.0.1", port), "Call service connection failed");
    }
    const auto first = alice->login("alice", "alice_pw", "call-message-core-alice");
    const auto second = bob->login("bob", "bob_pw", "call-message-core-bob");
    require(first.ok && second.ok, "Call service login failed");
    const auto call = alice->call_invite(second.user_id, {}, "video");
    require(call.ok && bob->call_accept(call.call_id).ok && alice->call_end(call.call_id).ok,
            "Real completed video call failed");
    const auto history = alice->list_call_history({}, 100);
    require(history.ok && history.entries.size() == 1, "Typed call result missing");
    const auto entry = history.entries.front();
    require(entry.call_id == call.call_id && entry.conversation_id == "conv_alice_bob" &&
                !entry.message_id.empty() && entry.message_version > 0, "Typed real message link/version missing");
    const auto sync = alice->conversation_sync();
    const auto peer = std::find_if(sync.conversations.begin(), sync.conversations.end(), [&](const auto& value) {
        return value.conversation_id == entry.conversation_id;
    });
    require(sync.ok && peer != sync.conversations.end(), "Linked conversation sync failed");
    const auto linked = std::find_if(peer->messages.begin(), peer->messages.end(), [&](const auto& value) {
        return value.message_id == entry.message_id;
    });
    require(linked != peer->messages.end() && linked->call_action &&
                linked->call_action->call_id == call.call_id && linked->call_action->kind == "video" &&
                linked->call_action->outcome == "ended" && linked->call_action->duration_ms == entry.duration_ms,
            "Typed real call metadata disagrees with history");
    require(alice->delete_call_history_entries({call.call_id}, false).ok, "Private Calls deletion failed");
    const auto own = alice->conversation_sync();
    for (const auto& conversation : own.conversations) {
        require(std::none_of(conversation.messages.begin(), conversation.messages.end(), [&](const auto& value) {
            return value.message_id == entry.message_id && !value.deleted;
        }), "Private Calls deletion left its message visible");
    }
    require(bob->list_call_history({}, 100).entries.size() == 1, "Private deletion hid the other participant");
    require(bob->delete_messages(entry.conversation_id, {entry.message_id}, true).ok,
            "Incoming call message shared deletion failed");
    require(bob->list_call_history({}, 100).entries.empty(), "Chat deletion left call history visible");
    alice->disconnect();
    bob->disconnect();
}
} // namespace

void batch_deletion_checks() {
    const calls::CallMessage action{"call_batch", "audio", "canceled", 0};
    auto sync = snapshot(action);
    auto second = sync.conversations.front().messages.front();
    second.message_id = "second";
    sync.conversations.front().messages.push_back(second);
    second.message_id = "keep";
    sync.conversations.front().messages.push_back(second);
    const auto envelope = [](const std::string& ids, const std::string& primary = "message-opaque") {
        return "{\"payload\":{\"conversation_id\":\"room\",\"message_id\":\"" + primary +
               "\",\"message_ids\":" + ids + "}}";
    };
    for (const auto& invalid : {
             "null", "[]", "{}", "[\"message-opaque\",1]", "[\"message-opaque\",\"\"]",
             "[\"message-opaque\",\"second\",\"second\"]", "[\"second\"]",
             "[\"message-opaque\",\"bad\\u0000id\"]"}) {
        chat::ChatStore store;
        store.apply_sync(sync);
        store.apply_push("message_deleted", envelope(invalid));
        const auto conversations = store.conversation_view();
        require(std::none_of(conversations.front().messages.begin(), conversations.front().messages.end(),
                             [](const auto& item) { return item.deleted; }),
                "Invalid batch partially deleted messages");
    }
    chat::ChatStore store;
    store.set_account_scope("batch-account");
    store.apply_sync(sync);
    store.apply_push("message_deleted", envelope(R"(["message-opaque","second","not-loaded"])"));
    auto conversations = store.conversation_view();
    require(conversations.front().messages[0].deleted && !conversations.front().messages[0].call_action &&
                conversations.front().messages[1].deleted && !conversations.front().messages[1].call_action &&
                !conversations.front().messages[2].deleted && conversations.front().messages[2].call_action,
            "Batch deletion lost its selection or retained call metadata");
    backend::MessageResult late;
    late.ok = true;
    late.message_id = "not-loaded";
    late.sender_user_id = "alice";
    late.call_action = action;
    store.apply_sent_message("room", late);
    conversations = store.conversation_view();
    require(conversations.front().messages.back().deleted && !conversations.front().messages.back().call_action,
            "Late delivery resurrected an unloaded batch target");
    std::stringstream cache;
    require(store.save_to_stream(cache), "Batch tombstones did not save");
    chat::ChatStore restored;
    restored.set_account_scope("batch-account");
    require(restored.load_from_stream(cache), "Batch tombstones did not load");
    restored.apply_incremental_sync(sync);
    conversations = restored.conversation_view();
    require(conversations.front().messages[0].deleted && conversations.front().messages[1].deleted,
            "Stale sync resurrected cached batch tombstones");
    std::string identifiers = "[\"message-opaque\"";
    for (int number = 1; number < 10000; ++number) {
        identifiers += ",\"unloaded_" + std::to_string(number) + "\"";
    }
    chat::ChatStore bounded;
    bounded.apply_sync(sync);
    bounded.apply_push("message_deleted", envelope(identifiers + ",\"overflow\"]"));
    require(!bounded.conversation_view().front().messages.front().deleted, "Oversized batch changed the store");
    bounded.apply_push("message_deleted", envelope(identifiers + "]"));
    require(bounded.conversation_view().front().messages.front().deleted, "Maximum supported batch rejected");
    std::cout << "[ok] bounded atomic batch deletion, unloaded targets, cache and stale delivery\n";
}

int main(int argc, char** argv) {
    try {
        codec_checks();
        store_checks();
        batch_deletion_checks();
        require(argc >= 1 && argc <= 3, "Expected an optional owned fixture port and service mode");
        if (argc >= 2) {
            const auto port = std::stoul(argv[1]);
            require(port > 0 && port <= 65535, "Invalid fixture port");
            if (argc == 3) {
                require(std::string(argv[2]) == "service", "Unknown test mode");
                service_checks(static_cast<unsigned short>(port));
            } else {
                wire_checks(static_cast<unsigned short>(port));
            }
        }
        std::cout << "[ok] call action codec and shared store sync/result/push/cache/tombstones/account scope\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
}
