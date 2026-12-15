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
}

int main(int argc, char** argv) {
    try {
        require(argc >= 3, "Expected owned port and mode");
        namespace backend = telegram_like::client::backend;
        telegram_like::client::transport::ControlPlaneClient client;
        const auto port = std::stoi(argv[1]);
        require(port > 0 && port < 65536 && client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login("alice", "alice_pw", "business-bot-chats-sdk").ok, "Actual owner login failed");
        const std::string mode = argv[2];
        const auto before = client.business_bot_chat(mode == "invalid" ? "" : "conv_alice_bob");
        if (mode == "old" || mode == "invalid" || mode == "bad") {
            const std::string error = mode == "old" ? "unsupported_provider"
                : mode == "invalid" ? "invalid_input_payload" : "bad_response";
            require(!before.ok && before.error_code == error && before.user_id.empty()
                && before.bot_id.empty() && !before.current_bot && !before.eligible,
                "Explicit failure retained partial or unexpected data");
        } else {
            require(before.ok && !before.execution_available && before.user_id == "u_alice"
                && before.peer_user_id == "u_bob", "Actual owner chat read failed");
            if (mode == "bad-update") {
                backend::BusinessBotChatUpdate update{before.configuration_revision, before.pause_revision,
                    backend::BusinessBotChatAction::Pause};
                const auto result = client.business_bot_chat("conv_alice_bob", update);
                require(!result.ok && result.error_code == "bad_response" && result.user_id.empty()
                    && result.bot_id.empty() && !result.current_bot && !result.eligible,
                    "Malformed committed update retained partial data or succeeded");
            } else if (mode == "flow") {
                require(before.eligible && before.can_pause && !before.paused, "Expected connected fixture");
                backend::BusinessBotChatUpdate update{before.configuration_revision, before.pause_revision,
                    backend::BusinessBotChatAction::Pause};
                const auto paused = client.business_bot_chat("conv_alice_bob", update);
                require(paused.ok && paused.paused && paused.pause_revision == before.pause_revision + 1,
                    "Actual pause failed");
                const auto stale = client.business_bot_chat("conv_alice_bob", update);
                require(!stale.ok && stale.error_code == "business_bots_conflict", "Stale pause succeeded");
                update.pause_revision = paused.pause_revision;
                const auto no_op = client.business_bot_chat("conv_alice_bob", update);
                require(no_op.ok && no_op.pause_revision == paused.pause_revision, "Pause no-op changed revision");
                update.action = backend::BusinessBotChatAction::Resume;
                const auto resumed = client.business_bot_chat("conv_alice_bob", update);
                require(resumed.ok && !resumed.paused && resumed.pause_revision == paused.pause_revision + 1,
                    "Actual resume failed");
                update.pause_revision = resumed.pause_revision;
                update.action = backend::BusinessBotChatAction::Remove;
                const auto removed = client.business_bot_chat("conv_alice_bob", update);
                require(removed.ok && !removed.eligible && !removed.can_remove && !removed.paused
                    && removed.configuration_revision == before.configuration_revision + 1,
                    "Canonical removal failed");
                const auto settings = client.business_bot_settings();
                require(settings.ok && settings.configuration.recipients.exclude_users == std::vector<std::string>{"u_bob"},
                    "Remove did not update the actual canonical recipients");
            } else {
                require(mode == "get", "Unknown SDK mode");
            }
        }
        client.disconnect();
        std::cout << "business bot chats SDK ok " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
