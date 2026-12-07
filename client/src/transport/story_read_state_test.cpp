#include "transport/control_plane_client.h"
#include "shared/protocol/message_types.h"
#include "stories/story_state.h"

#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <thread>

namespace {
using telegram_like::client::transport::ControlPlaneClient;
namespace backend = telegram_like::client::backend;
namespace stories = telegram_like::client::stories;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void wait_for_sequence(ControlPlaneClient& client, std::uint64_t sequence) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (client.story_feed_change_sequence() < sequence && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(client.story_feed_change_sequence() == sequence, "Private read-state event sequence mismatch");
}

void verify(const std::string& host, unsigned short port, const std::string& photo, const std::string& mode) {
    ControlPlaneClient writer, reader;
    require(writer.connect(host, port) && reader.connect(host, port) &&
                writer.login("alice", "alice_pw", "story-read-author").ok &&
                reader.login("bob", "bob_pw", "story-read-reader").ok,
            "Owned read-state SDK sign-in failed");
    const auto author_start = writer.story_feed_change_sequence();
    const auto reader_start = reader.story_feed_change_sequence();
    backend::StoryOptions options;
    options.caption = "Actual read-state SDK fixture";
    options.on_profile = false;
    std::vector<backend::StoryItem> published;
    const int count = mode == "happy" ? 3 : 1;
    for (int index = 0; index < count; ++index) {
        const auto result = writer.publish_story(options, photo);
        require(result.ok && result.story.publication_order == index + 1, "Actual durable publication order missing");
        published.push_back(result.story);
    }
    wait_for_sequence(writer, author_start + count);
    wait_for_sequence(reader, reader_start + count);

    if (mode == "legacy") {
        require(reader.story_photo(published[0].id, true).ok, "Actual legacy media read failed");
        const auto listed = reader.list_stories("u_alice", "active");
        require(listed.ok && listed.stories.size() == 1 && listed.stories[0].viewed && listed.stories[0].read &&
                    listed.stories[0].publication_order == 0,
                "Missing additive metadata broke legacy actual-view compatibility");
        return;
    }
    if (mode == "bad-receipt-read" || mode == "bad-receipt-id") {
        const auto acknowledged = reader.mark_story_read(published[0].id, true);
        require(!acknowledged.ok && acknowledged.error_code == "bad_response",
                "Malformed committed receipt was reported as SDK success");
        const auto listed = reader.list_stories("u_alice", "active");
        require(listed.ok && listed.stories.size() == 1 && listed.stories[0].read && listed.stories[0].viewed,
                "Unknown response outcome was mistaken for a rolled-back server mutation");
        return;
    }
    if (mode != "happy") {
        const auto listed = reader.list_stories("u_alice", "active");
        require(!listed.ok && listed.error_code == "bad_response" && listed.stories.empty(),
                "Malformed additive Story metadata was accepted by the actual SDK");
        return;
    }

    const auto before = reader.list_stories("u_alice", "active");
    require(before.ok && before.stories.size() == 3, "Actual owner metadata missing");
    const auto ordered = stories::ordered_owner_stories(before.stories, "u_alice");
    require(ordered[0].id == published[0].id && ordered[2].id == published[2].id &&
                stories::first_story_to_open(ordered) == 0,
            "Actual wire metadata did not drive shared source ordering");
    const auto cursor = reader.mark_story_read(published[1].id, false);
    require(cursor.ok && cursor.story.read && !cursor.story.viewed, "Cursor-only receipt invented an actual view");
    wait_for_sequence(reader, reader_start + count + 1);
    auto listed = reader.list_stories("u_alice", "active");
    const auto read = stories::ordered_owner_stories(listed.stories, "u_alice");
    require(listed.ok && read[0].read && read[1].read && !read[2].read &&
                !read[0].viewed && !read[1].viewed && stories::first_story_to_open(read) == 2,
            "Actual boundary did not preserve independent viewed/read state");
    const auto viewed = reader.mark_story_read(published[1].id, true);
    require(viewed.ok && viewed.story.read && viewed.story.viewed, "Actual view receipt failed");
    require(writer.story_feed_change_sequence() == author_start + count &&
                reader.story_feed_change_sequence() == reader_start + count + 1,
            "Analytics-only view leaked a feed update or notified another account");
    require(reader.mark_story_read(published[2].id, false).ok, "Actual last-item read failed");
    wait_for_sequence(reader, reader_start + count + 2);
    listed = reader.list_stories("u_alice", "active");
    require(listed.ok && stories::first_story_to_open(stories::ordered_owner_stories(listed.stories, "u_alice")) == 0,
            "All-read actual source did not use the oldest fallback");
    require(writer.manage_story(published[2].id, "delete").ok, "Actual latest Story deletion failed");
    wait_for_sequence(writer, author_start + count + 1);
    wait_for_sequence(reader, reader_start + count + 3);
    const auto fresh = writer.publish_story(options, photo);
    require(fresh.ok && fresh.story.publication_order == 4 && fresh.story.id != published[2].id,
            "Deleting the latest Story reused its durable source order");
    wait_for_sequence(writer, author_start + count + 2);
    wait_for_sequence(reader, reader_start + count + 4);
    listed = reader.list_stories("u_alice", "active");
    const auto final = stories::ordered_owner_stories(listed.stories, "u_alice");
    require(listed.ok && final.size() == 3 && final.back().id == fresh.story.id && !final.back().read &&
                !final.back().viewed && stories::first_story_to_open(final) == 2,
            "A future publication inherited a deleted item's old read boundary");
}
}  // namespace

int main(int argc, char** argv) {
    try {
        namespace wire = telegram_like::shared::protocol;
        require(static_cast<int>(wire::MessageType::kContactRemoveMany) == 58 &&
                    static_cast<int>(wire::MessageType::kContactsChanged) == 59 &&
                    static_cast<int>(wire::MessageType::kStoryFeedChanged) == 60 &&
                    static_cast<int>(wire::MessageType::kStoryReadRequest) == 61 &&
                    wire::to_string(wire::MessageType::kStoryReadRequest) == "story_read_request",
                "Append-only Story receipt wire mapping changed");
        if (argc == 5) {
            std::ifstream input(argv[3], std::ios::binary);
            require(input.good(), "Owned raw photo fixture missing");
            const std::string photo{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
            verify(argv[1], static_cast<unsigned short>(std::stoi(argv[2])), photo, argv[4]);
        } else {
            require(argc == 1, "Expected optional host/port/photo/mode");
        }
        std::cout << "Story read/order actual SDK or requested mapping checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
