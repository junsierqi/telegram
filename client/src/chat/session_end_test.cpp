#include "transport/control_plane_client.h"

#include <atomic>
#include <barrier>
#include <iostream>
#include <thread>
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
    ControlPlaneClient terminal;
    require(terminal.connect(host, port), "Request-only session connection failed");
    require(terminal.login("alice", "alice_pw", "end-shared-device").ok, "Request-only session login failed");
    terminal.start_heartbeat(10000);
    const auto terminal_id = terminal.session_id();
    require(terminal.request_current_session_end().ok, "Request-only authoritative termination failed");
    require(terminal.is_connected() && terminal.session_id() == terminal_id && terminal.user_id() == "u_alice",
            "Request-only termination changed caller-owned connection or identity");
    const auto ended_profile = terminal.profile_get();
    require(!ended_profile.ok && ended_profile.error_code == "invalid_session",
            "Request-only termination left its server credential valid");
    std::barrier disconnect_ready(3);
    std::atomic<unsigned> disconnected{0};
    {
        std::jthread first([&] {
            disconnect_ready.arrive_and_wait();
            terminal.disconnect();
            ++disconnected;
        });
        std::jthread second([&] {
            disconnect_ready.arrive_and_wait();
            terminal.disconnect();
            ++disconnected;
        });
        disconnect_ready.arrive_and_wait();
    }
    require(disconnected.load() == 2 && !terminal.is_connected(), "Concurrent terminal disconnect did not settle");
    require(mirror.profile_get().ok && other.profile_get().ok, "Request-only termination touched another credential");
    std::cout << "actual Qt-free request-only termination and concurrent connection retirement ok\n";
    std::cout << "actual Qt-free current-session termination/isolation ok\n";
}
void verify_connection_drop(const std::string& host, unsigned short port) {
    ControlPlaneClient client;
    require(client.connect(host, port), "Owned lost-reply connection failed");
    require(client.login("alice", "alice_pw", "end-eof-reconnect").ok, "Owned lost-reply login failed");
    client.start_heartbeat(10000);
    const auto credential = client.session_id();
    const auto result = client.request_current_session_end();
    require(!result.ok && result.error_code == "transport_error", "Owned relay did not lose the real logout ACK");
    client.disconnect();
    require(client.session_id() == credential, "Reconnect lost the original credential");
    require(client.connect(host, port), "Same-credential EOF reconnect failed");
    const auto retry = client.request_current_session_end();
    require(!retry.ok && retry.error_code == "invalid_session", "Reconnect did not confirm the already-ended credential");
    client.disconnect();
    std::cout << "actual Qt-free EOF reader reclamation and same-credential termination retry ok\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 3 || argc == 4, "Expected owned host/port and optional connection-drop mode");
        const auto port = static_cast<unsigned short>(std::stoi(argv[2]));
        if (argc == 4) {
            require(std::string(argv[3]) == "--connection-drop", "Unknown owned session test mode");
            verify_connection_drop(argv[1], port);
        } else {
            verify(argv[1], port);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
