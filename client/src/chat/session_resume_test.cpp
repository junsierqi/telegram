#include "transport/control_plane_client.h"

#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {
using telegram_like::client::transport::ControlPlaneClient;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void verify(const std::string& host, unsigned short port) {
    ControlPlaneClient original;
    ControlPlaneClient restored;
    ControlPlaneClient other;
    require(original.connect(host, port) && other.connect(host, port), "Owned recovery connection failed");
    const auto login = original.login("alice", "alice_pw", "resume-origin-device");
    require(login.ok && other.login("bob", "bob_pw", "resume-other-device").ok, "Owned recovery login failed");
    original.disconnect();
    require(restored.connect(host, port), "Saved credential connection failed");
    const auto result = restored.resume_session(login.session_id, login.user_id);
    require(result.ok && result.session_id == login.session_id && result.user_id == login.user_id &&
                result.device_id == "resume-origin-device" && result.identifier == "alice",
            "SDK did not recover authoritative current user/device/identifier");
    require(restored.profile_get().ok && restored.conversation_sync().ok, "Restored account is not usable");
    const auto conflict = restored.resume_session(other.session_id(), other.user_id());
    require(!conflict.ok && restored.session_id() == login.session_id && restored.profile_get().ok,
            "Recovery replaced an already-bound working account");
    ControlPlaneClient wrong_actor;
    require(wrong_actor.connect(host, port), "Wrong-actor test connection failed");
    const auto rejected = wrong_actor.resume_session(login.session_id, "u_bob");
    require(!rejected.ok && wrong_actor.session_id().empty() && !wrong_actor.is_connected(),
            "Foreign identity was accepted or retained as an authenticated candidate");
    ControlPlaneClient invalid;
    require(invalid.connect(host, port), "Invalid-credential test connection failed");
    const auto absent = invalid.resume_session("sess_v2_owned_missing_credential", login.user_id);
    require(!absent.ok && absent.error_code == "invalid_session" && invalid.session_id().empty(),
            "Invalid saved credential was accepted");
    auto delivered = std::make_shared<std::atomic<bool>>(false);
    restored.set_push_handler([delivered](const std::string& type, const std::string& envelope) {
        if (type == "message_deliver" && envelope.find("Owned live resume delivery") != std::string::npos) {
            delivered->store(true);
        }
    });
    require(other.send_message("conv_alice_bob", "Owned live resume delivery").ok, "Owned recovery send failed");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!delivered->load() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    require(delivered->load(), "Restored live route did not receive the real server push");
    restored.set_push_handler({});
    restored.disconnect();
    require(original.connect(host, port) && original.profile_get().ok,
            "Failed/cancelled recovery revoked the original saved credential");
    std::cout << "actual Qt-free saved-session identity/recovery/isolation ok\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 3, "Expected owned host and port");
        verify(argv[1], static_cast<unsigned short>(std::stoi(argv[2])));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
