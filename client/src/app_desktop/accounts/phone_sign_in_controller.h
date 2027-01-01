#pragma once

#include "app_desktop/accounts/authentication_controller.h"

#include <chrono>
#include <cstdint>

namespace telegram_like::client::app_desktop {

enum class PhoneSignInStep {
    Phone,
    Code,
    SecondFactor,
    Profile,
};

struct PhoneSignInProgress {
    PhoneSignInStep step = PhoneSignInStep::Phone;
    bool working = false;
    std::string phone_number;
    int code_length = 0;
    std::string error_code;
    QString error;
};

struct PhoneSignInUi {
    std::function<bool()> current;
    std::function<void(const PhoneSignInProgress&)> changed;
    std::function<void(std::unique_ptr<PreparedAccountSession>)> ready;
};

class PhoneSignInController final : public QObject {
public:
    explicit PhoneSignInController(QObject* parent = nullptr);
    ~PhoneSignInController() override;
    void request_code(AccountSignInRequest request, PhoneSignInUi ui);
    void verify_code(std::string code, std::string second_factor = {});
    void finish_signup(backend::ProfileNameParts names);
    void cancel();
    [[nodiscard]] const PhoneSignInProgress& progress() const;
    [[nodiscard]] int remaining_seconds() const;
    [[nodiscard]] unsigned pending() const;
    [[nodiscard]] unsigned cleanup_errors() const;

private:
    void start_verification(std::string code, std::string second_factor);
    void clear_code();
    bool current() const;
    void publish();
    async::QtRequestContext requests_;
    SecondarySignInController sign_in_;
    AccountSignInRequest request_;
    PhoneSignInUi ui_;
    PhoneSignInProgress progress_;
    std::chrono::steady_clock::time_point expires_at_;
    std::uint64_t verification_generation_ = 0;
};

} // namespace telegram_like::client::app_desktop
