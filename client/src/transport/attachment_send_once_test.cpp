#include "transport/control_plane_client.h"
#include "transport/json_value.h"

#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
using telegram_like::client::transport::ControlPlaneClient;
using telegram_like::client::transport::JsonObject;
using telegram_like::client::transport::JsonValue;
using telegram_like::client::transport::read_nonnegative_integer;

constexpr auto peer = "conv_alice_bob";
const std::string body("Owned media\0bytes", 17);
constexpr auto caption = "Owned reliable media";
constexpr auto key = "owned-sdk-media-once";

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void local_boundaries(ControlPlaneClient& client) {
    for (const auto& invalid : {std::string(), std::string("/bad"), std::string(129, 'a')}) {
        require(!backend::valid_send_request_id(invalid), "Invalid operation key accepted");
        require(client.send_attachment_once(peer, caption, "owned.bin", "application/octet-stream",
            body, invalid).error_code == "invalid_input_payload", "Invalid key reached transport");
    }
    backend::MessageSendOptions options;
    options.media_clear_draft = true;
    require(client.send_attachment_once(peer, caption, "owned.bin", "application/octet-stream", body, key,
        options).error_code == "invalid_input_payload", "Reliable clearing silently accepted");
    require(client.backend::ChatBackend::send_attachment_once(peer, caption, "owned.bin",
        "application/octet-stream", body, key).error_code == "unsupported_provider",
        "Default provider downgraded a reliable send");
    for (const auto number : {-1.0, 0.5, 9007199254740992.0,
                              std::numeric_limits<double>::infinity(),
                              std::numeric_limits<double>::quiet_NaN()}) {
        require(!read_nonnegative_integer(JsonObject{{"value", JsonValue{number}}}, "value"),
            "Invalid JSON integer accepted");
    }
    require(read_nonnegative_integer(JsonObject{{"value", JsonValue{9007199254740991.0}}}, "value")
        == 9007199254740991LL, "Exact JSON integer boundary rejected");
    require(!read_nonnegative_integer(JsonObject{{"value", JsonValue{true}}}, "value"),
        "Boolean accepted as JSON integer");
    require(!read_nonnegative_integer(JsonObject{{"value", JsonValue{2147483648.0}}}, "value", 2147483647),
        "Domain integer bound ignored");
}

class RebindingClient final : public ControlPlaneClient {
public:
    explicit RebindingClient(bool change_user) : change_user_(change_user) {}

    backend::AccountFeaturesResult account_features_get() override {
        const auto result = ControlPlaneClient::account_features_get();
        require(result.ok, "Capability baseline failed");
        const auto previous = session_id();
        require(login(change_user_ ? "bob" : "alice", change_user_ ? "bob_pw" : "alice_pw",
            "owned-once-rebound").ok && session_id() != previous, "Actual account rebind failed");
        return result;
    }

private:
    bool change_user_;
};

void normal(ControlPlaneClient& client) {
    backend::MessageSendOptions options;
    options.media_clear_draft = false;
    options.silent = true;
    backend::TextFormatting formatting;
    formatting.spans.push_back({0, 5, "**"});
    require(client.save_formatted_draft({peer, "Independent draft retained"}).ok, "Draft setup failed");
    const auto send = [&] {
        return client.send_attachment_once(peer, caption, "owned.bin", "application/octet-stream",
            body, key, options, formatting, {}, 4);
    };
    const auto first = send();
    require(first.ok && !first.replayed && first.request_id == key && first.conversation_id == peer
        && first.sender_user_id == client.user_id() && first.silent && !first.formatting.empty(),
        "Reliable first acknowledgement failed");
    const auto replay = send();
    require(replay.ok && replay.replayed && replay.message_id == first.message_id
        && replay.attachment_id == first.attachment_id, "Reliable retry duplicated media");
    require(client.fetch_attachment(first.attachment_id).content == body, "Actual bytes changed");
    require(client.send_attachment_once(peer, "Changed caption", "owned.bin", "application/octet-stream",
        body, key, options, formatting).error_code == "invalid_input_payload", "Conflicting intent accepted");
    require(client.edit_message(peer, first.message_id, "Current edited caption").ok, "Media edit failed");
    const auto edited = send();
    require(edited.ok && edited.replayed && edited.text == "Current edited caption"
        && edited.message_id == first.message_id, "Canonical edited replay rejected");
    require(client.delete_message(peer, first.message_id).ok, "Media deletion failed");
    require(send().error_code == "message_already_deleted", "Deleted media resurrected");
}

