#include "transport/control_plane_client.h"

#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using telegram_like::client::backend::ChatBackend;
using telegram_like::client::backend::MessageSendOptions;
using telegram_like::client::backend::TextFormatting;
using telegram_like::client::backend::valid_text_send_request_id;
using telegram_like::client::transport::ControlPlaneClient;

constexpr auto peer = "conv_alice_bob";
constexpr auto operation = "owned-sdk-restart-1";
constexpr auto text = "Owned shared text send";

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void local_boundaries(ControlPlaneClient& client) {
    for (const auto& key : {std::string{}, std::string("_bad"), std::string("a/b"),
                            std::string("a\n"), std::string(129, 'a'), std::string("a\xc3\xa9")}) {
        require(!valid_text_send_request_id(key), "Malformed key passed portable validation");
        const auto result = client.send_text_once(peer, text, key);
        require(!result.ok && result.error_code == "invalid_input_payload", "Malformed key was transmitted");
    }
    require(valid_text_send_request_id("A0._-") && valid_text_send_request_id(std::string(128, 'a')),
            "Valid portable key rejected");
    MessageSendOptions invalid;
    invalid.scheduled_at_ms = -1;
    const auto bad_options = client.send_text_once(peer, text, "local-invalid-options", invalid);
    require(!bad_options.ok && bad_options.error_code == "invalid_input_payload", "Invalid options transmitted");
    const auto unsupported = client.ChatBackend::send_text_once(peer, text, "default-provider");
    require(!unsupported.ok && unsupported.error_code == "unsupported_provider", "Default provider sent a message");
}

void normal(ControlPlaneClient& client) {
    const auto first = client.send_text_once(peer, text, "owned-sdk-plain");
    require(first.ok && !first.replayed && first.request_id == "owned-sdk-plain" &&
                first.conversation_id == peer && first.sender_user_id == client.user_id(), "Keyed plain ACK failed");
    const auto replay = client.send_text_once(peer, text, first.request_id);
    require(replay.ok && replay.replayed && replay.message_id == first.message_id, "Plain replay duplicated");
    const auto conflict = client.send_text_once(peer, "Changed intent", first.request_id);
    require(!conflict.ok && conflict.error_code == "invalid_input_payload", "Conflicting intent accepted");
    require(client.edit_message(peer, first.message_id, "Authoritative edited text").ok, "Edit failed");
    const auto edited = client.send_text_once(peer, text, first.request_id);
    require(edited.ok && edited.replayed && edited.message_id == first.message_id &&
                edited.text == "Authoritative edited text", "Authoritative edited replay rejected");
    MessageSendOptions options;
    options.reply_to_message_id = first.message_id;
    options.silent = true;
    TextFormatting formatting;
    formatting.spans.push_back({0, 5, "**"});
    const auto formatted = client.send_text_once(peer, text, "owned-sdk-formatted", options, formatting);
    require(formatted.ok && formatted.silent && formatted.reply_to_message_id == first.message_id &&
                !formatted.formatting.empty(), "Formatted reply/silent intent lost");
    const auto formatted_replay = client.send_text_once(peer, text, "owned-sdk-formatted", options, formatting);
    require(formatted_replay.ok && formatted_replay.replayed && formatted_replay.message_id == formatted.message_id,
            "Formatted replay duplicated");
    options = {};
    options.scheduled_at_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count() + 3600000;
    const auto scheduled = client.send_text_once(peer, text, "owned-sdk-scheduled", options);
    require(scheduled.ok && scheduled.scheduled && scheduled.scheduled_at_ms == options.scheduled_at_ms,
            "Schedule intent lost");
    const auto scheduled_replay = client.send_text_once(peer, text, "owned-sdk-scheduled", options);
    require(scheduled_replay.ok && scheduled_replay.replayed && scheduled_replay.message_id == scheduled.message_id,
            "Scheduled replay duplicated");
    // Keep the real default 5/s, burst-10 service limit active. Refill before
    // checking legacy sends and the terminal deleted-operation response.
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    const auto legacy_first = client.send_message(peer, "Intentional identical legacy text");
    const auto legacy_second = client.send_message(peer, "Intentional identical legacy text");
    require(legacy_first.ok && legacy_second.ok && legacy_first.message_id != legacy_second.message_id &&
                legacy_first.request_id.empty(), "Legacy send behavior changed");
    require(client.delete_message(peer, formatted.message_id).ok, "Delete failed");
    const auto deleted = client.send_text_once(peer, text, "owned-sdk-formatted",
        MessageSendOptions{first.message_id, true, 0}, formatting);
    if (deleted.ok || deleted.error_code != "message_already_deleted") {
        throw std::runtime_error("Deleted operation result: " + deleted.error_code +
                                 (deleted.ok ? " (unexpected success)" : " (rejected)"));
    }
}

