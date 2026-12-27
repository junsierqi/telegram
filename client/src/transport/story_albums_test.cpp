#include "transport/control_plane_client.h"
#include "backend/story_album_link.h"

#include <algorithm>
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

std::string boundary_owner_name() {
    std::string name;
    for (int i = 0; i != 64; ++i) {
        name += "\xF0\x9F\x9A\x80";
    }
    name += ' ';
    for (int i = 0; i != 64; ++i) {
        name += "\xF0\x9F\x8C\x9F";
    }
    return name;
}

void verify_album_links(ControlPlaneClient& alice, const std::string& photo,
    const std::string& host, unsigned short port, const std::string& mode) {
    backend::StoryOptions options;
    options.audience = "public";
    const auto visible = alice.publish_story(options, photo);
    options.audience = "only_me";
    const auto hidden = alice.publish_story(options, photo);
    require(visible.ok && hidden.ok, "Actual link Story publication failed");
    backend::StoryAlbumMutation mutation;
    mutation.title = "Shared album";
    mutation.story_ids = {hidden.story.id, visible.story.id};
    const auto created = alice.story_albums("u_alice", mutation);
    require(created.ok && created.albums.size() == 1, "Actual link album creation failed");
    const auto& id = created.albums.front().id;
    const auto link = alice.story_album_link("u_alice", id);
    if (mode == "links-malformed") {
        require(!link.ok && link.error_code == "bad_response" && link.url.empty()
            && link.album.stories.empty(), "Malformed link response retained success or partial data");
        return;
    }
    require(link.ok && link.owner_user_id == "u_alice" && link.owner_name == boundary_owner_name()
        && link.url == "telegram-like://user/alice/a/" + id && link.album.id == id
        && link.album.stories.size() == 2 && link.album.stories[0].id == hidden.story.id,
        "Actual typed owner album link or supplied member order failed");
    ControlPlaneClient bob;
    require(bob.connect(host, port) && bob.login("bob", "bob_pw", "album-link-recipient").ok,
        "Actual album link recipient login failed");
    const auto resolved = bob.resolve_story_album_link(link.url);
    if (mode == "links-resolve-malformed") {
        require(!resolved.ok && resolved.error_code == "bad_response" && resolved.url.empty()
            && resolved.album.stories.empty(), "Malformed resolve response retained success or partial data");
        return;
    }
    require(resolved.ok && resolved.owner_user_id == "u_alice" && resolved.owner_name == boundary_owner_name()
        && resolved.album.id == id
        && resolved.album.stories.size() == 1 && resolved.album.stories.front().id == visible.story.id
        && resolved.album.stories.front().audience.empty(), "Typed receiver exposed a private album member");
    const auto media = bob.story_media(visible.story.id, false);
    require(media.ok && media.contents == photo, "Actual linked album photo bytes changed");
    mutation.revision = created.revision;
    mutation.title = "Empty shared album";
    mutation.story_ids.clear();
    const auto with_empty = alice.story_albums("u_alice", mutation);
    require(with_empty.ok && with_empty.albums.size() == 2, "Actual own empty link album setup failed");
    const auto empty = alice.story_album_link("u_alice", with_empty.albums.back().id);
    require(empty.ok && empty.album.stories.empty()
        && bob.resolve_story_album_link(empty.url).error_code == "unknown_message",
        "Typed empty album visibility crossed owner boundary");
    require(!bob.resolve_story_album_link(link.url + "?view=1").ok,
        "Noncanonical album URL bypassed exact resolver");
    require(alice.save_draft("conv_alice_bob", "Independent composer draft").ok,
        "Actual independent share draft setup failed");
    backend::MessageSendOptions send;
    send.clear_draft = false;
    const auto text = link.url + "\nShared album comment";
    const auto sent = alice.send_text_once("conv_alice_bob", text, "owned-sdk-album-link", send);
    const auto replayed = alice.send_text_once("conv_alice_bob", text, "owned-sdk-album-link", send);
    require(sent.ok && replayed.ok && !sent.message_id.empty() && sent.message_id == replayed.message_id,
        "Actual typed album link text delivery was not idempotent");
    const auto drafts = alice.list_drafts();
    require(drafts.ok && std::any_of(drafts.drafts.begin(), drafts.drafts.end(), [](const auto& draft) {
        return draft.conversation_id == "conv_alice_bob" && draft.text == "Independent composer draft";
    }), "Link text send cleared independent composer draft");
    for (const auto* username : {"1_legacy.a-b", "_legacy.a-b"}) {
        ControlPlaneClient legacy;
        require(legacy.connect(host, port)
            && legacy.login(username, std::string(username) + "_pw",
                "legacy-album-link-sdk-" + std::string(username)).ok,
            "Actual established public-name account login failed");
        backend::StoryOptions legacy_options;
        legacy_options.audience = "public";
        const auto story = legacy.publish_story(legacy_options, photo);
        require(story.ok, "Actual legacy-name Story publication failed");
        backend::StoryAlbumMutation legacy_album;
        legacy_album.title = "Legacy public album";
        legacy_album.story_ids = {story.story.id};
        const auto created = legacy.story_albums(legacy.user_id(), legacy_album);
        require(created.ok && created.albums.size() == 1, "Actual legacy-name album creation failed");
        const auto link = legacy.story_album_link(legacy.user_id(), created.albums.front().id);
        require(link.ok && link.url == "telegram-like://user/" + std::string(username)
            + "/a/" + created.albums.front().id, "Typed link excluded an established public username");
        const auto opened = bob.resolve_story_album_link(link.url);
        require(opened.ok && opened.owner_user_id == legacy.user_id()
            && opened.album.stories.size() == 1 && opened.album.stories.front().id == story.story.id,
            "Typed legacy public-name album resolution lost owner or members");
    }
    std::cout << "[ok] actual Qt-free album link/resolve/filtered media/idempotent text/retained draft\n";
}
void verify_share_preflight(ControlPlaneClient& alice, const std::string& photo,
    const std::string& denied_user, const std::string& host, unsigned short port, const std::string& mode) {
    const auto albums = alice.story_albums("u_alice");
    if (mode == "share-capability-malformed") {
        require(!albums.ok && albums.error_code == "bad_response", "Malformed Share capability was accepted");
        return;
    }
    if (mode == "share-capability-compatible") {
        require(albums.ok && !albums.can_share, "Missing legacy capability enabled real sharing");
        return;
    }
    require(albums.ok && albums.can_share, "Actual public-owner Share capability missing");
    ControlPlaneClient bob;
    require(bob.connect(host, port) && bob.login("bob", "bob_pw", "share-preflight-bob").ok,
        "Actual share policy recipient could not sign in");
    const auto foreign = bob.story_albums("u_alice");
    require(foreign.ok && foreign.can_share && !foreign.can_edit && !foreign.can_reorder,
        "Sharing was incorrectly tied to foreign management rights");
    backend::StoryOptions options;
    options.audience = "public";
    const auto story = alice.publish_story(options, photo);
    require(story.ok, "Actual preflight source publication failed");
    backend::StoryAlbumMutation mutation;
    mutation.title = "Shared policy source";
    mutation.story_ids = {story.story.id};
    const auto created = alice.story_albums("u_alice", mutation);
    require(created.ok && created.albums.size() == 1, "Actual preflight album creation failed");
    const auto link = alice.story_album_link("u_alice", created.albums.front().id);
    require(link.ok && backend::story_album_id_from_public_link(link.url) == created.albums.front().id
        && backend::story_album_id_from_public_link(link.url + "?extra=1").empty(),
        "Shared canonical URL utility changed the real domain binding");
    const auto text = link.url + "\n\xF0\x9F\x9A\x80 Bold\nQuote";
    const auto prefix = static_cast<int>(link.url.size()) + 1;
    backend::TextFormatting formatting;
    formatting.spans.push_back({prefix + 3, 4, "**"});
    formatting.blocks.push_back({prefix + 8, 5, ">", 3});
    backend::MessageSendOptions send;
    send.clear_draft = false;
    const std::vector<backend::TextSendTarget> targets{
        {"conv_alice_bob", {}}, {{}, "u_alice"}, {{}, denied_user},
    };
    const auto checks = alice.preflight_text_send(targets, text, send, formatting);
    if (mode == "share-preflight-malformed") {
        require(!checks.ok && checks.error_code == "bad_response" && checks.checks.empty(),
            "Malformed preflight returned success or partial target data");
        return;
    }
    require(checks.ok && checks.checks.size() == targets.size(), "Actual typed preflight failed");
    for (std::size_t index = 0; index < targets.size(); ++index) {
        require(checks.checks[index].target == targets[index], "Preflight changed original recipient binding");
    }
    require(checks.checks[0].allowed && checks.checks[1].allowed && !checks.checks[2].allowed
        && checks.checks[2].error_code == "messages_restricted", "Real private-message policy was bypassed");
    require(alice.preflight_text_send({targets[0], targets[0]}, text, send).error_code == "invalid_input_payload"
        && alice.preflight_text_send({}, text, send).error_code == "invalid_input_payload",
        "Malformed local target list was sent or accepted");
    std::cout << "[ok] actual typed Share capability/foreign rights/targets/private policy/UTF16 preflight\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 4 || argc == 5 || argc == 6, "Expected owned host/port/photo and optional mode/target");
        const std::string mode = argc >= 5 ? argv[4] : "full";
        const bool sharing = mode.starts_with("share-");
        require(sharing ? argc == 6 : argc <= 5, "Owned share mode requires a real target identifier");
        require(mode == "full" || mode == "metadata-compatible" || mode == "metadata-malformed"
            || mode == "links" || mode == "links-malformed" || mode == "links-resolve-malformed"
            || mode == "share-preflight" || mode == "share-preflight-malformed"
            || mode == "share-capability-malformed" || mode == "share-capability-compatible",
            "Unknown owned metadata fixture mode");
        const int port = std::stoi(argv[2]);
        require(port > 0 && port < 65536, "Invalid owned service port");
        std::ifstream input(argv[3], std::ios::binary);
        const std::string photo{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        require(!photo.empty(), "Owned album photo missing");
        ControlPlaneClient alice;
        require(alice.connect(argv[1], static_cast<unsigned short>(port))
            && alice.login("alice", "alice_pw", "story-albums-sdk").ok, "Actual Core album login failed");
        if (sharing) {
            verify_share_preflight(alice, photo, argv[5], argv[1], static_cast<unsigned short>(port), mode);
            return 0;
        }
        if (mode.starts_with("links")) {
            verify_album_links(alice, photo, argv[1], static_cast<unsigned short>(port), mode);
            return 0;
        }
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
