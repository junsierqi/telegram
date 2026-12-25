#include "transport/control_plane_client.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>

namespace {
using telegram_like::client::transport::ControlPlaneClient;
namespace backend = telegram_like::client::backend;
using Operation = backend::StoryManageOperation;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void verify_pins(const std::string& host, unsigned short port, const std::string& photo, const std::string& mode) {
    require(std::set<std::string>{"pin-happy", "pin-drop", "pin-rollback", "pin-partial", "pin-metadata"}.contains(mode),
        "Unknown owned pin SDK scenario");
    ControlPlaneClient alice;
    require(alice.connect(host, port) && alice.login("alice", "alice_pw", "story-pin-sdk").ok,
        "Actual pin SDK login failed");
    backend::StoryOptions options;
    options.audience = "only_me";
    std::vector<std::string> ids;
    for (int index = 0; index < 4; ++index) {
        const auto result = alice.publish_story(options, photo);
        require(result.ok, "Actual pin SDK publication failed");
        ids.push_back(result.story.id);
    }
    const std::vector<std::string> selected{ids[0], ids[1]};
    const auto first = alice.manage_stories(selected, Operation::PinToTop);
    if (mode == "pin-drop" || mode == "pin-rollback" || mode == "pin-partial") {
        const auto error = mode == "pin-drop" ? "transport_error" : mode == "pin-rollback" ? "unknown" : "bad_response";
        require(!first.ok && first.error_code == error, "Unconfirmed pin intent was reported as successful");
        require(alice.manage_stories(selected, Operation::PinToTop).ok, "Same pin intent retry failed");
    } else {
        require(first.ok, "Actual pin SDK mutation failed");
    }
    auto page = alice.list_stories("u_alice", "profile");
    if (mode == "pin-metadata") {
        require(!page.ok && page.error_code == "bad_response", "Malformed typed pin metadata was accepted");
        page = alice.list_stories("u_alice", "profile");
    }
    require(page.ok && page.stories.size() == 4 && page.pin_limit == 3 && page.pinned_count == 2,
        "Actual profile pin capability/state missing");
    require(page.stories[0].id == ids[1] && page.stories[1].id == ids[0]
        && page.stories[0].pinned_to_top && page.stories[1].pinned_to_top
        && !page.stories[2].pinned_to_top, "Actual Core pin order/flags do not match server order");
    require(alice.manage_stories({ids[2]}, Operation::PinToTop).ok, "Third Story pin failed");
    const auto limit = alice.manage_stories({ids[3]}, Operation::PinToTop);
    require(!limit.ok && limit.error_code == "invalid_input_payload", "Core bypassed server pin limit");
    require(alice.manage_stories(selected, Operation::UnpinFromTop).ok, "Typed unpin failed");
    require(alice.manage_stories({ids[2]}, Operation::RemoveFromProfile).ok, "Pinned Story archive failed");
    page = alice.list_stories("u_alice", "profile");
    require(page.ok && page.pinned_count == 0 && page.stories.size() == 3,
        "Archive did not clear the authoritative pin reference");
    ControlPlaneClient bob;
    require(bob.connect(host, port) && bob.login("bob", "bob_pw", "story-pin-foreign-sdk").ok,
        "Foreign pin SDK login failed");
    require(bob.manage_stories({ids[0]}, Operation::PinToTop).error_code == "unknown_message",
        "Typed pin crossed account ownership");
}

void verify(const std::string& host, unsigned short port, const std::string& photo, const std::string& mode) {
    if (mode.starts_with("pin-")) {
        verify_pins(host, port, photo, mode);
        return;
    }
    const std::set<std::string> modes{"happy", "drop", "rollback", "partial", "wrong-id", "wrong-owner",
        "wrong-operation", "wrong-request", "duplicate", "wrong-type"};
    require(modes.contains(mode), "Unknown owned Story management scenario");
    ControlPlaneClient alice;
    require(alice.connect(host, port), "Actual Story SDK connection failed");
    require(alice.login("alice", "alice_pw", "story-management-sdk").ok, "Actual Story SDK login failed");
    std::vector<std::string> ids;
    backend::StoryOptions options;
    options.audience = "only_me";
    options.caption = "Actual Core Story management";
    for (int index = 0; index < 3; ++index) {
        const auto published = alice.publish_story(options, photo);
        require(published.ok && published.story.owner_user_id == "u_alice" && published.story.id.size() == 38,
            "Actual Core publication did not return the authenticated owner's Story");
        ids.push_back(published.story.id);
    }
    const std::vector<std::string> selected{ids[0], ids[1]};
    if (mode == "happy") {
        require(alice.manage_stories({}, Operation::Delete).error_code == "invalid_input_payload",
            "Empty Core selection was accepted");
        require(alice.manage_stories({ids[0], ids[0]}, Operation::Delete).error_code == "invalid_input_payload",
            "Duplicate Core selection was accepted");
        require(alice.manage_stories(std::vector<std::string>(101, ids[0]), Operation::Delete).error_code
                == "invalid_input_payload",
            "Oversized Core selection was accepted");
        require(alice.manage_stories(selected, static_cast<Operation>(999)).error_code == "invalid_input_payload",
            "Unknown typed Core operation fell back to another mutation");
        require(alice.manage_stories(selected, Operation::RemoveFromProfile).ok,
            "Actual batch profile removal failed");
        const auto archived = alice.list_stories("u_alice", "profile");
        require(archived.ok && archived.stories.size() == 1 && archived.stories[0].id == ids[2],
            "Batch archive changed an unselected Story or retained selected profile rows");
        require(alice.manage_stories(selected, Operation::AddToProfile).ok,
            "Actual batch profile restoration failed");
        const auto restored = alice.list_stories("u_alice", "profile");
        require(restored.ok && restored.stories.size() == 3, "Actual profile restoration lost selected rows");
        ControlPlaneClient bob;
        require(bob.connect(host, port) && bob.login("bob", "bob_pw", "story-management-foreign-sdk").ok,
            "Actual foreign-account SDK login failed");
        const auto forbidden = bob.manage_stories(selected, Operation::Delete);
        require(!forbidden.ok && forbidden.error_code == "unknown_message",
            "SDK batch crossed authenticated Story ownership");
        require(alice.manage_stories(selected, Operation::Delete).ok, "Actual batch deletion failed");
        const auto old_single = alice.manage_story(ids[2], "remove_from_profile");
        require(old_single.ok && !old_single.removed && !old_single.story.on_profile,
            "Existing single management response lost compatibility");
        require(alice.manage_story(ids[2], "add_to_profile").ok, "Existing single restoration failed");
    } else {
        const auto first = alice.manage_stories(selected, Operation::Delete);
        const auto expected_error = mode == "drop" ? "transport_error" : mode == "rollback" ? "unknown" : "bad_response";
        require(!first.ok && first.error_code == expected_error,
            "Uncertain, failed or malformed response was accepted as a complete Story ACK");
        require(alice.manage_stories(selected, Operation::Delete).ok,
            "Actual retry did not recover the same durable Story intent");
    }
    const auto remaining = alice.list_stories("u_alice", "profile");
    require(remaining.ok && remaining.stories.size() == 1 && remaining.stories[0].id == ids[2],
        "Actual acknowledged deletion lost its exact selection");
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 5, "Expected actual owned host/port/photo/scenario");
        const int port = std::stoi(argv[2]);
        require(port > 0 && port < 65536, "Invalid owned service port");
        std::ifstream input(argv[3], std::ios::binary);
        require(input.good(), "Owned raw Story photo fixture missing");
        const std::string photo{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        require(!photo.empty(), "Owned raw Story photo fixture empty");
        verify(argv[1], static_cast<unsigned short>(port), photo, argv[4]);
        std::cout << "[ok] actual Core Story batch " << argv[4] << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
