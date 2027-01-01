#include "app_desktop/accounts/authentication_controller.h"

#include "app_desktop/proxy/connection_policy.h"

#include <QPointer>
#include <algorithm>
#include <chrono>
#include <exception>
#include <iostream>
#include <thread>

namespace telegram_like::client::app_desktop {
QString account_factor_error_message(const std::string& error_code, const QString& fallback) {
    if (error_code == "two_fa_required") {
        return QStringLiteral("Enter the code from your authenticator.");
    }
    if (error_code == "invalid_two_fa_code") {
        return QStringLiteral("The authenticator code was rejected. Try a new code.");
    }
    return fallback;
}

struct PreparedAccountWork {
    std::shared_ptr<backend::ChatBackend> provider;
    std::shared_ptr<std::atomic<unsigned>> cleanups;
    std::shared_ptr<std::atomic<unsigned>> cleanup_errors;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> authenticated{false};
    std::atomic<bool> accepted{false};
    bool owns_new_credential = true;

    ~PreparedAccountWork() {
        if (accepted.load() || !authenticated.load()) {
            return;
        }
        // The final shared owner disappears only after authentication work and
        // queued result callbacks release their leases. Cleanup cannot race login.
        ++*cleanups;
        std::thread([api = std::move(provider), pending = cleanups, errors = cleanup_errors,
                     revoke = owns_new_credential] {
            bool ended = !revoke;
            for (int attempt = 0; attempt != 3 && !ended; ++attempt) {
                try {
                    const auto result = api->end_current_session();
                    ended = result.ok || result.error_code == "invalid_session";
                    if (!ended && (result.error_code == "unsupported_provider" ||
                                   result.error_code == "unsupported_message_type")) {
                        break;
                    }
                } catch (const std::exception&) {
                }
                if (!ended && attempt != 2) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(250));
                }
            }
            if (!ended) {
                ++*errors;
                std::cerr << "[account-session] Abandoned sign-in cleanup could not be confirmed.\n";
            }
            api->set_push_handler({});
            api->disconnect();
            --*pending;
        }).detach();
    }
};

PreparedAccountSession::PreparedAccountSession(AccountSignInRequest request,
                                               std::shared_ptr<backend::ChatBackend> provider,
                                               std::shared_ptr<std::atomic<unsigned>> cleanups,
                                               std::shared_ptr<std::atomic<unsigned>> cleanup_errors)
    : pushes_(this), work_(std::make_shared<PreparedAccountWork>()), connection_(std::move(request.connection)),
      identifier_(std::move(request.identifier)) {
    work_->provider = std::move(provider);
    work_->cleanups = std::move(cleanups);
    work_->cleanup_errors = std::move(cleanup_errors);
    const auto token = pushes_.capture();
    work_->provider->set_push_handler([this, token](const std::string& type, const std::string& envelope) {
        async::QtRequestContext::post(token, [this, type, envelope] { receive(type, envelope); });
    });
}

PreparedAccountSession::~PreparedAccountSession() {
    pushes_.invalidate();
    work_->cancelled.store(true);
}

void PreparedAccountSession::receive(const std::string& type, const std::string& envelope) {
    if (forward_) {
        const auto forward = forward_;
        forward(type, envelope);
    } else if (!overflow_) {
        if (buffered_.size() >= 1024 || buffered_bytes_ + type.size() + envelope.size() > 8 * 1024 * 1024) {
            overflow_ = true;
            buffered_.clear();
            buffered_bytes_ = 0;
            return;
        }
        buffered_bytes_ += type.size() + envelope.size();
        buffered_.emplace_back(type, envelope);
    }
}

const std::shared_ptr<backend::ChatBackend>& PreparedAccountSession::provider() const { return work_->provider; }
const backend::LoginResult& PreparedAccountSession::authentication() const { return authentication_; }
const backend::SyncResult& PreparedAccountSession::synchronization() const { return synchronization_; }
const backend::DraftListResult& PreparedAccountSession::drafts() const { return drafts_; }
const AccountConnection& PreparedAccountSession::connection() const { return connection_; }
const std::string& PreparedAccountSession::identifier() const { return identifier_; }

