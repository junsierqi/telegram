#include "transport/control_plane_client.h"

#include <iostream>
#include <stdexcept>

namespace {
using telegram_like::client::transport::ControlPlaneClient;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void verify(const std::string& host, unsigned short port) {
    ControlPlaneClient active;
    ControlPlaneClient candidate;
    ControlPlaneClient mirror;
    ControlPlaneClient other;
    for (auto* client : {&active, &candidate, &mirror, &other}) {
        require(client->connect(host, port), "Owned session test connection failed");
    }
    require(active.login("alice", "alice_pw", "end-shared-device").ok, "Active login failed");
    require(candidate.login("alice", "alice_pw", "end-shared-device").ok, "Candidate login failed");
    require(mirror.login("alice", "alice_pw", "end-shared-device").ok, "Mirror login failed");
    require(other.login("bob", "bob_pw", "end-other-device").ok, "Other account login failed");
    const auto active_id = active.session_id();
    const auto mirror_id = mirror.session_id();
    const auto other_id = other.session_id();
    require(candidate.end_current_session().ok, "Actual self-session termination failed");
    require(!candidate.is_connected() && candidate.session_id().empty() && candidate.user_id().empty(),
            "Terminated client retained authenticated state");
    require(active.session_id() == active_id && mirror.session_id() == mirror_id && other.session_id() == other_id,
            "Terminating candidate changed another client identity");
    require(active.profile_get().ok && mirror.profile_get().ok && other.profile_get().ok,
            "Terminating candidate revoked another same-device or foreign session");
    require(other.send_message("conv_alice_bob", "Owned SDK remains live").ok,
            "Other account stopped sending after candidate termination");
    require(active.conversation_sync().ok, "Active account stopped synchronizing");
    require(active.end_current_session().ok && mirror.profile_get().ok,
            "Second self termination touched remaining same-device session");
    std::cout << "actual Qt-free current-session termination/isolation ok\n";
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
