#include "chat/chat_store.h"
#include "transport/conversation_preferences_state.h"

#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace backend = telegram_like::client::backend;
namespace chat = telegram_like::client::chat;
namespace transport = telegram_like::client::transport;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

std::string envelope(const std::string& state) {
    return "{\"payload\":{\"conversation_id\":\"peer\",\"archived\":false,\"muted_until_ms\":0},"
        "\"preferences_state\":" + state + "}";
}

const char* canonical = R"({"conversation_id":"peer","user_id":"alice","pinned":true,"archived":true,"muted_until_ms":-1,"version":2})";

transport::JsonValue json(const std::string& text) {
    transport::JsonValue result;
    require(transport::JsonParser(text).parse(result) && result.is_object(), "Fixture JSON is invalid");
    return result;
}

backend::SyncResult initial() {
    backend::SyncResult result;
    result.ok = true;
    backend::SyncedConversation peer;
    peer.conversation_id = "peer";
    peer.title = "Preference owner";
    peer.participant_user_ids = {"alice", "bob"};
    peer.version = 7;
    peer.unread_count = 3;
    backend::SyncedMessage message;
    message.message_id = "opaque-message";
    message.sender_user_id = "bob";
    message.text = "Existing unseen message";
    peer.messages.push_back(message);
    result.conversations.push_back(peer);
    return result;
}

