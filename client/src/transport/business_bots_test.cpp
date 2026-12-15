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
        require(argc >= 3, "Expected owned port and SDK mode");
        const auto port = std::stoi(argv[1]);
        require(port > 0 && port <= 65535, "Invalid owned service port");
        namespace backend = telegram_like::client::backend;
        telegram_like::client::transport::ControlPlaneClient client;
        require(client.connect("127.0.0.1", static_cast<unsigned short>(port))
            && client.login("alice", "alice_pw", "business-bots-sdk").ok, "Owner login failed");
        const std::string mode = argv[2];
        if (mode == "old") {
            const auto result = client.business_bot_settings();
            require(!result.ok && result.error_code == "unsupported_provider", "Old service was not explicitly unsupported");
        } else if (mode == "get" || mode == "bad-get") {
            const auto result = client.business_bot_settings();
            require(mode == "get" ? result.ok && !result.execution_available
                : !result.ok && result.error_code == "bad_response" && result.configuration.bot_id.empty(),
                "Bot settings control or strict rejection failed");
        } else if (mode == "lookup" || mode == "bad-lookup") {
            const auto result = client.lookup_business_bots("studio");
            require(mode == "lookup" ? result.ok && result.bots.size() == 3
                : !result.ok && result.error_code == "bad_response" && result.bots.empty(),
                "Bot lookup control or strict rejection failed");
        } else {
            require(argc >= 4, "Expected actual registered bot ID");
            backend::BusinessBotsUpdate update;
            update.configuration.bot_id = argv[3];
            if (mode == "invalid-input") {
                update.configuration.permissions = 0;
                const auto result = client.business_bot_settings(update);
                require(!result.ok && result.error_code == "invalid_input_payload", "Invalid requested policy reached service");
            } else if (mode == "update" || mode == "bad-update") {
                update.revision = argc > 4 ? std::stoll(argv[4]) : 1;
                const auto result = client.business_bot_settings(update);
                require(mode == "update" ? result.ok && result.configuration == update.configuration
                    : !result.ok && result.error_code == "bad_response" && result.configuration.bot_id.empty(),
                    "Bot update healthy control or strict rejection failed");
            } else {
                require(mode == "read", "Unknown SDK test mode");
                const auto before = client.business_bot_settings();
                require(before.ok && before.revision == 0 && before.configuration.bot_id.empty()
                    && before.premium && before.can_edit && !before.can_disconnect
                    && before.configuration_available && !before.execution_available, "Actual initial settings differ");
                const auto lookup = client.lookup_business_bots("studio");
                require(lookup.ok && lookup.bots.size() == 3 && lookup.bots[0].id == update.configuration.bot_id
                    && lookup.bots[1].own_result && !lookup.bots[2].own_result, "Actual source lookup order differs");
                const auto empty = client.lookup_business_bots("");
                require(empty.ok && empty.state == backend::BusinessBotLookupState::Empty,
                    "Empty lookup state differs");
                const auto ordinary = client.lookup_business_bots("humanbot");
                require(ordinary.ok && ordinary.bots.empty(), "Ordinary user name became a bot role");
                const auto unsupported = client.lookup_business_bots("legacybot");
                require(unsupported.ok && unsupported.state == backend::BusinessBotLookupState::Unsupported
                    && unsupported.bots.empty(), "Unsupported bot capability differs");
                update.configuration.permissions = backend::business_bot_permissions_mask;
                update.configuration.recipients.all_except = false;
                update.configuration.recipients.include_types = {"contacts", "new_chats"};
                update.configuration.recipients.include_users = {"u_bob"};
                const auto saved = client.business_bot_settings(update);
                require(saved.ok && saved.revision == 1 && saved.current_bot
                    && saved.current_bot->id == update.configuration.bot_id
                    && saved.configuration == update.configuration && !saved.execution_available,
                    "Actual requested settings save differs");
                const auto current = client.business_bot_settings();
                require(current.ok && current.configuration == saved.configuration && current.revision == 1,
                    "Actual settings readback differs");
                const auto conflict = client.business_bot_settings(update);
                require(!conflict.ok && conflict.error_code == "business_bots_conflict", "Stale revision succeeded");
                update.revision = 1;
                const auto no_op = client.business_bot_settings(update);
                require(no_op.ok && no_op.revision == 1, "Identical policy advanced revision");
                update.configuration = {};
                const auto removed = client.business_bot_settings(update);
                require(removed.ok && removed.revision == 2 && !removed.current_bot
                    && !removed.can_disconnect && removed.configuration.bot_id.empty(), "Actual disconnect differs");
            }
        }
        client.disconnect();
        std::cout << "[ok] actual Qt-free Business Bots SDK " << mode << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
