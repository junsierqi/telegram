#include "chat/chat_store.h"
#include "transport/control_plane_client.h"
#include "transport/json_value.h"

#include <fstream>
#include <iterator>

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using telegram_like::client::chat::ChatStore;
using telegram_like::client::chat::Conversation;
using telegram_like::client::transport::ControlPlaneClient;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

const Conversation& room(const ChatStore& store) {
    for (const auto& peer : store.conversation_view()) {
        if (peer.conversation_id == "names_room") {
            return peer;
        }
    }
    throw std::runtime_error("The authenticated public-name room is missing");
}

void expect_names(const Conversation& peer, const std::string& bob) {
    require(peer.user_display_names.at("u_bob") == bob &&
                peer.user_display_names.at("u_former") == "Former caf\xc3\xa9 \xe4\xb8\xad\xe6\x96\x87" &&
                peer.user_display_names.at("opaque_phone") == "New user" &&
                peer.user_display_names.at("opaque_email") == "Email Member",
            "Public names were lost, replaced with private contact aliases, or not decoded as UTF-8");
    for (const auto* id : {"u_hidden_name", "u_deleted_name", "u_scheduled_name", "u_private_name"}) {
        require(!peer.user_display_names.contains(id), "A hidden/private historical author leaked into the SDK/store");
    }
}

void save_and_reload(ChatStore& store, const std::string& path, const std::string& bob) {
    std::string error;
    require(store.save_to_file(path, &error), "The real portable account cache could not be saved");
    ChatStore restored;
    require(restored.load_from_file(path, &error), "The portable public-name cache could not be reloaded");
    require(restored.current_user_id() == "u_alice" && restored.account_scope() == "user-names/alice",
            "Public-name cache lost its account binding");
    expect_names(room(restored), bob);
    require(room(restored).user_names_version == room(store).user_names_version,
            "The separate name version did not survive the cache");
}