void draft_policy(ControlPlaneClient& client, const std::string& mode) {
    MessageSendOptions options;
    options.clear_draft = false;
    const auto result = client.send_text_once(peer, text, "owned-sdk-preserving", options);
    if (mode == "policy-supported") {
        require(result.ok && !result.replayed, "Advertised nonclearing operation failed");
        const auto replay = client.send_text_once(peer, text, "owned-sdk-preserving", options);
        require(replay.ok && replay.replayed && replay.message_id == result.message_id,
                "Nonclearing replay duplicated operation");
        options.clear_draft = true;
        const auto conflict = client.send_text_once(peer, text, "owned-sdk-preserving", options);
        require(!conflict.ok && conflict.error_code == "invalid_input_payload",
                "Changed draft policy reused a committed nonce");
    } else {
        require(!result.ok && result.message_id.empty() && result.request_id.empty()
                    && result.error_code == (mode == "policy-foreign" ? "invalid_session" : "unsupported_provider"),
                "Unconfirmed draft policy was sent or lost its structured refusal");
        if (mode == "policy-recover") {
            const auto retry = client.send_text_once(peer, text, "owned-sdk-preserving", options);
            require(retry.ok && !retry.replayed, "Original false policy did not recover after support returned");
        }
    }
}

class RebindingClient final : public ControlPlaneClient {
public:
    explicit RebindingClient(bool change_user) : change_user_(change_user) {}

    telegram_like::client::backend::AccountFeaturesResult account_features_get() override {
        const auto result = ControlPlaneClient::account_features_get();
        require(result.ok, "Original account features query failed before rebinding");
        const auto previous = session_id();
        const auto rebound = login(change_user_ ? "bob" : "alice", change_user_ ? "bob_pw" : "alice_pw",
                                   "owned-draft-policy-rebind");
        require(rebound.ok && session_id() != previous, "Actual authenticated capability-query rebind failed");
        return result;
    }

private:
    bool change_user_;
};

void changing_identity(const char* host, unsigned short port, bool change_user) {
    RebindingClient client(change_user);
    require(client.connect(host, port) && client.login("alice", "alice_pw", "owned-policy-original").ok,
            "Original authenticated rebind fixture failed");
    MessageSendOptions options;
    options.clear_draft = false;
    const auto result = client.send_text_once(peer, text, "owned-sdk-rebinding", options);
    require(!result.ok && result.error_code == "invalid_session" && result.message_id.empty(),
            "Original false intent crossed an authenticated user or session change");
    client.disconnect();
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc >= 4, "Expected host, port and mode");
        const std::string mode = argv[3];
        if (mode == "policy-change-user" || mode == "policy-change-session") {
            changing_identity(argv[1], static_cast<unsigned short>(std::stoi(argv[2])), mode == "policy-change-user");
            std::cout << "Authenticated capability-query rebind refused before send\n";
            return 0;
        }
        ControlPlaneClient client;
        local_boundaries(client);
        require(!client.send_text_once(peer, text, "unauthenticated").ok, "Unauthenticated send accepted");
        require(client.connect(argv[1], static_cast<unsigned short>(std::stoi(argv[2]))), "Owned SDK connect failed");
        if (mode == "resume") {
            require(argc == 5, "Expected private recovery fixture");
            std::ifstream input(argv[4]);
            std::string session, actor, message;
            require(static_cast<bool>(std::getline(input, session)) && static_cast<bool>(std::getline(input, actor)) &&
                        static_cast<bool>(std::getline(input, message)), "Recovery fixture unavailable");
            require(client.resume_session(session, actor).ok, "Restarted credential resume failed");
            const auto result = client.send_text_once(peer, text, operation);
            require(result.ok && result.replayed && result.message_id == message, "Service restart duplicated operation");
        } else {
            require(client.login("alice", "alice_pw", "owned-text-sdk").ok, "Owned SDK login failed");
            local_boundaries(client);
            if (mode == "normal") {
                normal(client);
            } else if (mode.starts_with("policy-")) {
                draft_policy(client, mode);
            } else if (mode == "first") {
                require(argc == 5, "Expected private recovery fixture");
                const auto result = client.send_text_once(peer, text, operation);
                require(result.ok && !result.replayed, "Initial restart operation failed");
                std::ofstream output(argv[4], std::ios::trunc);
                output << client.session_id() << '\n' << client.user_id() << '\n' << result.message_id << '\n';
                require(output.good(), "Recovery fixture write failed");
            } else {
                require(mode == "bad-ack", "Unknown owned SDK mode");
                const auto result = client.send_text_once(peer, text, "owned-sdk-corrupt-ack");
                require(!result.ok && result.error_code == "bad_response" && result.message_id.empty() &&
                            result.request_id.empty(), "Unbound or malformed ACK accepted");
            }
        }
        client.disconnect();
        std::cout << "Qt-free text operation SDK checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