bool PreparedAccountSession::can_activate() const {
    return !overflow_ && authentication_.ok && synchronization_.ok && provider()->is_connected() &&
           !authentication_.user_id.empty() && !authentication_.session_id.empty() &&
           provider()->user_id() == authentication_.user_id && provider()->session_id() == authentication_.session_id;
}

void PreparedAccountSession::accept(backend::ChatBackend::PushHandler forward) {
    if (!authentication_.ok || !synchronization_.ok || overflow_ || !forward) {
        return;
    }
    work_->accepted.store(true);
    forward_ = std::move(forward);
    const auto deliver = forward_;
    auto buffered = std::move(buffered_);
    buffered_bytes_ = 0;
    const auto guard = QPointer<PreparedAccountSession>(this);
    for (const auto& [type, envelope] : buffered) {
        deliver(type, envelope);
        if (!guard) {
            return;
        }
    }
}

SecondarySignInController::SecondarySignInController(QObject* parent)
    : QObject(parent), requests_(this), cleanups_(std::make_shared<std::atomic<unsigned>>(0)),
      cleanup_errors_(std::make_shared<std::atomic<unsigned>>(0)) {}

SecondarySignInController::~SecondarySignInController() {
    requests_.invalidate();
    candidate_.reset();
}

void SecondarySignInController::cancel() {
    requests_.next_generation();
    candidate_.reset();
    progress_.working = false;
    progress_.needs_two_factor = false;
    const auto changed = ui_.changed;
    ui_ = {};
    if (changed) {
        changed(progress_);
    }
}

void SecondarySignInController::publish() {
    if (ui_.changed) {
        ui_.changed(progress_);
    }
}

