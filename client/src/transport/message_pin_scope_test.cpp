#include "transport/control_plane_client.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace backend = telegram_like::client::backend;
namespace transport = telegram_like::client::transport;
using backend::ChatBackend;

void require(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

void units() {
    transport::ControlPlaneClient api;
    const auto unsupported = api.ChatBackend::set_message_pin_scoped(
        "peer", "message", true, backend::MessagePinScope::OnlyMe);
    require(!unsupported.ok && unsupported.error_code == "unsupported_provider",
            "Optional provider fabricated private pin success");
    const auto disconnected = api.set_message_pin_scoped(
        "peer", "message", true, backend::MessagePinScope::OnlyMe);
    require(!disconnected.ok && disconnected.error_code == "transport_error",
            "Disconnected scoped pin fabricated success");
    const auto invalid = api.set_message_pin_scoped(
        "peer", "message", true, static_cast<backend::MessagePinScope>(-1));
    require(!invalid.ok && invalid.error_code == "invalid_input_payload", "Invalid scope escaped SDK");
    const auto empty = api.set_message_pin_scoped("", "message", true, backend::MessagePinScope::OnlyMe);
    require(!empty.ok && empty.error_code == "invalid_input_payload", "Empty target escaped SDK");
}

bool pinned(transport::ControlPlaneClient& api, const std::string& id) {
    const auto sync = api.conversation_sync();
    require(sync.ok, "Actual SDK pin readback failed");
    for (const auto& conversation : sync.conversations) {
        if (conversation.conversation_id != "conv_alice_bob") {
            continue;
        }
        for (const auto& message : conversation.messages) {
            if (message.message_id == id) {
                return message.pinned;
            }
        }
    }
    throw std::runtime_error("Actual SDK pin target disappeared");
}

void service(int argc, char** argv) {
    require(argc == 3, "Expected local service port and fault");
    const auto port = static_cast<std::uint16_t>(std::stoi(argv[1]));
    const std::string fault = argv[2];
    transport::ControlPlaneClient alice;
    transport::ControlPlaneClient bob;
    transport::ControlPlaneClient mirror;
    require(alice.connect("127.0.0.1", port) && bob.connect("127.0.0.1", port)
            && mirror.connect("127.0.0.1", port), "Owned SDK connection failed");
    require(alice.login("alice", "alice_pw", "pin-scope-sdk").ok
            && bob.login("bob", "bob_pw", "pin-scope-peer").ok
            && mirror.login("alice", "alice_pw", "pin-scope-sdk").ok, "Owned SDK login failed");
    const auto sent = bob.send_message("conv_alice_bob", "Actual SDK private pin");
    require(sent.ok && !sent.message_id.empty(), "Actual SDK message send failed");
    backend::ChatBackend& provider = alice;
    const auto update = provider.set_message_pin_scoped(
        "conv_alice_bob", sent.message_id, true, backend::MessagePinScope::OnlyMe);
    if (fault == "normal") {
        require(update.ok && update.pinned, "Actual private pin SDK rejected valid response");
    } else {
        const auto expected = fault == "drop" ? "transport_error"
            : fault == "error" ? "unknown" : fault == "unsupported" ? "unsupported_provider" : "bad_response";
        require(!update.ok && update.error_code == expected && update.message_id.empty()
                && update.actor_user_id.empty(), "Malformed scoped pin reply escaped strict SDK");
    }
    const bool committed = fault != "unsupported";
    require(pinned(alice, sent.message_id) == committed && pinned(mirror, sent.message_id) == committed
            && !pinned(bob, sent.message_id), "Private pin scope or ambiguous reply state lost");
    require(provider.set_message_pin_scoped("conv_alice_bob", sent.message_id, true,
            backend::MessagePinScope::OnlyMe).ok, "Idempotent scoped pin retry failed");
    require(provider.set_message_pin_scoped("conv_alice_bob", sent.message_id, true,
            backend::MessagePinScope::Everyone).ok && pinned(bob, sent.message_id), "Everyone pin failed");
    require(provider.set_message_pin_scoped("conv_alice_bob", sent.message_id, false,
            backend::MessagePinScope::OnlyMe).ok && !pinned(alice, sent.message_id)
            && pinned(bob, sent.message_id), "Private unpin scope failed");
    require(provider.set_message_pin("conv_alice_bob", sent.message_id, false).ok
            && !pinned(bob, sent.message_id), "Legacy global unpin regressed");
    require(provider.set_message_pin_scoped("conv_alice_bob", sent.message_id, true,
            backend::MessagePinScope::OnlyMe).ok && alice.profile_get().ok,
            "Final private state or authenticated stream damaged");
    std::cout << "[ok] actual Qt-free scoped pin/privacy/global/unpin/retry: " << fault << '\n';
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
