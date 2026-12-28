#include "transport/control_plane_client.h"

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
        require(argc == 4, "Expected owned port, mode and conversation ID");
        const int port = std::stoi(argv[1]);
        require(port > 0 && port <= 65535, "Invalid owned port");
        telegram_like::client::transport::ControlPlaneClient client;
        require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login("alice", "alice_pw", "primary-invite-sdk").ok, "Owner login failed");
        const std::string mode = argv[2], conversation = argv[3];
        if (mode.starts_with("source-")) {
            const auto issued = client.ensure_primary_conversation_invite(conversation);
            require(issued.ok, "Owned source setup failed");
            const auto source = client.conversation_invite_source(conversation, issued.invite.invite_id, issued.token);
            if (mode == "source-read") {
                require(source.ok && source.conversation_id == conversation && source.token == issued.token
                    && source.invite.invite_id == issued.invite.invite_id && source.permanent
                    && !source.invite.approval_required && source.invite.expires_at_ms == 0
                    && source.url == "telegram-like://join/" + issued.token, "Actual primary source differs");
                const auto ordinary = client.create_conversation_invite(conversation, true, 0);
                require(ordinary.ok, "Owned ordinary setup failed");
                const auto supplied = client.conversation_invite_source(conversation, ordinary.invite.invite_id, ordinary.token);
                require(supplied.ok && !supplied.permanent && supplied.invite.approval_required
                    && supplied.url == "telegram-like://join/" + ordinary.token, "Actual ordinary source differs");
                require(client.revoke_conversation_invite(conversation, ordinary.invite.invite_id).ok,
                    "Owned source revocation failed");
                const auto revoked = client.conversation_invite_source(conversation, ordinary.invite.invite_id, ordinary.token);
                require(!revoked.ok && revoked.url.empty(), "Revoked source remained available");
                const auto invalid = client.conversation_invite_source(conversation, issued.invite.invite_id, issued.token + "?x");
                require(!invalid.ok && invalid.error_code == "invalid_input_payload", "Unsafe supplied code accepted");
            } else {
                require((mode == "source-invalid" || mode == "source-old") && !source.ok
                    && source.url.empty() && source.token.empty() && source.conversation_id.empty()
                    && source.invite.invite_id.empty(), "Invalid source exposed partial invitation");
                require(mode == "source-old" || source.error_code == "bad_response", "Malformed source not rejected strictly");
            }
            client.disconnect();
            std::cout << "[ok ] portable supplied invitation " << mode << "\n";
            return 0;
        }
        const auto first = client.ensure_primary_conversation_invite(conversation);
        if (mode == "invalid" || mode == "old") {
            require(!first.ok && first.token.empty() && first.invite.invite_id.empty(),
                "Invalid or unsupported primary response exposed an invitation");
            if (mode == "invalid") {
                require(first.error_code == "bad_response", "Malformed primary response was not rejected strictly");
            }
        } else {
            require(mode == "read" && first.ok && !first.token.empty()
                && !first.invite.approval_required && !first.invite.expires_at_ms,
                "Authoritative primary invitation failed");
            const auto repeated = client.ensure_primary_conversation_invite(conversation);
            require(repeated.ok && repeated.token == first.token
                && repeated.invite.invite_id == first.invite.invite_id, "Primary identity was not stable");
            const auto ordinary = client.create_conversation_invite(conversation, false, 0);
            require(ordinary.ok && ordinary.token != first.token
                && ordinary.invite.invite_id != first.invite.invite_id, "Ordinary invitation became a primary alias");
            require(client.revoke_conversation_invite(conversation, first.invite.invite_id).ok,
                "Primary revocation failed");
            const auto fresh = client.ensure_primary_conversation_invite(conversation);
            require(fresh.ok && fresh.token != first.token && fresh.invite.invite_id != first.invite.invite_id,
                "Revoked primary was returned again");
            const auto links = client.conversation_invites(conversation);
            require(links.ok && links.links.size() == 2, "Primary and ordinary invitation list differs");
        }
        client.disconnect();
        std::cout << "[ok ] portable primary invitation " << mode << "\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Primary invitation SDK validation failed: " << error.what() << '\n';
        return 1;
    }
}
