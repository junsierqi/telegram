#include "app_desktop/accounts/phone_sign_in_controller.h"
#include "app_desktop/proxy/connection_policy.h"

#include <QPointer>
#include <algorithm>
#include <exception>

namespace telegram_like::client::app_desktop {

PhoneSignInController::PhoneSignInController(QObject* parent) : QObject(parent), requests_(this), sign_in_(this) {}

PhoneSignInController::~PhoneSignInController() {
    requests_.invalidate();
    clear_code();
    ui_ = {};
    sign_in_.cancel();
}

bool PhoneSignInController::current() const {
    return ui_.current && ui_.current();
}

void PhoneSignInController::publish() {
    const auto changed = ui_.changed;
    if (changed) {
        changed(progress_);
    }
}

void PhoneSignInController::cancel() {
    ++verification_generation_;
    requests_.next_generation();
    ui_ = {};
    sign_in_.cancel();
    clear_code();
    request_ = {};
    ui_ = {};
    progress_ = {};
    expires_at_ = {};
}

void PhoneSignInController::request_code(AccountSignInRequest request, PhoneSignInUi ui) {
    const auto previous = progress_;
    const auto previous_expiry = expires_at_;
    const bool resending = previous.step != PhoneSignInStep::Phone && previous.phone_number == request.identifier &&
                           previous.code_length > 0;
    cancel();
    if (resending) {
        progress_ = previous;
        progress_.working = false;
        progress_.error.clear();
        progress_.error_code.clear();
        expires_at_ = previous_expiry;
    }
    ui_ = std::move(ui);
    if (!current()) {
        return;
    }
    if (request.identifier.empty() || request.device_id.empty() || !request.saved_session_id.empty() ||
        !request.saved_user_id.empty()) {
        progress_.error_code = "invalid_phone_number";
        progress_.error = "Enter your phone number.";
        publish();
        return;
    }
    auto provider = backend::make_backend(request.connection.provider);
    if (!provider || !provider->capabilities().phone_login) {
        progress_.error_code = "unsupported_provider";
        progress_.error = "Phone sign-in is unavailable for this provider.";
        publish();
        return;
    }
    // The challenge keeps connection/identity metadata, never credentials.
    request_.connection = request.connection;
    request_.identifier = request.identifier;
    request_.device_id = request.device_id;
    request_.authentication_kind = AccountAuthenticationKind::PhoneOtp;
    request.password.clear();
    request.phone_code.clear();
    request.two_factor_code.clear();
    progress_.working = true;
    progress_.phone_number = request_.identifier;
    const auto token = requests_.capture();
    const auto connection = request_.connection;
    const auto phone = request_.identifier;
    const auto guard = QPointer<PhoneSignInController>(this);
    publish();
    if (!guard || !current() || !progress_.working) {
        return;
    }
    requests_.run([this, token, provider, connection, phone] {
        backend::PhoneOtpChallengeResult result;
        auto requested_at = std::chrono::steady_clock::now();
        try {
            // The configured SMS sender permits a five-second HTTP delivery call.
            // Keep the fresh challenge RPC budget above it; other account RPC defaults stay unchanged.
            provider->set_timeout_ms(10000);
            const auto connected = proxy::connect_desktop_provider(provider, connection);
            if (!connected.ok) {
                result.error_code = connected.error_code.toStdString();
                result.error_message = connected.error_message.toStdString();
            } else {
                requested_at = std::chrono::steady_clock::now();
                result = provider->phone_otp_challenge(phone);
            }
            provider->disconnect();
        } catch (const std::exception&) {
            provider->disconnect();
            result.ok = false;
            result.error_code = "transport_error";
            result.error_message = "Could not request a sign-in code. Try again.";
        }
        async::QtRequestContext::post(token, [this, result = std::move(result), requested_at]() mutable {
            if (!current()) {
                cancel();
                return;
            }
            progress_.working = false;
            if (!result.ok) {
                progress_.error_code = result.error_code;
                progress_.error = result.error_message.empty()
                                      ? QStringLiteral("Could not request a sign-in code. Try again.")
                                      : QString::fromStdString(result.error_message);
                publish();
                return;
            }
            request_.identifier = result.phone_number;
            request_.require_signup = result.supports_signup;
            progress_.phone_number = result.phone_number;
            progress_.code_length = result.code_length;
            progress_.step = PhoneSignInStep::Code;
            // Start before the RPC so delivery/transport time cannot extend the
            // server's issuance TTL. Only the server decides whether a code is valid.
            expires_at_ = requested_at + std::chrono::seconds(result.expires_in_seconds);
            publish();
        });
    });
}

void PhoneSignInController::clear_code() {
    std::fill(request_.phone_code.begin(), request_.phone_code.end(), '\0');
    request_.phone_code.clear();
}

void PhoneSignInController::verify_code(std::string code, std::string second_factor) {
    if (progress_.step == PhoneSignInStep::Profile) {
        return;
    }
    request_.signup_names.reset();
    start_verification(std::move(code), std::move(second_factor));
}

void PhoneSignInController::finish_signup(backend::ProfileNameParts names) {
    if (!current() || progress_.working || progress_.step != PhoneSignInStep::Profile || !request_.require_signup ||
        request_.phone_code.empty()) {
        return;
    }
    request_.signup_names = std::move(names);
    start_verification(request_.phone_code, {});
}

void PhoneSignInController::start_verification(std::string code, std::string second_factor) {
    if (!current() || progress_.working || progress_.step == PhoneSignInStep::Phone) {
        return;
    }
    if (code.size() != static_cast<std::size_t>(progress_.code_length) ||
        !std::all_of(code.begin(), code.end(), [](char digit) { return digit >= '0' && digit <= '9'; })) {
        progress_.error_code = "invalid_otp_code";
        progress_.error = "Enter the sign-in code from your message.";
        publish();
        return;
    }
    const auto generation = ++verification_generation_;
    if (request_.require_signup) {
        clear_code();
        request_.phone_code = code;
    }
    const bool signing_up = request_.signup_names.has_value();
    auto request = request_;
    request.phone_code = std::move(code);
    request.two_factor_code = std::move(second_factor);
    progress_.working = true;
    progress_.error.clear();
    progress_.error_code.clear();
    const auto guard = QPointer<PhoneSignInController>(this);
    publish();
    if (!guard || !current() || !progress_.working) {
        return;
    }
    SecondarySignInUi ui;
    // Replacing a prepared attempt synchronously reports its cancellation.
    // Ignore that old notification so it cannot reset this attempt's code/factor page.
    ui.current = [guard, generation] {
        return guard && guard->verification_generation_ == generation && guard->current();
    };
    ui.changed = [guard, generation, signing_up](const AccountSignInProgress& state) {
        if (!guard || guard->verification_generation_ != generation) {
            return;
        }
        guard->progress_.working = state.working;
        guard->progress_.error_code = state.error_code;
        const bool needs_signup = state.error_code == "phone_signup_required";
        guard->progress_.error = state.error_code == "two_fa_required" || needs_signup ? QString{} : state.error;
        if (state.error_code == "invalid_two_fa_code") {
            guard->progress_.error = "The authenticator code is incorrect. Please try again.";
        }
        if (!state.working) {
            const bool invalid_challenge =
                signing_up &&
                (state.error_code == "otp_expired" || state.error_code == "invalid_otp_code" ||
                 state.error_code == "otp_attempts_exhausted" || state.error_code == "invalid_phone_number");
            if (state.needs_two_factor) {
                guard->progress_.step = PhoneSignInStep::SecondFactor;
            } else if (invalid_challenge) {
                // Match signup's source Back path for an invalid phone/code.
                // Resend remains on Code; the service still owns code validity.
                guard->clear_code();
                guard->expires_at_ = {};
                guard->request_.signup_names.reset();
                guard->progress_.step = PhoneSignInStep::Code;
            } else if (needs_signup || signing_up) {
                guard->progress_.step = PhoneSignInStep::Profile;
            } else {
                guard->progress_.step = PhoneSignInStep::Code;
            }
        }
        guard->publish();
    };
    ui.ready = [guard, generation](std::unique_ptr<PreparedAccountSession> session) {
        if (!guard || guard->verification_generation_ != generation || !guard->current()) {
            return;
        }
        guard->clear_code();
        const auto ready = guard->ui_.ready;
        if (ready) {
            ready(std::move(session));
        }
    };
    sign_in_.sign_in(std::move(request), std::move(ui));
}

const PhoneSignInProgress& PhoneSignInController::progress() const {
    return progress_;
}

int PhoneSignInController::remaining_seconds() const {
    if (progress_.step == PhoneSignInStep::Phone) {
        return 0;
    }
    const auto milliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(expires_at_ - std::chrono::steady_clock::now()).count();
    return static_cast<int>(std::max<long long>(0, (milliseconds + 999) / 1000));
}

unsigned PhoneSignInController::pending() const {
    return requests_.pending() + sign_in_.pending();
}

unsigned PhoneSignInController::cleanup_errors() const {
    return sign_in_.cleanup_errors();
}

} // namespace telegram_like::client::app_desktop
