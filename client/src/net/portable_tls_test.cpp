#include "net/tcp_line_client.h"
#include "transport/control_plane_client.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <future>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace {
using telegram_like::client::net::TcpLineClient;
using telegram_like::client::transport::ControlPlaneClient;
using namespace std::chrono_literals;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::string payload() {
    std::string bytes(256 * 1024, '\0');
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        bytes[index] = static_cast<char>(index % 251);
    }
    return bytes;
}

void exercise(const std::string& host, unsigned short port, const std::string& name,
              const std::string& mode, const std::string& marker) {
    ControlPlaneClient alice;
    alice.set_timeout_ms(10000);
    require(alice.connect_tls(host, port, false, name), "Verified Core TLS connection failed");
    const auto anonymous = alice.profile_get();
    require(!anonymous.ok && anonymous.error_code == "invalid_session",
            "Unauthenticated TLS request did not receive the authoritative session denial");
    const auto wrong_password = alice.login("alice", "wrong-owned-password", "tls-owned-alice");
    require(!wrong_password.ok && wrong_password.error_code == "invalid_credentials",
            "TLS accepted invalid credentials");
    require(alice.login("alice", "alice_pw", "tls-owned-alice").ok, "Actual TLS login failed");
    const auto bytes = payload();
    if (mode == "reopen") {
        std::ifstream input(marker);
        std::string attachment;
        std::getline(input, attachment);
        require(!attachment.empty(), "Missing prior durable attachment identity");
        const auto restored = alice.fetch_attachment(attachment);
        require(restored.ok && restored.content == bytes, "Restarted TLS service lost durable bytes");
        require(alice.conversation_sync().ok, "Restarted TLS sync failed");
        std::cout << "portable TLS durable restart ok\n";
        return;
    }
    std::mutex mutex;
    std::condition_variable changed;
    unsigned pushes = 0;
    ControlPlaneClient bob;
    bob.set_timeout_ms(10000);
    require(bob.connect_tls(host, port, false, name), "Second verified TLS connection failed");
    require(bob.login("bob", "bob_pw", "tls-owned-bob").ok, "Second TLS account login failed");
    const auto denied = bob.revoke_device("tls-owned-alice");
    require(!denied.ok && denied.error_code == "unknown_requester_device",
            "Foreign device request did not receive the authoritative ownership denial");
    const auto self_denied = bob.revoke_device("tls-owned-bob");
    require(!self_denied.ok && self_denied.error_code == "device_action_denied",
            "Current device revocation did not receive the authoritative action denial");
    require(alice.profile_get().ok && bob.profile_get().ok,
            "Denied revocation changed an active authorization");
    bob.set_push_handler([&](const std::string& type, const std::string&) {
        if (type == "message_deliver") {
            std::lock_guard lock(mutex);
            ++pushes;
            changed.notify_all();
        }
    });
    const auto message = alice.send_message("conv_alice_bob", "Owned verified portable TLS message");
    require(message.ok, "TLS message send failed");
    const auto attachment = alice.send_attachment("conv_alice_bob", "Owned TLS binary", "tls-owned.bin",
                                                 "application/octet-stream", bytes);
    require(attachment.ok && !attachment.attachment_id.empty(), "Large TLS attachment send failed");
    const auto fetched = bob.fetch_attachment(attachment.attachment_id);
    require(fetched.ok && fetched.content == bytes, "Fragmented TLS binary download differs");
    {
        std::unique_lock lock(mutex);
        require(changed.wait_for(lock, 5s, [&] { return pushes >= 2; }), "TLS server pushes missing");
    }
    auto profile = std::async(std::launch::async, [&] { return alice.profile_get().ok; });
    auto sync = std::async(std::launch::async, [&] { return alice.conversation_sync().ok; });
    require(profile.get() && sync.get(), "Concurrent verified TLS requests failed");
    bob.set_push_handler({});
    // Join the dispatcher before callback-owned synchronization objects leave scope.
    bob.disconnect();
    std::ofstream output(marker);
    output << attachment.attachment_id << '\n';
    require(output.good(), "Cannot retain owned durable attachment identity");
    alice.disconnect();
    require(alice.connect_tls(host, port, false, name), "Verified TLS reconnect failed");
    require(alice.login("alice", "alice_pw", "tls-owned-alice").ok, "TLS reconnect login failed");
    std::cout << "portable TLS auth permission large-frame push concurrency reconnect ok\n";
}

void transport(const std::string& host, unsigned short port, const std::string& name,
               const std::string& mode) {
    TcpLineClient client;
    const auto verify = mode == "insecure" ? TcpLineClient::TlsVerifyMode::InsecureSkipVerify
        : mode == "invalid-verify" ? static_cast<TcpLineClient::TlsVerifyMode>(2)
                                   : TcpLineClient::TlsVerifyMode::SystemDefault;
    const auto started = std::chrono::steady_clock::now();
    const bool connected = client.connect_tls(host, port, verify, name);
    if (mode == "reject" || mode == "invalid-verify") {
        require(!connected && !client.is_connected(), "Invalid TLS peer was accepted");
        require(std::chrono::steady_clock::now() - started < 12s, "TLS rejection exceeded handshake bound");
        std::cout << "portable TLS rejection ok\n";
        return;
    }
    require(connected, "Owned TLS transport connection failed");
    if (mode == "cancel") {
        auto pending = std::async(std::launch::async, [&] {
            return client.send_line(std::string(16 * 1024 * 1024, 'x'));
        });
        require(pending.wait_for(400ms) == std::future_status::timeout,
                "Owned backpressure fixture did not retain a pending write");
        const auto closing = std::chrono::steady_clock::now();
        client.disconnect();
        require(pending.wait_for(2s) == std::future_status::ready && !pending.get(),
                "TLS disconnect did not cancel the pending sender");
        require(std::chrono::steady_clock::now() - closing < 2s, "TLS disconnect blocked");
        std::cout << "portable TLS pending write cancellation ok\n";
        return;
    }
    if (mode == "idle-close") {
        const auto deadline = std::chrono::steady_clock::now() + 4s;
        while (client.is_connected() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(10ms);
        }
        require(!client.is_connected(), "TLS reader did not observe idle peer close");
        require(client.connect_tls(host, port, verify, name), "TLS reconnect after peer close failed");
    } else {
        require(mode == "connect" || mode == "insecure", "Unknown TLS transport mode");
    }
    client.disconnect();
    std::cout << "portable TLS connection lifecycle ok\n";
}
}  // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 5 || argc == 6, "Expected owned host port server-name mode [marker]");
        const auto port_value = std::stoul(argv[2]);
        require(port_value > 0 && port_value <= 65535, "Invalid owned port");
        const auto port = static_cast<unsigned short>(port_value);
        const std::string mode = argv[4];
        if (mode == "exercise" || mode == "reopen") {
            require(argc == 6, "Service exercise requires owned marker path");
            exercise(argv[1], port, argv[3], mode, argv[5]);
        } else {
            transport(argv[1], port, argv[3], mode);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "portable TLS check failed: " << error.what() << '\n';
        return 1;
    }
}
