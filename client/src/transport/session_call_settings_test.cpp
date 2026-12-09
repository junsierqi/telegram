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
    const auto unsupported = api.ChatBackend::session_call_settings();
    require(!unsupported.ok && unsupported.calls_disabled && unsupported.error_code == "unsupported_provider",
            "Optional provider granted a confirmed call setting");
    const auto disconnected = api.session_call_settings();
    require(!disconnected.ok && disconnected.calls_disabled && disconnected.error_code == "transport_error",
            "Disconnected SDK granted a confirmed call setting");
    std::cout << "[ok] optional provider and disconnected current-session settings\n";
}

void verify_failure(const backend::SessionCallSettingsResult& result, const std::string& fault) {
    const auto expected = fault == "drop" ? "transport_error" : fault == "error" ? "unknown" : "bad_response";
    require(!result.ok && result.calls_disabled && result.error_code == expected,
            "Unconfirmed or malformed call settings escaped strict SDK parsing");
}

void service(int argc, char** argv) {
    require(argc == 3, "Expected local service port and case");
    const auto port = static_cast<std::uint16_t>(std::stoi(argv[1]));
    const std::string mode = argv[2];
    transport::ControlPlaneClient api;
    require(api.connect("127.0.0.1", port) && api.login("alice", "alice_pw", "call-settings-sdk").ok,
            "Owned settings SDK login failed");
    backend::ChatBackend& provider = api;
    const auto first = provider.session_call_settings();
    if (mode.starts_with("get-")) {
        verify_failure(first, mode.substr(4));
    } else {
        require(first.ok && !first.calls_disabled, "Fresh authorization default mismatch");
    }
    const auto retry = provider.session_call_settings();
    require(retry.ok && !retry.calls_disabled, "Current-session read retry failed");
    const auto changed = provider.session_call_settings(true);
    if (mode.starts_with("update-")) {
        verify_failure(changed, mode.substr(7));
    } else {
        require(changed.ok && changed.calls_disabled, "Current-session disable failed");
    }
    const auto actual = provider.session_call_settings();
    require(actual.ok && actual.calls_disabled, "Committed setting lost after ambiguous acknowledgment");
    const auto repeated = provider.session_call_settings(true);
    require(repeated.ok && repeated.calls_disabled, "Idempotent disable retry failed");

    transport::ControlPlaneClient mirror;
    require(mirror.connect("127.0.0.1", port) && mirror.login("alice", "alice_pw", "call-settings-sdk").ok,
            "Owned second authorization login failed");
    require(api.session_id() != mirror.session_id(), "Two authorizations were merged");
    const auto independent = mirror.session_call_settings();
    require(independent.ok && !independent.calls_disabled, "Same-device authorization inherited disable");
    transport::ControlPlaneClient caller;
    require(caller.connect("127.0.0.1", port) && caller.login("bob", "bob_pw", "call-settings-sdk-caller").ok,
            "Owned caller SDK login failed");
    const auto call = caller.call_invite("u_alice", {}, "audio");
    require(call.ok, "Owned actual SDK call invitation failed");
    const auto hidden = provider.pending_calls();
    const auto available = mirror.pending_calls();
    require(hidden.ok && hidden.calls.empty() && available.ok && available.calls.size() == 1
            && available.calls.front().call_id == call.call_id, "Call recovery ignored authorization setting");
    const auto denied = provider.call_accept(call.call_id);
    require(!denied.ok && denied.error_code == "call_participant_denied", "Disabled SDK authorization accepted call");
    require(mirror.call_accept(call.call_id).ok && caller.call_end(call.call_id).ok,
            "Enabled alternate authorization could not complete actual call");
    const auto enabled = provider.session_call_settings(false);
    require(enabled.ok && !enabled.calls_disabled, "Literal false update was treated as absent");
    const auto enabled_read = provider.session_call_settings();
    require(enabled_read.ok && !enabled_read.calls_disabled, "Enabled setting did not persist");
    const auto final = provider.session_call_settings(true);
    require(final.ok && final.calls_disabled && api.profile_get().ok, "Final setting or authenticated stream damaged");
    std::cout << "[ok] actual Qt-free call settings SDK, current authorization isolation and call admission: "
              << mode << '\n';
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