void send_case(ControlPlaneClient& client, const std::string& mode) {
    int progress_calls = 0;
    const auto result = client.send_attachment_once(peer, caption, "owned.bin", "application/octet-stream",
        body, key, {}, {}, [&](auto uploaded, auto) {
            ++progress_calls;
            if ((mode == "progress-user" || mode == "progress-session") && uploaded == 0) {
                const bool user = mode == "progress-user";
                require(client.login(user ? "bob" : "alice", user ? "bob_pw" : "alice_pw",
                    "owned-once-progress-rebind").ok, "Progress rebind failed");
            }
        }, 4);
    if (mode == "drop") {
        require(!result.ok && result.error_code == "transport_error" && result.message_id.empty(),
            "Lost reply invented accepted identity");
        const auto replay = client.send_attachment_once(peer, caption, "owned.bin", "application/octet-stream",
            body, key, {}, {}, {}, 4);
        require(replay.ok && replay.replayed && replay.request_id == key, "Lost reply retry failed");
    } else {
        const bool rebind = mode.starts_with("progress-") || mode == "foreign";
        const auto expected = rebind ? "invalid_session" : mode.starts_with("ack-")
            ? "bad_response" : "unsupported_provider";
        require(!result.ok && result.error_code == expected && result.message_id.empty()
            && result.attachment_id.empty(), "Invalid capability/binding/ACK accepted or downgraded");
        if (!mode.starts_with("ack-")) {
            require(progress_calls == (mode.starts_with("progress-") ? 1 : 0),
                "Rejected admission started upload progress");
        }
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 4 || argc == 5, "Expected owned host, port and once mode");
        const auto port = static_cast<unsigned short>(std::stoi(argv[2]));
        const std::string mode = argv[3];
        if (mode == "rebind-user" || mode == "rebind-session") {
            RebindingClient client(mode == "rebind-user");
            require(client.connect(argv[1], port) && client.login("alice", "alice_pw", "owned-once-original").ok,
                "Original login failed");
            require(client.send_attachment_once(peer, caption, "owned.bin", "application/octet-stream", body,
                key).error_code == "invalid_session", "Capability rebind crossed original identity");
            client.disconnect();
        } else {
            ControlPlaneClient client;
            local_boundaries(client);
            require(client.connect(argv[1], port), "SDK connection failed");
            if (mode == "process-resume") {
                require(argc == 5, "Expected private recovery fixture");
                std::ifstream input(argv[4]);
                std::string session, actor, message, attachment;
                require(static_cast<bool>(std::getline(input, session)) && static_cast<bool>(std::getline(input, actor))
                    && static_cast<bool>(std::getline(input, message))
                    && static_cast<bool>(std::getline(input, attachment)), "Recovery fixture unavailable");
                require(client.resume_session(session, actor).ok, "Original credential resume failed");
                const auto replay = client.send_attachment_once(peer, caption, "owned.bin", "application/octet-stream",
                    body, key);
                require(replay.ok && replay.replayed && replay.message_id == message && replay.attachment_id == attachment
                    && client.fetch_attachment(attachment).content == body, "SDK process restart duplicated or lost bytes");
            } else if (mode == "process-first") {
                require(argc == 5 && client.login("alice", "alice_pw", "owned-once-process").ok,
                    "Original process login failed");
                const auto first = client.send_attachment_once(peer, caption, "owned.bin", "application/octet-stream",
                    body, key);
                require(first.ok && !first.replayed, "Initial process send failed");
                std::ofstream output(argv[4], std::ios::trunc);
                output << client.session_id() << '\n' << client.user_id() << '\n' << first.message_id
                       << '\n' << first.attachment_id << '\n';
                require(output.good(), "Private recovery fixture write failed");
            } else if (mode == "normal") {
                require(client.login("alice", "alice_pw", "owned-once-sdk").ok, "SDK login failed");
                normal(client);
            } else {
                require(client.login("alice", "alice_pw", "owned-once-sdk").ok, "SDK login failed");
                send_case(client, mode);
            }
            client.disconnect();
        }
        std::cout << "Qt-free preserving media once checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
