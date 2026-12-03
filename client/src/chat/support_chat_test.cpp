#include "transport/control_plane_client.h"
#include "shared/protocol/errors.h"
#include "shared/protocol/message_types.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
} // namespace

int main(int argc, char** argv) {
    namespace protocol = telegram_like::shared::protocol;
    static_assert(static_cast<int>(protocol::MessageType::kMessageDeleteBatchResponse) == 56);
    static_assert(static_cast<int>(protocol::MessageType::kSupportChatRequest) == 57);
    try {
        require(argc == 5, "Expected host, port, scenario and operator ID");
        require(protocol::to_string(protocol::MessageType::kSupportChatRequest) == "support_chat_request" &&
                    protocol::error_code_from_wire("support_unavailable") == protocol::ErrorCode::kSupportUnavailable &&
                    protocol::to_wire(protocol::ErrorCode::kSupportUnavailable) == "support_unavailable",
                "Support protocol mapping changed");
        telegram_like::client::transport::ControlPlaneClient client;
        require(client.connect(argv[1], static_cast<unsigned short>(std::stoi(argv[2]))),
                "Support SDK connection failed");
        const auto login = client.login("alice", "alice_pw", "support-sdk-owned");
        require(login.ok, "Support SDK sign-in failed");
        const auto opened = client.open_support_conversation();
        if (std::string(argv[3]) == "unavailable") {
            require(!opened.ok && opened.error_code == "support_unavailable", "SDK lost typed support unavailability");
        } else {
            const auto& conversation = opened.conversation;
            require(opened.ok && !conversation.conversation_id.empty() && conversation.peer_kind == "user" &&
                        conversation.participant_user_ids.size() == 2 &&
                        std::find(conversation.participant_user_ids.begin(), conversation.participant_user_ids.end(),
                                  login.user_id) != conversation.participant_user_ids.end() &&
                        std::find(conversation.participant_user_ids.begin(), conversation.participant_user_ids.end(),
                                  argv[4]) != conversation.participant_user_ids.end(),
                    "SDK did not receive the authoritative support conversation");
            const auto sent = client.send_message(conversation.conversation_id, "Owned C++ support question");
            require(sent.ok, "Actual SDK support send failed");
            const auto repeated = client.open_support_conversation();
            require(repeated.ok && repeated.conversation.conversation_id == conversation.conversation_id,
                    "SDK repeated support open created another conversation");
            const auto sync = client.conversation_sync();
            require(sync.ok, "SDK support sync failed");
            const auto found =
                std::find_if(sync.conversations.begin(), sync.conversations.end(),
                             [&](const auto& item) { return item.conversation_id == conversation.conversation_id; });
            require(found != sync.conversations.end() &&
                        std::any_of(found->messages.begin(), found->messages.end(),
                                    [&](const auto& message) { return message.message_id == sent.message_id; }),
                    "SDK support message was absent from real sync");
        }
        require(client.profile_get().ok && client.is_connected(), "Support RPC damaged the authenticated connection");
        client.disconnect();
        std::cout << "[ok] Qt-free SDK support conversation contract\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Support SDK failed: " << error.what() << '\n';
        return 1;
    }
}
