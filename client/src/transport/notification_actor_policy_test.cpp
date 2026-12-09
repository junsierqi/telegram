#include "transport/control_plane_client.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace backend = telegram_like::client::backend;
namespace transport = telegram_like::client::transport;
using backend::ChatBackend;

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

void units() {
    transport::ControlPlaneClient api;
    const auto unsupported = api.ChatBackend::notification_actor_policy("u_bob");
    require(!unsupported.ok && !unsupported.enabled && unsupported.error_code == "unsupported_provider",
            "Optional provider granted unknown actor policy");
    const auto offline = api.notification_actor_policy("u_bob");
    require(!offline.ok && !offline.enabled && offline.error_code == "transport_error",
            "Disconnected actor policy granted permission");
    require(api.notification_actor_policy({}).error_code == "invalid_input_payload", "Empty actor escaped SDK");
}

void service(int argc, char** argv) {
    require(argc == 3, "Expected local service port and case");
    const auto port = static_cast<std::uint16_t>(std::stoi(argv[1]));
    const std::string mode = argv[2];
    transport::ControlPlaneClient api;
    require(api.connect("127.0.0.1", port), "Owned actor policy connection failed");
    const auto login = api.login("alice", "alice_pw", "actor-policy-sdk");
    if (!login.ok) {
        throw std::runtime_error("Owned actor policy login failed: " + login.error_code);
    }
    backend::ChatBackend& provider = api;
    const auto first = provider.notification_actor_policy("u_bob");
    const bool denied = mode == "disabled" || mode == "hidden";
    if (mode != "normal" && !denied) {
        const auto expected = mode == "drop" ? "transport_error" : mode == "error" ? "unknown" : "bad_response";
        require(!first.ok && !first.enabled && first.error_code == expected && first.sender_user_id.empty(),
                "Malformed or unconfirmed actor policy escaped SDK");
    } else {
        require(first.ok && first.enabled == !denied, "Actual actor policy result mismatch");
    }
    const auto retry = provider.notification_actor_policy("u_bob");
    require(retry.ok && retry.sender_user_id == "u_bob" && retry.enabled == !denied,
            "Actual actor policy retry did not recover authoritative state");
    const auto rules = api.notification_rules();
    require(rules.ok && rules.revision == retry.revision && api.profile_get().ok,
            "Actor policy revision or authenticated stream damaged");
    std::cout << "[ok] actual Qt-free actor notification policy: " << mode << '\n';
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            units();
        } else {
            service(argc, argv);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
