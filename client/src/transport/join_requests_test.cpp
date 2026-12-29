#include "transport/control_plane_client.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 7, "Expected owned port, mode, peer, requester, timestamp and name");
        const auto port = std::stoi(argv[1]);
        require(port > 0 && port <= 65535, "Invalid owned port");
        const std::string mode = argv[2];
        const std::string conversation = argv[3];
        const std::string user = argv[4];
        const auto requested = std::stoll(argv[5]);
        const std::string name = argv[6];
        telegram_like::client::transport::ControlPlaneClient client;
        require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login("alice", "alice_pw", "join-requests-sdk").ok, "Owned manager login failed");
        if (mode.starts_with("read")) {
            const auto result = client.conversation_join_requests(conversation);
            if (mode == "read-invalid") {
                require(!result.ok && result.requests.empty() && result.error_code == "bad_response",
                    "Malformed request list exposed success or partial applicants");
            } else if (mode == "read-error") {
                require(!result.ok && result.requests.empty() && !result.error_code.empty()
                    && result.error_code != "bad_response", "Authoritative list error changed");
            } else {
                require(mode == "read" && result.ok && result.requests.size() == 2,
                    "Actual request directory cardinality changed");
                const auto& first = result.requests.front();
                require(first.user_id == user && first.requested_at_ms == requested
                    && first.display_name == name && first.invite_id.size() == 64,
                    "Actual typed requester identity, date, name or invitation changed");
            }
        } else {
            const bool approved = mode != "dismiss";
            const auto result = client.resolve_conversation_join_request(conversation, user, approved);
            if (mode == "resolve-invalid") {
                require(!result.ok && result.error_code == "bad_response", "Malformed decision echo exposed success");
            } else if (mode == "resolve-error") {
                require(!result.ok && !result.error_code.empty() && result.error_code != "bad_response",
                    "Authoritative decision error changed");
            } else if (mode == "resolve-missing") {
                require(!result.ok && result.error_code == "join_request_not_found", "Missing request error changed");
            } else {
                require((mode == "approve" || mode == "dismiss") && result.ok, "Actual decision failed");
                const auto refreshed = client.conversation_join_requests(conversation);
                require(refreshed.ok && std::none_of(refreshed.requests.begin(), refreshed.requests.end(),
                    [&user](const auto& row) { return row.user_id == user; }),
                    "Resolved applicant remained in the authoritative directory");
            }
        }
        client.disconnect();
        std::cout << "[ok] portable join requests " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Join requests SDK validation failed: " << error.what() << '\n';
        return 1;
    }
}
