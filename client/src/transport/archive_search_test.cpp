#include "backend/chat_backend.h"
#include "transport/control_plane_client.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace {
using telegram_like::client::backend::ChatBackend;
using telegram_like::client::backend::MessageSearchResult;
using telegram_like::client::transport::ControlPlaneClient;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void verify_pages(const std::string& host, unsigned short port, bool unconfirmed_scope) {
    using LegacySignature = MessageSearchResult (ChatBackend::*)(const std::string&, const std::string&, int, int);
    static_assert(std::is_same_v<decltype(&ChatBackend::search_messages), LegacySignature>);
    ControlPlaneClient alice, bob;
    require(alice.connect(host, port) && alice.login("alice", "alice_pw", "archive-scope-cpp-alice").ok,
            "Actual Alice SDK login failed");
    require(bob.connect(host, port) && bob.login("bob", "bob_pw", "archive-scope-cpp-bob").ok,
            "Actual Bob SDK login failed");
    ChatBackend& api = alice;
    const auto legacy = api.search_messages("archive-scope", {}, 1, 0);
    require(legacy.ok && legacy.results.size() == 1 && legacy.results.front().message_id == "unarchived_0" &&
                legacy.has_more,
            "Existing unfiltered search API changed");
    const auto first = api.search_archived_messages("archive-scope", 1, 0);
    if (unconfirmed_scope) {
        require(!first.ok && first.error_code == "archive_search_unavailable" && first.results.empty() &&
                    first.next_offset == 0 && !first.has_more,
                "An unconfirmed server scope was treated as an accepted archive page");
        alice.disconnect();
        bob.disconnect();
        return;
    }
    require(first.ok && first.results.size() == 1 && first.results.front().message_id == "archive_first" &&
                first.next_offset == 1 && first.has_more,
            "Archive filter ran after slicing or exposed hidden/private data");
    const auto second = api.search_archived_messages("archive-scope", 1, first.next_offset);
    require(second.ok && second.results.size() == 1 && second.results.front().message_id == "archive_second" &&
                second.next_offset == 2 && !second.has_more,
            "Archive second page/history/deletion bounds failed");
    const auto end = api.search_archived_messages("archive-scope", 1, 50);
    require(end.ok && end.results.empty() && end.next_offset == 50 && !end.has_more,
            "Archive end page changed existing offset semantics");
    const auto unicode = api.search_archived_messages("\xe4\xb8\xad\xe6\x96\x87", 10, 0);
    require(unicode.ok && unicode.results.size() == 1 && unicode.results.front().message_id == "archive_second",
            "Actual UTF-8 archive search failed");
    const auto other = bob.search_archived_messages("archive-scope", 10, 0);
    require(other.ok && other.results.size() == 4 && other.results.front().message_id == "unarchived_0",
            "Archive scope leaked between actors");
    require(bob.set_conversation_archived("archive_scope_visible", true).ok, "Bob could not change his own archive");
    const auto bob_visible = bob.search_archived_messages("archive-scope", 50, 0);
    require(bob_visible.ok && bob_visible.results.size() == 7,
            "Alice's hidden history or archive flags contaminated Bob's view");
    require(api.search_archived_messages("archive-scope", 10, 0).results.size() == 2,
            "Bob's archive mutation changed Alice's filter");
    require(bob.set_conversation_archived("archive_scope_visible", false).ok, "Bob's archive could not be restored");
    require(alice.set_conversation_archived("archive_scope_visible", false).ok, "Alice could not unarchive the peer");
    const auto removed = api.search_archived_messages("archive-scope", 10, 0);
    require(removed.ok && removed.results.empty(), "Unarchive did not invalidate the next filtered query");
    require(alice.set_conversation_archived("archive_scope_visible", true).ok, "Alice's archive could not be restored");
    const auto empty = api.search_archived_messages(" ", 10, 0);
    require(!empty.ok && empty.error_code == "empty_message", "Empty archive query changed the service error");
    alice.disconnect();
    bob.disconnect();
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 3 || (argc == 4 && std::string(argv[3]) == "unconfirmed"), "Expected owned host and port");
        const auto port = std::stoi(argv[2]);
        require(port > 0 && port <= 65535, "Owned service port is invalid");
        verify_pages(argv[1], static_cast<unsigned short>(port), argc == 4);
        std::cout << "[ok] real Qt-free archived search pages and legacy API\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Archived search test failed: " << error.what() << '\n';
        return 1;
    }
}