void verify() {
    const auto root = json(envelope(canonical));
    const auto decoded = transport::parse_conversation_preferences_state(*root.as_object());
    require(decoded && decoded->pinned && decoded->archived && decoded->muted_until_ms == -1
                && decoded->version == 2, "Valid canonical state did not decode");
    for (const auto& field : std::vector<std::pair<std::string, std::string>>{
            {"\"pinned\":true", "\"pinned\":1"},
            {"\"archived\":true", "\"archived\":\"true\""},
            {"\"version\":2", "\"version\":true"},
            {"\"version\":2", "\"version\":2.5"},
            {"\"version\":2", "\"version\":2147483648"},
            {"\"version\":2", "\"version\":-1"},
            {"\"muted_until_ms\":-1", "\"muted_until_ms\":0.25"},
            {"\"muted_until_ms\":-1", "\"muted_until_ms\":9007199254740992"},
            {"\"user_id\":\"alice\"", "\"user_id\":\"\""}}) {
        std::string text(canonical);
        const auto offset = text.find(field.first);
        require(offset != std::string::npos, "Malformed fixture replacement missing");
        text.replace(offset, field.first.size(), field.second);
        const auto invalid = json(envelope(text));
        require(!transport::valid_conversation_preferences_state(*invalid.as_object())
                    && !transport::parse_conversation_preferences_state(*invalid.as_object()),
                "Malformed canonical metadata was accepted as authoritative or legacy");
    }
    const auto absent = json("{}");
    const auto nullable = json("{\"preferences_state\":null}");
    require(transport::valid_conversation_preferences_state(*absent.as_object())
                && transport::valid_conversation_preferences_state(*nullable.as_object()), "Legacy optional state rejected");

    chat::ChatStore store;
    store.set_account_scope("owned-preferences");
    store.set_current_user("alice");
    require(store.current_user_id() == "alice", "Fixture lost its account owner");
    store.set_selected_read_active(false);
    auto bootstrap = initial();
    store.apply_sync(bootstrap);
    const auto before_cursor = store.sync_cursors().front();
    require(store.apply_preferences_state(*decoded), "Canonical flags did not merge");
    auto older = *decoded;
    older.version = 1;
    older.pinned = false;
    require(!store.apply_preferences_state(older), "Older state reversed flags");
    auto foreign = *decoded;
    foreign.version = 9;
    foreign.user_id = "bob";
    require(!store.apply_preferences_state(foreign), "Foreign account changed flags");
    foreign.user_id = "alice";
    foreign.conversation_id = "missing";
    require(!store.apply_preferences_state(foreign) && store.conversation_view().size() == 1,
            "Preference state created an unknown peer");
    auto conflict = *decoded;
    conflict.pinned = false;
    require(!store.apply_preferences_state(conflict), "Conflicting duplicate state changed flags");
    store.apply_incremental_sync(bootstrap);
    store.apply_history_page(bootstrap);
    auto full_history = bootstrap;
    full_history.conversations.front().full_snapshot = true;
    store.apply_incremental_sync(full_history);
    require(store.conversation_view().front().pinned && store.conversation_view().front().archived
                && store.conversation_view().front().preference_version == 2,
            "Legacy incremental/history replacement overwrote canonical flags");
    store.apply_push("conversation_preferences_changed", envelope(canonical));
    require(store.sync_cursors().front().version == before_cursor.version
                && store.sync_cursors().front().last_message_id == before_cursor.last_message_id
                && store.sync_cursors().front().preference_version == 2,
            "Preference event advanced or lost an unrelated cursor");
    auto newest = *decoded;
    newest.version = 3;
    newest.pinned = false;
    require(store.apply_preferences_state(newest), "Newer state was lost");
    store.apply_push("conversation_preferences_changed", envelope(canonical));
    require(!store.conversation_view().front().pinned, "Late push reversed newer state");
    store.apply_push("conversation_preferences_changed",
        R"({"payload":{"conversation_id":"peer","archived":false,"muted_until_ms":0}})");
    require(store.conversation_view().front().archived, "Legacy event bypassed modern ordering");

    std::ostringstream output;
    require(store.save_to_stream(output), "Canonical cache encoding failed");
    chat::ChatStore restored;
    std::istringstream input(output.str());
    require(restored.load_from_stream(input) && restored.conversation_view().front().preference_version == 3
                && restored.conversation_view().front().archived, "Canonical cache did not restore");
    std::ostringstream before_invalid;
    require(restored.save_to_stream(before_invalid), "Restored cache encoding failed");
    auto malformed = output.str();
    const auto offset = malformed.find("\"preference_version\":3");
    require(offset != std::string::npos, "Version missing from cache");
    malformed.replace(offset, std::string("\"preference_version\":3").size(), "\"preference_version\":true");
    std::istringstream invalid_cache(malformed);
    require(!restored.load_from_stream(invalid_cache), "Malformed preference version restored");
    std::ostringstream unchanged;
    require(restored.save_to_stream(unchanged) && unchanged.str() == before_invalid.str(), "Rejected cache mutated live state");
    restored.apply_sync(bootstrap);
    require(restored.conversation_view().front().preference_version == 0
                && !restored.conversation_view().front().pinned, "Fresh authenticated bootstrap did not reset cache authority");
}
void verify_manual_unread() {
    const auto marked_json = json(envelope(R"({"conversation_id":"peer","user_id":"alice","pinned":false,"archived":false,"muted_until_ms":0,"version":1,"unread_mark":true})"));
    const auto marked = transport::parse_conversation_preferences_state(*marked_json.as_object());
    require(marked && marked->unread_mark && *marked->unread_mark, "Manual reminder bool did not decode");
    for (const auto* invalid : {"null", "1", "\"true\""}) {
        auto body = std::string(R"({"conversation_id":"peer","user_id":"alice","pinned":false,"archived":false,"muted_until_ms":0,"version":1,"unread_mark":)") + invalid + "}";
        const auto parsed = json(envelope(body));
        require(!transport::valid_conversation_preferences_state(*parsed.as_object()), "Malformed manual reminder accepted");
    }
    chat::ChatStore store;
    store.set_account_scope("manual-owner");
    store.set_current_user("alice");
    store.set_selected_read_active(false);
    auto bootstrap = initial();
    bootstrap.conversations.front().unread_count = 0;
    bootstrap.conversations.front().read_markers.push_back({"alice", "opaque-message"});
    store.apply_sync(bootstrap);
    const auto cursor = store.sync_cursors().front();
    require(store.apply_preferences_state(*marked), "Manual reminder did not apply to known peer");
    require(store.conversation_view().front().unread_mark && store.conversation_view().front().unread_count == 0
                && store.conversation_view().front().read_markers.front().last_read_message_id == "opaque-message"
                && store.sync_cursors().front().version == cursor.version
                && store.sync_cursors().front().last_message_id == cursor.last_message_id,
            "Manual reminder fabricated an unread message, rewound a receipt or acknowledged a message cursor");
    auto conflict = *marked;
    conflict.unread_mark = false;
    require(!store.apply_preferences_state(conflict) && store.conversation_view().front().unread_mark,
            "Conflicting equal preference version cleared reminder");
    auto legacy = *marked;
    legacy.unread_mark.reset();
    legacy.version = 2;
    legacy.pinned = true;
    require(store.apply_preferences_state(legacy) && store.conversation_view().front().unread_mark,
            "Absent legacy mark field overwrote a known reminder");
    bootstrap.conversations.front().full_snapshot = true;
    store.apply_incremental_sync(bootstrap);
    store.apply_history_page(bootstrap);
    require(store.conversation_view().front().unread_mark, "History replacement lost a manual reminder");
    std::ostringstream encoded;
    require(store.save_to_stream(encoded), "Manual reminder cache save failed");
    chat::ChatStore restored;
    std::istringstream input(encoded.str());
    require(restored.load_from_stream(input) && restored.conversation_view().front().unread_mark
                && restored.conversation_view().front().unread_count == 0, "Manual reminder did not survive private cache");
    auto invalid = encoded.str();
    const auto key = std::string(R"("unread_mark":true)");
    const auto offset = invalid.find(key);
    require(offset != std::string::npos, "Manual reminder missing from actual cache encoding");
    invalid.replace(offset, key.size(), R"("unread_mark":1)");
    std::istringstream invalid_input(invalid);
    require(!restored.load_from_stream(invalid_input) && restored.conversation_view().front().unread_mark,
            "Invalid reminder cache changed canonical state");
    auto clear = *marked;
    clear.unread_mark = false;
    clear.version = 3;
    require(store.apply_preferences_state(clear) && !store.conversation_view().front().unread_mark,
            "New canonical clear was lost");
    require(!store.apply_preferences_state(*marked) && !store.conversation_view().front().unread_mark,
            "Old mark ACK reversed a newer clear");
    auto empty = bootstrap;
    empty.conversations.front().messages.clear();
    empty.conversations.front().read_markers.clear();
    store.apply_sync(empty);
    require(store.apply_preferences_state(*marked) && store.conversation_view().front().messages.empty()
                && store.conversation_view().front().unread_count == 0,
            "Empty-history reminder invented message data");
}
} // namespace

int main() {
    try {
        verify();
        verify_manual_unread();
        std::cout << "[ok] strict private preferences, independent ordering/cursors, history and transactional cache\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
