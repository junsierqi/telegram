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

std::string unicode_target(int length) {
    std::string result;
    for (int index = 0; index < length; ++index) {
        result += "\xe7\x95\x8c";
    }
    return result;
}

void units() {
    transport::ControlPlaneClient api;
    require(api.user_avatar("").error_code == "invalid_input_payload", "Empty identity escaped preflight");
    require(api.user_avatar(std::string(129, 'x')).error_code == "invalid_input_payload", "Long identity escaped preflight");
    require(api.user_avatar(unicode_target(129)).error_code == "invalid_input_payload", "Long Unicode identity escaped preflight");
    require(api.user_avatar(unicode_target(128)).error_code == "transport_error", "Unicode byte length replaced character bound");
    const auto unsupported = api.ChatBackend::user_avatar("target");
    require(!unsupported.ok && unsupported.error_code == "unsupported_provider"
            && unsupported.user_id.empty() && unsupported.avatar_attachment_id.empty(), "Default provider exposed an avatar");
    std::cout << "Portable avatar preflight and optional provider passed\n";
}

void service(int argc, char** argv) {
    require(argc == 5, "Expected port, target, visible photo and mode");
    const auto port = static_cast<std::uint16_t>(std::stoi(argv[1]));
    const std::string target = argv[2], expected_photo = argv[3], mode = argv[4];
    transport::ControlPlaneClient api;
    require(api.connect("127.0.0.1", port) && api.login("bob", "bob_pw", "avatar-sdk").ok, "Actual avatar SDK login failed");
    backend::ChatBackend& provider = api;
    const auto first = provider.user_avatar(target);
    const bool fault = mode == "malformed" || mode == "drop" || mode == "error";
    if (fault) {
        const auto expected_error = mode == "drop" ? "transport_error"
            : mode == "error" ? "attachment_access_denied" : "bad_response";
        require(!first.ok && first.error_code == expected_error
                && first.user_id.empty() && first.avatar_attachment_id.empty(), "Unconfirmed avatar escaped strict parsing");
    } else {
        require(first.ok && first.user_id == target && first.avatar_attachment_id == expected_photo, "Actual visible/hidden avatar mismatch");
    }
    const auto retry = provider.user_avatar(target);
    require(retry.ok && retry.user_id == target && retry.avatar_attachment_id == expected_photo, "Actual avatar retry failed");
    if (!expected_photo.empty()) {
        const auto bytes = api.fetch_attachment(retry.avatar_attachment_id);
        if (mode == "revoke") {
            require(!bytes.ok && bytes.error_code == "attachment_access_denied", "Revoked image bytes remained downloadable");
            const auto hidden = provider.user_avatar(target);
            require(hidden.ok && hidden.avatar_attachment_id.empty(), "Revoked avatar metadata remained visible");
        } else {
            require(bytes.ok && bytes.attachment_id == expected_photo && bytes.mime_type == "image/png"
                    && bytes.content.size() > 8 && bytes.content.substr(0, 8) == std::string("\x89PNG\r\n\x1a\n", 8), "Actual PNG fetch failed");
        }
    }
    for (const auto& unknown : {std::string("unknown-user"), unicode_target(128)}) {
        const auto hidden = provider.user_avatar(unknown);
        require(hidden.ok && hidden.user_id == unknown && hidden.avatar_attachment_id.empty(), "Unavailable avatar revealed stale data");
    }
    require(api.profile_get().ok, "Avatar response handling damaged the authenticated connection");
    api.disconnect();
    std::cout << "Actual portable avatar SDK/privacy/bytes/retry passed: " << mode << '\n';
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
