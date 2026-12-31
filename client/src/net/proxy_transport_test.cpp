#include "backend/chat_backend.h"
#include "net/proxy_settings.h"

#include <chrono>
#include <condition_variable>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>

namespace {
using namespace telegram_like::client;
using namespace std::chrono_literals;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

struct Arguments {
    std::map<std::string, std::string> values;

    std::string get(const std::string& name, const std::string& fallback = {}) const {
        const auto found = values.find(name);
        return found == values.end() ? fallback : found->second;
    }

    bool flag(const std::string& name) const {
        return values.contains(name);
    }

    unsigned number(const std::string& name, unsigned fallback) const {
        const auto value = get(name);
        if (value.empty()) {
            return fallback;
        }
        std::size_t consumed = 0;
        const auto result = std::stoul(value, &consumed);
        require(consumed == value.size() && result <= 65535, "Invalid owned test number");
        return static_cast<unsigned>(result);
    }
};

Arguments arguments(int argc, char* argv[]) {
    Arguments result;
    for (int index = 1; index < argc; ++index) {
        const std::string name = argv[index];
        if (name == "--auth" || name == "--ipv6" || name == "--tls" || name == "--insecure") {
            result.values[name] = "true";
        } else {
            require(name == "--route" || name == "--proxy-host" || name == "--proxy-port"
                || name == "--host" || name == "--port" || name == "--case" || name == "--marker"
                || name == "--tls-name" || name == "--timeout-ms" || name == "--direct-host",
                "Unknown owned proxy test argument");
            require(index + 1 < argc, "Owned proxy test argument needs a value");
            result.values[name] = argv[++index];
        }
    }
    return result;
}

net::ConnectionOptions connection_options(const Arguments& args) {
    net::ConnectionOptions result;
    const auto route = args.get("--route", "direct");
    require(route == "direct" || route == "socks5" || route == "http", "Unknown owned route");
    result.proxy.type = route == "socks5" ? net::ProxyType::Socks5
        : route == "http" ? net::ProxyType::HttpConnect : net::ProxyType::Direct;
    result.proxy.host = args.get("--proxy-host", "127.0.0.1");
    result.proxy.port = static_cast<unsigned short>(args.number("--proxy-port", 0));
    result.try_ipv6 = args.flag("--ipv6");
    result.timeout_ms = args.number("--timeout-ms", 3000);
    if (args.flag("--auth")) {
        // Owned protocol fixtures only. Production credentials never enter this CLI.
        result.proxy.username = "owned-user";
        result.proxy.password = "owned-password";
    }
    return result;
}

bool connect(backend::ChatBackend& api, const Arguments& args, const std::string& override_host = {}) {
    const auto host = override_host.empty() ? args.get("--host", "127.0.0.1") : override_host;
    const auto port = static_cast<unsigned short>(args.number("--port", 0));
    return args.flag("--tls")
        ? api.connect_tls(host, port, args.flag("--insecure"), args.get("--tls-name", "localhost"))
        : api.connect(host, port);
}

std::string payload() {
    std::string bytes(64 * 1024, '\0');
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        bytes[index] = static_cast<char>(index % 251);
    }
    return bytes;
}

void configuration_controls() {
    auto api = backend::make_backend();
    require(api && api->configure_connection({}).ok, "Default backend configuration failed");
    net::ConnectionOptions invalid;
    invalid.timeout_ms = 0;
    require(!api->configure_connection(invalid).ok, "Zero negotiation timeout accepted");
    invalid = {};
    invalid.proxy.type = net::ProxyType::Socks5;
    require(!api->configure_connection(invalid).ok, "Missing proxy endpoint accepted");
    invalid.proxy.host = "127.0.0.1";
    invalid.proxy.port = 1080;
    invalid.proxy.username = "owned-user";
    require(!api->configure_connection(invalid).ok, "Incomplete SOCKS credentials accepted");
    invalid.proxy.password = "owned-password";
    require(api->configure_connection(invalid).ok, "Valid owned proxy configuration failed");
    invalid.proxy.type = static_cast<net::ProxyType>(99);
    require(!api->configure_connection(invalid).ok, "Unknown proxy type fell back to direct");
    require(!api->is_connected() && api->session_id().empty(), "Configuration fabricated a connection or session");
}

