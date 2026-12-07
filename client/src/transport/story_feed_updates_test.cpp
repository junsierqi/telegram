#include "transport/control_plane_client.h"
#include "shared/protocol/message_types.h"

#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <thread>

namespace {
using telegram_like::client::transport::ControlPlaneClient;
using telegram_like::client::transport::is_story_feed_changed_event;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void parser_boundaries() {
    const std::string valid =
        R"({"type":"story_feed_changed","correlation_id":"push_story_1",)"
        R"("session_id":"owned-session","actor_user_id":"u_alice","payload":{"user_id":"u_alice"}})";
    require(is_story_feed_changed_event(valid, "owned-session", "u_alice"), "Valid owner event rejected");
    require(!is_story_feed_changed_event(valid, "different-session", "u_alice") &&
                !is_story_feed_changed_event(valid, "owned-session", "u_bob") &&
                !is_story_feed_changed_event(valid, "", "u_alice") &&
                !is_story_feed_changed_event(valid, "owned-session", ""),
            "Wrong or missing current identity accepted");
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {"story_feed_changed", "contact_list_response"},
             {"push_story_1", "ordinary-request"},
             {"\"session_id\":\"owned-session\"", "\"session_id\":7"},
             {"\"actor_user_id\":\"u_alice\"", "\"actor_user_id\":\"u_bob\""},
             {"\"payload\":{\"user_id\":\"u_alice\"}", "\"payload\":[]"},
             {"\"user_id\":\"u_alice\"", "\"user_id\":\"u_bob\""},
             {"\"user_id\":\"u_alice\"", "\"user_id\":null"},
             {"\"user_id\":\"u_alice\"", "\"missing\":\"u_alice\""}}) {
        auto malformed = valid;
        malformed.replace(malformed.find(from), from.size(), to);
        require(!is_story_feed_changed_event(malformed, "owned-session", "u_alice"), "Malformed owner event accepted");
    }
    for (const auto& malformed : {"", "null", "[]", "{", "{}", "false"}) {
        require(!is_story_feed_changed_event(malformed, "owned-session", "u_alice"), "Invalid JSON event accepted");
    }
    require(!telegram_like::client::transport::is_contacts_changed_event(valid, "owned-session", "u_alice"),
            "Story event was accepted as a contact event");
    auto contact_event = valid;
    contact_event.replace(contact_event.find("story_feed_changed"), std::string("story_feed_changed").size(),
                          "contacts_changed");
    require(!is_story_feed_changed_event(contact_event, "owned-session", "u_alice"),
            "Contact event was accepted as a story event");
    namespace wire = telegram_like::shared::protocol;
    require(static_cast<int>(wire::MessageType::kContactRemoveMany) == 58 &&
                static_cast<int>(wire::MessageType::kContactsChanged) == 59 &&
                static_cast<int>(wire::MessageType::kStoryFeedChanged) == 60 &&
                wire::to_string(wire::MessageType::kStoryFeedChanged) == "story_feed_changed",
            "Append-only event mapping changed");
}

void wait_for_sequence(ControlPlaneClient& client, std::uint64_t expected) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (client.story_feed_change_sequence() < expected && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(client.story_feed_change_sequence() == expected, "Actual owner event sequence mismatch");
}

void verify(const std::string& host, unsigned short port, const std::string& png) {
    ControlPlaneClient writer, observer, reader;
    for (auto* client : {&writer, &observer, &reader}) {
        require(client->connect(host, port), "Owned SDK connection failed");
    }
    require(writer.login("alice", "alice_pw", "story-writer").ok &&
                observer.login("alice", "alice_pw", "story-observer").ok &&
                reader.login("bob", "bob_pw", "story-reader").ok,
            "Owned SDK sign-in failed");
    require(writer.session_id() != observer.session_id(), "SDK fixture reused the same session");
    auto origin = writer.story_feed_change_sequence();
    auto other_session = observer.story_feed_change_sequence();
    auto other_account = reader.story_feed_change_sequence();
    telegram_like::client::backend::StoryOptions options;
    options.caption = "Actual portable SDK story";
    const auto published = writer.publish_story(options, png);
    require(published.ok && !published.story.id.empty(), "Actual SDK story publication failed");
    wait_for_sequence(writer, ++origin);
    wait_for_sequence(observer, ++other_session);
    wait_for_sequence(reader, ++other_account);
    const auto feed = reader.list_stories("", "active");
    require(feed.ok && feed.stories.size() == 1 && !feed.stories.front().viewed,
            "Actual SDK feed did not contain unread publication");
    require(reader.story_media(published.story.id, true).ok, "Actual SDK read failed");
    wait_for_sequence(reader, ++other_account);
    require(writer.story_feed_change_sequence() == origin &&
                observer.story_feed_change_sequence() == other_session,
            "Reader state leaked to the author's accounts");
    require(reader.story_media(published.story.id, true).ok, "Duplicate SDK read failed");
    require(reader.list_stories("", "active").stories.front().viewed,
            "Actual SDK viewed state not readable");
    require(reader.story_feed_change_sequence() == other_account, "Duplicate read notified again");
    require(writer.manage_story(published.story.id, "delete").ok, "Actual SDK deletion failed");
    wait_for_sequence(writer, ++origin);
    wait_for_sequence(observer, ++other_session);
    wait_for_sequence(reader, ++other_account);
    const auto removed = reader.list_stories("", "active");
    require(removed.ok && removed.stories.empty(), "Actual SDK deleted story remained visible");
    const auto previous = observer.story_feed_change_sequence();
    require(observer.login("bob", "bob_pw", "story-switch").ok &&
                observer.story_feed_change_sequence() == previous + 1,
            "Account rebind did not invalidate the story feed");
}
}  // namespace

int main(int argc, char** argv) {
    try {
        parser_boundaries();
        if (argc == 4) {
            std::ifstream photo(argv[3], std::ios::binary);
            require(photo.good(), "Owned raw PNG fixture could not be opened");
            const std::string contents{std::istreambuf_iterator<char>(photo), std::istreambuf_iterator<char>()};
            verify(argv[1], static_cast<unsigned short>(std::stoi(argv[2])), contents);
        } else {
            require(argc == 1, "Expected optional owned SDK host, port and PNG path");
        }
        std::cout << "Story feed update parser and requested SDK integration passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
