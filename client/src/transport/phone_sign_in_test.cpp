#include "transport/control_plane_client.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
namespace backend = telegram_like::client::backend;
namespace transport = telegram_like::client::transport;
using backend::ChatBackend;

void require(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

std::string read_file(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    require(bool(input), "Owned phone SDK input is unavailable");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void units() {
    transport::ControlPlaneClient api;
    const auto unsupported = api.ChatBackend::phone_otp_challenge("+15550000101");
    require(!unsupported.ok && unsupported.error_code == "unsupported_provider" && unsupported.phone_number.empty() &&
                unsupported.code_length == 0,
            "Optional provider fabricated a phone challenge");
    const auto signup = api.ChatBackend::phone_otp_sign_in({});
    require(!signup.ok && signup.error_code == "unsupported_provider", "Optional provider fabricated phone signup");
    require(!backend::PhoneOtpChallengeResult{}.supports_signup && !backend::LoginResult{}.new_account,
            "Optional signup metadata changed old defaults");
    require(api.capabilities().phone_login, "Project phone capability is missing");
    require(api.phone_otp_challenge("+15550000101").error_code == "transport_error",
            "Disconnected phone request fabricated success");
    require(api.session_id().empty() && api.user_id().empty(), "Challenge unit changed account identity");
}

void verify(const char* path) {
    transport::JsonValue value;
    require(transport::JsonParser(read_file(path)).parse(value) && value.is_object(),
            "Owned phone SDK configuration is invalid");
    const auto& config = *value.as_object();
    const auto text = [&](const char* key) { return transport::string_or_empty(config, key); };
    const auto port = transport::read_nonnegative_integer(config, "port", 65535);
    require(port && *port != 0, "Owned phone SDK port is invalid");
    transport::ControlPlaneClient api;
    api.set_timeout_ms(10000);
    require(api.connect(text("host"), static_cast<unsigned short>(*port)), "Owned phone SDK connection failed");
    if (text("operation") == "resume") {
        const auto resumed = api.resume_session(text("session_id"), text("user_id"));
        if (!text("expected_error").empty()) {
            require(!resumed.ok && resumed.error_code == text("expected_error"),
                    "Wrong-owner phone resume was accepted");
            require(api.session_id().empty() && api.user_id().empty(), "Rejected resume adopted a phone identity");
        } else {
            require(resumed.ok && resumed.user_id == text("user_id"), "Durable phone session did not resume");
            require(api.conversation_sync().ok, "Resumed phone session did not authorize sync");
        }
        std::cout << "[ok] durable phone SDK resume\n";
        return;
    }
    if (text("operation") == "legacy") {
        require(api.phone_otp_request(text("phone")).ok, "Legacy Ack phone request changed");
        require(api.session_id().empty() && api.user_id().empty(), "Legacy phone request adopted a session");
        std::cout << "[ok] legacy phone request retained\n";
        return;
    }
    const auto challenge = api.phone_otp_challenge(text("phone"));
    std::cout << "[phone-challenge] ok=" << challenge.ok
              << " phone_matches=" << (challenge.phone_number == text("phone")) << " length=" << challenge.code_length
              << " expiry=" << challenge.expires_in_seconds << " error=" << challenge.error_code << std::endl;
    if (!text("expected_error").empty()) {
        require(!challenge.ok && challenge.error_code == text("expected_error"),
                "Invalid phone challenge was accepted");
        require(challenge.phone_number.empty() && challenge.code_length == 0 && challenge.expires_in_seconds == 0,
                "Rejected challenge exposed partial metadata");
        require(api.session_id().empty() && api.user_id().empty(), "Rejected challenge changed account identity");
        std::cout << "[ok] malformed or unavailable phone challenge rejected\n";
        return;
    }
    require(challenge.ok && challenge.phone_number == text("phone") && challenge.code_length == 6 &&
                challenge.expires_in_seconds == 300,
            "Phone SDK lost canonical challenge metadata");
    require(challenge.supports_signup == (text("signup_capability") == "true"),
            "Phone signup capability was invented or lost");
    require(api.session_id().empty() && api.user_id().empty(), "Challenge request signed in an account");
    auto code = read_file(text("code_path"));
    require(code.size() == 6, "Owned delivery fixture did not provide the issued code");
    auto wrong = code;
    wrong[0] = wrong[0] == '9' ? '0' : static_cast<char>(wrong[0] + 1);
    const auto denied = api.phone_otp_verify(text("phone"), wrong, text("device"));
    const auto verify_error = text("verify_error");
    if (!verify_error.empty()) {
        require(!denied.ok && denied.error_code == verify_error, "Expired or unavailable code was accepted");
        require(api.session_id().empty() && api.user_id().empty(), "Rejected code adopted a session");
        std::cout << "[ok] expired phone code rejected by server authority\n";
        return;
    }
    require(!denied.ok && denied.error_code == "invalid_otp_code", "Wrong phone code was accepted");
    require(api.session_id().empty() && api.user_id().empty(), "Wrong code changed account identity");
    backend::LoginResult signed_in;
    if (text("operation") == "signup") {
        backend::PhoneOtpSignInRequest request{text("phone"), code, text("device"), {}, std::nullopt};
        const auto initial = api.phone_otp_sign_in(request);
        if (text("user_id").empty()) {
            require(!initial.ok && initial.error_code == "phone_signup_required" && api.session_id().empty() &&
                        api.user_id().empty(),
                    "New phone owner was created or adopted before signup Finish");
            request.names = backend::ProfileNameParts{"", ""};
            const auto invalid = api.phone_otp_sign_in(request);
            require(!invalid.ok && invalid.error_code == "invalid_registration_payload" && api.session_id().empty(),
                    "Invalid signup names created an account");
            request.names = backend::ProfileNameParts{"Ada", "Lovelace"};
            signed_in = api.phone_otp_sign_in(request);
            require(signed_in.new_account && signed_in.display_name == "Ada Lovelace",
                    "Phone signup lost the canonical new owner name");
        } else if (!text("factor_path").empty()) {
            require(!initial.ok && initial.error_code == "two_fa_required" && api.session_id().empty(),
                    "Existing signup-mode phone owner bypassed second factor");
            request.two_factor_code = read_file(text("factor_path"));
            signed_in = api.phone_otp_sign_in(request);
            require(!signed_in.new_account, "Existing phone owner became a new signup");
        } else {
            signed_in = initial;
            require(!signed_in.new_account, "Existing phone owner became a new signup");
        }
    } else if (!text("factor_path").empty()) {
        const auto factor_required = api.phone_otp_verify(text("phone"), code, text("device"));
        require(!factor_required.ok && factor_required.error_code == "two_fa_required",
                "Phone sign-in omitted existing-user second factor");
        require(api.session_id().empty() && api.user_id().empty(), "Second-factor challenge adopted a session");
        signed_in = api.phone_otp_verify_with_two_factor(text("phone"), code, text("device"), {},
                                                         read_file(text("factor_path")));
    } else {
        signed_in = api.phone_otp_verify(text("phone"), code, text("device"));
    }
    require(signed_in.ok && !signed_in.user_id.empty() && signed_in.device_id == text("device") &&
                !signed_in.session_id.empty(),
            "Phone SDK did not adopt the authenticated owner/device");
    if (!text("user_id").empty()) {
        require(signed_in.user_id == text("user_id"), "Phone SDK adopted the wrong account");
    }
    require(api.conversation_sync().ok, "Phone session did not authorize sync");
    const auto session = api.session_id();
    const auto user = api.user_id();
    const auto replacement = api.phone_otp_verify(text("phone"), code, text("device"));
    require(!replacement.ok && replacement.error_code == "auth_flow_required" && api.session_id() == session &&
                api.user_id() == user,
            "Phone verification replaced a live authenticated account");
    std::fill(code.begin(), code.end(), '\0');
    std::fill(wrong.begin(), wrong.end(), '\0');
    std::cout << "[ok] real phone SDK metadata, code, second factor, owner and sync\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 1) {
            units();
        } else {
            require(argc == 2, "Phone SDK requires one owned configuration path");
            verify(argv[1]);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Phone SDK check failed: " << error.what() << '\n';
        return 1;
    }
}