void SecondarySignInController::sign_in(AccountSignInRequest request, SecondarySignInUi ui) {
    cancel();
    ui_ = std::move(ui);
    progress_ = {};
    if (!ui_.current || !ui_.current()) {
        return;
    }
    const bool restoring = !request.saved_session_id.empty() || !request.saved_user_id.empty();
    const bool phone = request.authentication_kind == AccountAuthenticationKind::PhoneOtp;
    if ((restoring && phone)
            || (restoring ? (request.saved_session_id.empty() || request.saved_user_id.empty())
                          : (request.identifier.empty() || request.device_id.empty()
                              || (phone ? request.phone_code.empty() : request.password.empty())))) {
        progress_.error_code = "invalid_credentials";
        progress_.error = phone ? "Enter your phone number and sign-in code."
                                : "Enter your email or existing username and password.";
        publish();
        return;
    }
    auto provider = backend::make_backend(request.connection.provider);
    if (!provider) {
        progress_.error_code = "unsupported_provider";
        progress_.error = "This account provider is unavailable.";
        publish();
        return;
    }
    // Only non-secret connection/identity metadata is retained by the session.
    AccountSignInRequest metadata;
    metadata.connection = request.connection;
    metadata.identifier = request.identifier;
    candidate_.reset(new PreparedAccountSession(std::move(metadata), provider, cleanups_, cleanup_errors_));
    const auto work = candidate_->work_;
    work->owns_new_credential = !restoring;
    const auto token = requests_.capture();
    progress_.working = true;
    publish();
    requests_.run([this, token, work, request = std::move(request)]() mutable {
        backend::LoginResult authentication;
        backend::SyncResult synchronization;
        backend::DraftListResult drafts;
        std::string error_code;
        std::string error;
        try {
            const auto& connection = request.connection;
            const auto api = work->provider;
            if (work->cancelled.load()) {
                return;
            }
            const auto connected = proxy::connect_desktop_provider(api, connection);
            if (work->cancelled.load()) {
                api->disconnect();
                return;
            }
            if (!connected.ok) {
                error_code = connected.error_code.toStdString();
                error = connected.error_message.toStdString();
            } else {
                if (!work->owns_new_credential) {
                    authentication = api->resume_session(request.saved_session_id, request.saved_user_id);
                } else if (request.authentication_kind == AccountAuthenticationKind::PhoneOtp) {
                    if (request.require_signup) {
                        authentication = api->phone_otp_sign_in(
                            {request.identifier, request.phone_code, request.device_id,
                             request.two_factor_code, request.signup_names});
                    } else {
                        authentication = api->phone_otp_verify_with_two_factor(
                            request.identifier, request.phone_code, request.device_id, {}, request.two_factor_code);
                    }
                } else {
                    authentication = api->login_with_two_factor(
                        request.identifier, request.password, request.device_id, request.two_factor_code);
                }
                work->authenticated.store(authentication.ok);
                if (!authentication.ok) {
                    error_code = authentication.error_code;
                    error = authentication.error_message;
                } else if (!work->cancelled.load()) {
                    api->start_heartbeat(10000);
                    synchronization = api->conversation_sync();
                    if (!synchronization.ok) {
                        error_code = synchronization.error_code;
                        error = synchronization.error_message;
                    } else if (!work->cancelled.load()) {
                        drafts = api->list_drafts();
                    }
                }
            }
        } catch (const std::exception&) {
            error_code = "transport_error";
            error = "Could not complete account sign-in. Try again.";
        }
        std::fill(request.saved_session_id.begin(), request.saved_session_id.end(), '\0');
        std::fill(request.password.begin(), request.password.end(), '\0');
        std::fill(request.phone_code.begin(), request.phone_code.end(), '\0');
        std::fill(request.two_factor_code.begin(), request.two_factor_code.end(), '\0');
        if (work->cancelled.load()) {
            return;
        }
        async::QtRequestContext::post(token, [this, work, authentication = std::move(authentication),
                                              synchronization = std::move(synchronization), drafts = std::move(drafts),
                                              error_code = std::move(error_code), error = std::move(error)]() mutable {
            if (!candidate_ || candidate_->work_ != work || !ui_.current || !ui_.current()) {
                cancel();
                return;
            }
            progress_.working = false;
            if (!error_code.empty() || !authentication.ok || !synchronization.ok) {
                progress_.error_code = error_code.empty() ? "bad_response" : error_code;
                progress_.error = account_factor_error_message(
                    progress_.error_code,
                    error.empty() ? QStringLiteral("Could not sign in. Try again.") : QString::fromStdString(error));
                progress_.needs_two_factor = error_code == "two_fa_required" || error_code == "invalid_two_fa_code";
                candidate_.reset();
                publish();
                return;
            }
            if (!work->owns_new_credential) {
                candidate_->identifier_ = authentication.identifier;
            }
            candidate_->authentication_ = std::move(authentication);
            candidate_->synchronization_ = std::move(synchronization);
            candidate_->drafts_ = std::move(drafts);
            if (!candidate_->can_activate()) {
                progress_.error_code = "bad_response";
                progress_.error = "The new account changed while loading. Try again.";
                candidate_.reset();
                publish();
                return;
            }
            auto ready = ui_.ready;
            const auto guard = QPointer<SecondarySignInController>(this);
            publish();
            if (!guard || !candidate_ || candidate_->work_ != work) {
                return;
            }
            if (ready) {
                ready(std::move(candidate_));
            } else {
                candidate_.reset();
            }
        });
    });
}

unsigned SecondarySignInController::pending() const {
    return requests_.pending() + unsigned(progress_.working) + cleanups_->load();
}
unsigned SecondarySignInController::cleanup_errors() const { return cleanup_errors_->load(); }
const AccountSignInProgress& SecondarySignInController::progress() const { return progress_; }

struct AccountSignOutWork {
    std::shared_ptr<backend::ChatBackend> provider;
    AccountConnection connection;
    std::atomic<bool> cancelled{false};
};

