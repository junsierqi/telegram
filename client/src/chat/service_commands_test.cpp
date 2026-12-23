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
        require(argc == 4, "Expected host, port and normal/fault scenario");
        telegram_like::client::transport::ControlPlaneClient client;
        require(client.connect(argv[1], static_cast<unsigned short>(std::stoi(argv[2]))),
                "Service command connection failed");
        require(client.login("alice", "alice_pw", "service-command-sdk").ok,
                "Service command sign-in failed");
        if (std::string(argv[3]) == "fault") {
            const auto failed = client.service_command("service_telegram", "/start");
            require(!failed.ok && failed.error_code == "unknown",
                    "SDK lost the structured persistence failure");
        }
        const auto empty = client.service_command("service_telegram", "   ");
        require(!empty.ok && empty.error_code == "empty_message", "SDK accepted an empty command");
        const auto denied = client.service_command("service_foreign", "/help");
        require(!denied.ok && denied.error_code == "conversation_access_denied",
                "SDK command bypassed membership");
        for (const auto* command : {"/start", "/help", "/security", "/unknown"}) {
            const auto reply = client.service_command("service_telegram", command);
            require(reply.ok && reply.sender_user_id == "telegram" && !reply.message_id.empty() &&
                        !reply.reply_to_message_id.empty() && !reply.text.empty() && reply.created_at_ms > 0,
                    "SDK lost the typed service reply");
            const auto sync = client.conversation_sync();
            require(sync.ok, "Service command sync failed");
            const auto conversation = std::find_if(
                sync.conversations.begin(), sync.conversations.end(),
                [](const auto& item) { return item.conversation_id == "service_telegram"; });
            require(conversation != sync.conversations.end(), "SDK sync lost the service conversation");
            const auto user_message = std::find_if(
                conversation->messages.begin(), conversation->messages.end(),
                [&](const auto& item) { return item.message_id == reply.reply_to_message_id; });
            const auto service_message = std::find_if(
                conversation->messages.begin(), conversation->messages.end(),
                [&](const auto& item) { return item.message_id == reply.message_id; });
            require(user_message != conversation->messages.end() && user_message->text == command &&
                        service_message != conversation->messages.end() &&
                        service_message->sender_user_id == "telegram" && service_message->text == reply.text &&
                        service_message->reply_to_message_id == user_message->message_id,
                    "SDK sync lost the linked command/reply pair");
        }
        require(client.profile_get().ok && client.is_connected(), "Command failure damaged the session");
        client.disconnect();
        std::cout << "[ok] Qt-free SDK service command contract\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Service command SDK failed: " << error.what() << '\n';
        return 1;
    }
}