void run(const std::string& host, unsigned short port, const std::string& path, const std::string& mode) {
    ControlPlaneClient alice;
    require(alice.connect(host, port) && alice.login("alice", "alice_pw", "names-cpp-alice").ok,
            "Real portable Alice login failed");
    if (mode == "profile-names") {
        using namespace telegram_like::client::transport;
        std::ifstream stream(path);
        const std::string source{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
        JsonValue value;
        require(JsonParser(source).parse(value) && value.is_array(), "Missing profile-name scenarios");
        for (const auto& item : *value.as_array()) {
            require(item.is_object(), "Invalid profile-name scenario");
            const auto& scenario = *item.as_object();
            const auto mode = string_or_empty(scenario, "mode");
            const auto first = string_or_empty(scenario, "first_name");
            const auto last = string_or_empty(scenario, "last_name");
            const auto response = mode == "get" ? alice.profile_get()
                : mode == "legacy" ? alice.profile_update(string_or_empty(scenario, "display_name"))
                : alice.profile_update_name_parts({first, last});
            const auto error = string_or_empty(scenario, "expected_error");
            if (!error.empty()) {
                require(!response.ok && response.error_code == error && !response.name_parts,
                        "Profile name SDK did not reject the witnessed error without partial data");
                continue;
            }
            require(response.ok && response.user_id == "u_alice", "Profile name SDK request failed");
            const auto capability = find_member(scenario, "supported");
            const bool supported = !capability || !std::holds_alternative<bool>(capability->storage)
                || std::get<bool>(capability->storage);
            require(response.name_parts_supported == supported, "Profile name capability mismatch");
            const auto unknown = find_member(scenario, "unknown");
            if (!supported || (unknown && std::get<bool>(unknown->storage))) {
                require(!response.name_parts, "SDK guessed name parts from a legacy display name");
            } else {
                require(response.name_parts && response.name_parts->first_name == first
                        && response.name_parts->last_name == last, "SDK lost exact name boundaries");
            }
            const auto display = find_member(scenario, "display_name");
            if (display && display->is_string()) {
                require(response.display_name == *display->as_string(), "SDK public full name mismatch");
            }
        }
        alice.disconnect();
        return;
    }
    if (mode == "legacy") {
        const auto sync = alice.conversation_sync();
        require(sync.ok && !sync.conversations.empty() &&
                    std::all_of(sync.conversations.begin(), sync.conversations.end(),
                                [](const auto& peer) { return !peer.user_display_names; }),
                "An old service without optional names stopped working or fabricated a name snapshot");
        alice.disconnect();
        return;
    }
    ChatStore store;
    store.set_account_scope("user-names/alice");
    store.set_current_user("u_alice");
    if (mode == "resume") {
        std::string error;
        require(store.load_from_file(path, &error), "The prior-process public-name cache is unavailable");
        expect_names(room(store), "SDK Renamed Bob");
        const auto history_size = room(store).messages.size();
        const auto recovery = alice.conversation_sync_since(store.sync_cursors());
        require(recovery.ok && !recovery.conversations.empty(), "Offline rename left no recoverable metadata change");
        store.apply_incremental_sync(recovery);
        expect_names(room(store), "Offline Bob");
        require(room(store).messages.size() == history_size, "A names-only recovery replaced or duplicated history");
        save_and_reload(store, path, "Offline Bob");
    } else {
        const auto original = alice.conversation_sync();
        require(original.ok, "The actual initial name snapshot failed");
        store.apply_sync(original);
        store.set_selected_conversation("names_room");
        expect_names(room(store), "Bob");
        require(std::none_of(store.conversation_view().begin(), store.conversation_view().end(),
                             [](const auto& peer) { return peer.conversation_id == "names_private"; }),
                "An unrelated private conversation entered the actor store");
        auto second = store.fork_view();
        second.set_selected_conversation("conv_alice_bob");
        ControlPlaneClient bob;
        require(bob.connect(host, port) && bob.login("bob", "bob_pw", "names-cpp-bob").ok &&
                    bob.profile_update("SDK Renamed Bob").ok,
                "The second real actor could not rename its public profile");
        const auto updated = alice.conversation_sync_since(store.sync_cursors());
        require(updated.ok && !updated.conversations.empty(), "Real rename was not recoverable through existing sync");
        store.apply_incremental_sync(updated);
        expect_names(room(store), "SDK Renamed Bob");
        expect_names(room(second), "SDK Renamed Bob");
        require(store.selected_conversation_id() == "names_room" &&
                    second.selected_conversation_id() == "conv_alice_bob" && &room(store) == &room(second),
                "Canonical name sharing coupled per-view selection or copied account data");
        auto stale = original;
        stale.full_snapshot = false;
        stale.conversations.erase(std::remove_if(stale.conversations.begin(), stale.conversations.end(),
                                                 [](const auto& peer) { return peer.conversation_id != "names_room"; }),
                                  stale.conversations.end());
        require(stale.conversations.size() == 1, "The real stale metadata counterexample is missing");
        stale.conversations.front().full_snapshot = true;
        store.apply_incremental_sync(stale);
        expect_names(room(store), "SDK Renamed Bob");
        const auto current = alice.conversation_sync();
        require(current.ok, "Could not restore the actual current snapshot after stale replay");
        store.apply_sync(current);
        const auto version = room(store).user_names_version;
        const auto recovery_cursor = room(store).sync_version;
        const auto frame = [&](const std::string& names, const std::string& revision) {
            return "{\"type\":\"conversation_updated\",\"payload\":{\"conversation_id\":\"names_room\",\"version\":" +
                   revision + ",\"user_display_names\":" + names + "}}";
        };
        store.apply_push("conversation_updated", frame("17", std::to_string(version + 10)));
        store.apply_push("conversation_updated", frame("{}", "\"invalid\""));
        expect_names(room(store), "SDK Renamed Bob");
        require(room(store).user_names_version == version, "Malformed optional names advanced the accepted revision");
        store.apply_push("conversation_updated",
                         frame("{\"u_bob\":\"SDK Renamed Bob\",\"bad\":17}", std::to_string(version + 1)));
        require(room(store).user_display_names.at("u_bob") == "SDK Renamed Bob" &&
                    !room(store).user_display_names.contains("bad") && room(store).sync_version == recovery_cursor,
                "Names-only push accepted a nonstring or acknowledged unrelated missed changes");
        store.apply_sync(current);
        require(alice.add_contact_with_alias("u_bob", "Private alias").ok,
                "The real actor could not set a private contact alias");
        const auto public_sync = alice.conversation_sync();
        require(public_sync.ok, "Contact mutation broke conversation sync");
        store.apply_sync(public_sync);
        expect_names(room(store), "SDK Renamed Bob");
        require(alice.remove_contact("u_bob").ok, "The real contact alias could not be removed");
        save_and_reload(store, path, "SDK Renamed Bob");
        bob.disconnect();
    }
    alice.disconnect();
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 5, "Usage: user_names_test host port cache prepare|resume|legacy");
        run(argv[1], static_cast<unsigned short>(std::stoi(argv[2])), argv[3], argv[4]);
        std::cout << "[ok] portable user names " << argv[4] << ": real SDK, canonical views, versions and cache\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