AccountSignOutController::AccountSignOutController(QObject* parent) : QObject(parent), requests_(this) {}

AccountSignOutController::~AccountSignOutController() {
    requests_.invalidate();
    if (active_) {
        active_->cancelled.store(true);
    }
}

void AccountSignOutController::cancel() {
    requests_.next_generation();
    if (active_) {
        active_->cancelled.store(true);
    }
    active_.reset();
    progress_.working = false;
    ui_ = {};
}

void AccountSignOutController::sign_out(std::shared_ptr<backend::ChatBackend> provider, AccountConnection connection,
                                        AccountSignOutUi ui) {
    if (progress_.working) {
        return;
    }
    cancel();
    progress_ = {};
    ui_ = std::move(ui);
    if (!provider || !ui_.current || !ui_.current()) {
        ui_ = {};
        return;
    }
    active_ = std::make_shared<AccountSignOutWork>();
    active_->provider = std::move(provider);
    active_->connection = std::move(connection);
    const auto work = active_;
    const auto token = requests_.capture();
    progress_.working = true;
    const auto guard = QPointer<AccountSignOutController>(this);
    if (ui_.changed) {
        ui_.changed(progress_);
    }
    if (!guard || active_ != work || work->cancelled.load()) {
        return;
    }
    requests_.run([this, token, work] {
        backend::AckResult result{false, "transport_error", "Could not confirm logout. Try again."};
        for (int attempt = 0; attempt != 3 && !work->cancelled.load(); ++attempt) {
            try {
                const auto& api = work->provider;
                if (!api->is_connected()) {
                    api->disconnect();
                    if (work->cancelled.load()) {
                        return;
                    }
                    const auto& endpoint = work->connection;
                    const auto connected = proxy::connect_desktop_provider(api, endpoint);
                    if (connected.ok && !work->cancelled.load()) {
                        api->start_heartbeat(10000);
                    }
                }
                if (work->cancelled.load()) {
                    return;
                }
                if (api->is_connected()) {
                    result = api->request_current_session_end();
                } else {
                    result = {false, "transport_error", "Could not reconnect to confirm logout. Try again."};
                }
            } catch (const std::exception&) {
                result = {false, "transport_error", "Could not confirm logout. Try again."};
            }
            if (result.ok || result.error_code == "invalid_session" ||
                (result.error_code != "transport_error" && result.error_code != "unknown" &&
                 result.error_code != "bad_response")) {
                break;
            }
            if (attempt != 2 && !work->cancelled.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
        }
        if (work->cancelled.load()) {
            return;
        }
        async::QtRequestContext::post(token, [this, work, result = std::move(result)] {
            if (active_ != work) {
                return;
            }
            active_.reset();
            progress_.working = false;
            const bool current = ui_.current && ui_.current();
            progress_.ended = result.ok || result.error_code == "invalid_session";
            progress_.error_code = progress_.ended ? std::string{} : result.error_code;
            progress_.error = progress_.ended ? QString{} : QString::fromStdString(result.error_message);
            if (!progress_.ended && progress_.error.isEmpty()) {
                progress_.error = "Could not confirm logout. Try again.";
            }
            const auto progress = progress_;
            const auto ui = std::move(ui_);
            ui_ = {};
            const auto guard = QPointer<AccountSignOutController>(this);
            // Release this request's UI busy state even if its account changed.
            // Account data and messages still require their captured owner.
            if (ui.settled) {
                ui.settled();
            }
            if (guard && current && ui.changed) {
                ui.changed(progress);
            }
            if (guard && current && progress.ended && ui.ended) {
                ui.ended();
            }
        });
    });
}

const AccountSignOutProgress& AccountSignOutController::progress() const { return progress_; }
unsigned AccountSignOutController::pending() const { return requests_.pending() + unsigned(progress_.working); }
} // namespace telegram_like::client::app_desktop
