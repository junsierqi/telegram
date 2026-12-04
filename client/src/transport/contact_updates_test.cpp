#include "transport/control_plane_client.h"
#include "shared/protocol/message_types.h"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using telegram_like::client::transport::ControlPlaneClient;
using telegram_like::client::transport::is_contacts_changed_event;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void parser_boundaries() {
    const std::string valid =
        R"({"type":"contacts_changed","correlation_id":"push_contact_1","session_id":"owned-session","actor_user_id":"u_alice","payload":{"user_id":"u_alice"}})";
    require(is_contacts_changed_event(valid, "owned-session", "u_alice"), "Valid owner event rejected");
    require(!is_contacts_changed_event(valid, "different-session", "u_alice") &&
                !is_contacts_changed_event(valid, "owned-session", "u_bob") &&
                !is_contacts_changed_event(valid, "", "u_alice") &&
                !is_contacts_changed_event(valid, "owned-session", ""),
            "Wrong or missing current identity accepted");
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {"contacts_changed", "contact_list_response"},
             {"push_contact_1", "ordinary-request"},
             {"\"session_id\":\"owned-session\"", "\"session_id\":7"},
             {"\"actor_user_id\":\"u_alice\"", "\"actor_user_id\":\"u_bob\""},
             {"\"payload\":{\"user_id\":\"u_alice\"}", "\"payload\":[]"},
             {"\"user_id\":\"u_alice\"", "\"user_id\":\"u_bob\""},
             {"\"user_id\":\"u_alice\"", "\"user_id\":null"},
             {"\"user_id\":\"u_alice\"", "\"missing\":\"u_alice\""}}) {
        auto malformed = valid;
        malformed.replace(malformed.find(from), from.size(), to);
        require(!is_contacts_changed_event(malformed, "owned-session", "u_alice"), "Malformed owner event accepted");
    }
    for (const auto& malformed : {"", "null", "[]", "{", "{}", "false"}) {
        require(!is_contacts_changed_event(malformed, "owned-session", "u_alice"), "Invalid JSON event accepted");
    }
    namespace wire = telegram_like::shared::protocol;
    require(static_cast<int>(wire::MessageType::kContactRemoveMany) == 58 &&
                static_cast<int>(wire::MessageType::kContactsChanged) == 59 &&
                wire::to_string(wire::MessageType::kContactsChanged) == "contacts_changed",
            "Append-only contact event mapping changed");
}

void wait_for_sequence(ControlPlaneClient& client, std::uint64_t expected) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (client.contacts_change_sequence() < expected && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(client.contacts_change_sequence() == expected, "Actual owner event sequence mismatch");
}

void verify(const std::string& host, unsigned short port) {
    ControlPlaneClient writer, observer, unrelated;
    for (auto* client : {&writer, &observer, &unrelated}) {
        require(client->connect(host, port), "Owned SDK connection failed");
    }
    require(writer.login("alice", "alice_pw", "contacts-writer").ok &&
                observer.login("alice", "alice_pw", "contacts-observer").ok &&
                unrelated.login("bob", "bob_pw", "contacts-unrelated").ok,
            "Owned SDK sign-in failed");
    require(writer.session_id() != observer.session_id(), "SDK fixture reused the same session");
    const auto origin = writer.contacts_change_sequence();
    const auto foreign = unrelated.contacts_change_sequence();
    auto expected = observer.contacts_change_sequence();
    require(writer.add_contact_with_alias("u_bob", "Remote before").ok, "Actual add failed");
    wait_for_sequence(observer, ++expected);
    const auto added = observer.list_contacts();
    require(added.ok && added.contacts.size() == 1 && added.contacts.front().display_name == "Remote before",
            "Remote add not readable");
    require(writer.edit_contact("u_bob", "Remote after").ok, "Actual edit failed");
    wait_for_sequence(observer, ++expected);
    const auto edited = observer.list_contacts();
    require(edited.ok && edited.contacts.size() == 1 && edited.contacts.front().display_name == "Remote after",
            "Remote edit not readable");
    require(writer.edit_contact("u_bob", "Remote after").ok && writer.remove_contacts({"absent"}).ok &&
                !writer.remove_contact("absent").ok,
            "Existing no-op/error contract changed");
    require(writer.remove_contacts({"u_bob", "u_bob"}).ok, "Actual batch delete failed");
    wait_for_sequence(observer, ++expected);
    require(observer.list_contacts().ok && observer.list_contacts().contacts.empty(), "Remote delete not readable");
    require(writer.add_contact("u_bob").ok, "Actual re-add failed");
    wait_for_sequence(observer, ++expected);
    require(writer.remove_contact("u_bob").ok, "Actual single delete failed");
    wait_for_sequence(observer, ++expected);
    require(writer.contacts_change_sequence() == origin && unrelated.contacts_change_sequence() == foreign,
            "Origin or unrelated owner received a contact event");
    const auto old = observer.contacts_change_sequence();
    require(observer.login("bob", "bob_pw", "contacts-switch").ok && observer.contacts_change_sequence() == old + 1,
            "Account rebind did not invalidate the directory");
}
} // namespace

int main(int argc, char** argv) {
    try {
        parser_boundaries();
        if (argc == 3) {
            verify(argv[1], static_cast<unsigned short>(std::stoi(argv[2])));
        } else {
            require(argc == 1, "Expected optional owned SDK host and port");
        }
        std::cout << "Contact update parser and requested SDK integration passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
