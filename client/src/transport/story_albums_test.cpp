#include "transport/control_plane_client.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>

namespace {
namespace backend = telegram_like::client::backend;
using telegram_like::client::transport::ControlPlaneClient;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 4 || argc == 5, "Expected owned host/port/photo and optional metadata mode");
        const std::string mode = argc == 5 ? argv[4] : "full";
        require(mode == "full" || mode == "metadata-compatible" || mode == "metadata-malformed",
            "Unknown owned metadata fixture mode");
        const int port = std::stoi(argv[2]);
        require(port > 0 && port < 65536, "Invalid owned service port");
        std::ifstream input(argv[3], std::ios::binary);
        const std::string photo{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        require(!photo.empty(), "Owned album photo missing");
        ControlPlaneClient alice;
        require(alice.connect(argv[1], static_cast<unsigned short>(port))
            && alice.login("alice", "alice_pw", "story-albums-sdk").ok, "Actual Core album login failed");
        backend::StoryOptions options;
        options.audience = "only_me";
        const auto first = alice.publish_story(options, photo);
        const auto second = alice.publish_story(options, photo);
        require(first.ok && second.ok, "Actual album Story publication failed");
        auto current = alice.story_albums("u_alice");
        if (mode != "full") {
            if (mode == "metadata-compatible") {
                require(current.ok && !current.has_own_stories,
                    "Optional legacy/false metadata was not compatible");
            } else {
                require(!current.ok && current.error_code == "bad_response",
                    "Malformed own-story metadata was accepted by Core");
            }
            std::cout << "[ok] actual Core album metadata " << mode << '\n';
            return 0;
        }
        require(current.ok && current.can_edit && current.can_reorder
            && current.has_own_stories && current.albums.empty(),
            "Typed album capability missing");
        const auto candidates = alice.list_stories("u_alice", "album_candidates");
        require(candidates.ok && candidates.stories.size() == 2 && candidates.next_before.empty(),
            "Actual typed own album catalogue was incomplete");
        std::set<std::string> candidate_ids;
        for (const auto& story : candidates.stories) {
            require(story.owner_user_id == "u_alice", "Typed album catalogue crossed account ownership");
            candidate_ids.insert(story.id);
        }
        require(candidate_ids == std::set<std::string>{first.story.id, second.story.id},
            "Typed album catalogue lost or duplicated actual private Stories");
        backend::StoryAlbumMutation mutation;
        mutation.title = "Reversed";
        mutation.story_ids = {second.story.id, first.story.id};
        current = alice.story_albums("u_alice", mutation);
        require(current.ok && current.revision == 1 && current.albums.size() == 1,
            "Existing typed album create changed");
        const auto original = current.albums.front();
        require(original.stories.size() == 2 && original.stories[0].id == second.story.id
            && original.stories[1].id == first.story.id, "Typed album member order was sorted");
        mutation.revision = current.revision;
        mutation.title = "Empty";
        mutation.story_ids.clear();
        current = alice.story_albums("u_alice", mutation);
        require(current.ok && current.revision == 2 && current.albums.size() == 2,
            "Typed empty album create failed");
        const std::vector<std::string> order{current.albums[1].id, original.id};
        const auto changed = alice.reorder_story_albums("u_alice", current.revision, order);
        require(changed.ok && changed.revision == 3 && changed.albums.size() == 2
            && changed.albums[0].id == order[0] && changed.albums[1].id == order[1]
            && changed.albums[1].stories[0].id == second.story.id,
            "Actual typed collection reorder or unchanged member order failed");
        const auto same = alice.reorder_story_albums("u_alice", changed.revision, order);
        require(same.ok && same.revision == changed.revision, "Typed no-op advanced album revision");
        require(alice.reorder_story_albums("u_alice", current.revision, order).error_code == "story_album_conflict",
            "Typed stale revision bypassed server");
        require(alice.reorder_story_albums("u_alice", changed.revision, {order[0]}).error_code == "invalid_input_payload",
            "Typed incomplete permutation bypassed server");
        ControlPlaneClient bob;
        require(bob.connect(argv[1], static_cast<unsigned short>(port))
            && bob.login("bob", "bob_pw", "story-albums-sdk-foreign").ok, "Foreign album SDK login failed");
        const auto denied_candidates = bob.list_stories("u_alice", "album_candidates");
        require(!denied_candidates.ok && denied_candidates.error_code == "conversation_access_denied",
            "Typed album catalogue disclosed another account's candidates");
        require(bob.reorder_story_albums("u_alice", changed.revision, order).error_code == "invalid_input_payload",
            "Typed reorder crossed owner permission");
        const auto foreign = bob.story_albums("u_alice");
        require(foreign.ok && !foreign.can_edit && !foreign.can_reorder
            && !foreign.has_own_stories && foreign.albums.empty(),
            "Typed foreign projection exposed private album members");
        std::cout << "[ok] actual Qt-free album CRUD/member order/collection reorder/no-op/revision/owner\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