void exercise(const Arguments& args) {
    const auto mode = args.get("--case", "write");
    auto alice = backend::make_backend();
    require(alice && alice->configure_connection(connection_options(args)).ok,
            "Owned route configuration failed");
    const auto started = std::chrono::steady_clock::now();
    const auto connected = connect(*alice, args);
    if (mode == "reject") {
        require(!connected && !alice->is_connected() && alice->session_id().empty(),
                "Rejected route fabricated an authorized connection");
        require(std::chrono::steady_clock::now() - started < 12s,
                "Owned route rejection exceeded its bound");
        return;
    }
    require(connected, "Configured Core connection failed");
    const auto anonymous = alice->profile_get();
    require(!anonymous.ok && anonymous.error_code == "invalid_session",
            "Anonymous request escaped service authority");
    const auto wrong = alice->login("alice", "wrong-owned-password", "proxy-owned-alice");
    require(!wrong.ok && wrong.error_code == "invalid_credentials", "Wrong password accepted");
    require(alice->login("alice", "alice_pw", "proxy-owned-alice").ok, "Owned login failed");
    require(!alice->configure_connection({}).ok && alice->profile_get().ok,
            "Live reconfiguration damaged or replaced the authorized connection");
    if (mode == "read") {
        std::ifstream input(args.get("--marker"));
        std::string attachment_id;
        std::getline(input, attachment_id);
        require(!attachment_id.empty(), "Missing durable attachment identity");
        const auto fetched = alice->fetch_attachment(attachment_id);
        require(fetched.ok && fetched.content == payload(), "Cold service lost attachment bytes");
        require(alice->conversation_sync().ok, "Cold service synchronization failed");
        return;
    }
    if (mode == "lifecycle") {
        const auto session = alice->session_id();
        const auto user = alice->user_id();
        alice->disconnect();
        require(connect(*alice, args) && alice->profile_get().ok,
                "Configured same-object reconnect failed");
        auto restored = backend::make_backend();
        require(restored && restored->configure_connection(connection_options(args)).ok
                    && connect(*restored, args) && restored->resume_session(session, user).ok,
                "Fresh configured backend session resume failed");
        restored->disconnect();
        alice->disconnect();
        require(alice->configure_connection({}).ok, "Disconnected route reset failed");
        require(connect(*alice, args, args.get("--direct-host", "127.0.0.1"))
                    && alice->profile_get().ok,
                "Explicit direct reset and resume failed");
        return;
    }
    require(mode == "write", "Unknown owned exercise");
    std::mutex mutex;
    std::condition_variable changed;
    unsigned pushes = 0;
    // Declare the backend after callback state so exception unwinding joins its dispatcher first.
    auto bob = backend::make_backend();
    require(bob && bob->configure_connection(connection_options(args)).ok && connect(*bob, args),
            "Second configured Core connection failed");
    require(bob->login("bob", "bob_pw", "proxy-owned-bob").ok, "Second account login failed");
    const auto denied = bob->revoke_device("proxy-owned-alice");
    require(!denied.ok && denied.error_code == "unknown_requester_device",
            "Foreign device ownership denial missing");
    require(alice->profile_get().ok && bob->profile_get().ok, "Denied action changed authority");
    bob->set_push_handler([&](const std::string& type, const std::string&) {
        if (type == "message_deliver") {
            std::lock_guard lock(mutex);
            ++pushes;
            changed.notify_all();
        }
    });
    require(alice->send_message("conv_alice_bob", "Owned configured proxy message").ok,
            "Configured message send failed");
    const auto attachment = alice->send_attachment("conv_alice_bob", "Owned proxy binary",
        "proxy-owned.bin", "application/octet-stream", payload());
    require(attachment.ok && !attachment.attachment_id.empty(), "Configured attachment send failed");
    const auto fetched = bob->fetch_attachment(attachment.attachment_id);
    require(fetched.ok && fetched.content == payload(), "Configured attachment bytes differ");
    {
        std::unique_lock lock(mutex);
        require(changed.wait_for(lock, 5s, [&] { return pushes >= 2; }), "Configured pushes missing");
    }
    auto profile = std::async(std::launch::async, [&] { return alice->profile_get().ok; });
    auto sync = std::async(std::launch::async, [&] { return alice->conversation_sync().ok; });
    require(profile.get() && sync.get(), "Concurrent configured requests failed");
    bob->set_push_handler({});
    bob->disconnect();
    std::ofstream output(args.get("--marker"));
    output << attachment.attachment_id << '\n';
    require(output.good(), "Cannot retain safe attachment identity");
}
} // namespace

int main(int argc, char* argv[]) {
    try {
        const auto args = arguments(argc, argv);
        if (args.get("--case") == "configuration") {
            configuration_controls();
        } else {
            exercise(args);
        }
        std::cout << "proxy Core " << args.get("--case", "write") << " ok" << std::endl;
        require(std::cout.good(), "Cannot report owned Core test completion");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "proxy Core check failed: " << error.what() << '\n';
        return 1;
    }
}
