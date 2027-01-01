#pragma once

#include "async/qt_request_context.h"
#include "accounts/account_session.h"
#include "backend/chat_backend.h"
#include <QObject>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace telegram_like::client::app_desktop {
QString account_factor_error_message(const std::string& error_code, const QString& fallback);

struct AccountConnection {
    std::string provider = "project";
    std::string host;
    unsigned short port = 0;
    bool tls = false;
    bool insecure_skip_verify = false;
    std::string server_name;
};

enum class AccountAuthenticationKind {
    Password,
    PhoneOtp,
};

struct AccountSignInRequest {
    AccountConnection connection;
    std::string identifier;
    std::string password;
    std::string device_id;
    std::string two_factor_code;
    std::string saved_session_id;
    std::string saved_user_id;
    AccountAuthenticationKind authentication_kind = AccountAuthenticationKind::Password;
    std::string phone_code;
    bool require_signup = false;
    std::optional<backend::ProfileNameParts> signup_names;
};

struct AccountSignInProgress {
    bool working = false;
    bool needs_two_factor = false;
    std::string error_code;
    QString error;
};

struct AccountActivation {
    std::shared_ptr<backend::ChatBackend> provider;
    backend::LoginResult authentication;
    backend::SyncResult synchronization;
    backend::DraftListResult drafts;
    AccountConnection connection;
    std::string identifier;
    std::string selected_conversation;
    bool created = false;
    bool incremental = false;
    std::vector<std::pair<std::string, std::string>> pending_updates;
    std::shared_ptr<accounts::AccountSession> retained_session;
};

struct PreparedAccountWork;

class PreparedAccountSession final : public QObject {
public:
    ~PreparedAccountSession() override;
    [[nodiscard]] const std::shared_ptr<backend::ChatBackend>& provider() const;
    [[nodiscard]] const backend::LoginResult& authentication() const;
    [[nodiscard]] const backend::SyncResult& synchronization() const;
    [[nodiscard]] const backend::DraftListResult& drafts() const;
    [[nodiscard]] const AccountConnection& connection() const;
    [[nodiscard]] const std::string& identifier() const;
    [[nodiscard]] bool can_activate() const;
    void accept(backend::ChatBackend::PushHandler forward);

private:
    friend class SecondarySignInController;
    PreparedAccountSession(AccountSignInRequest request, std::shared_ptr<backend::ChatBackend> provider,
                           std::shared_ptr<std::atomic<unsigned>> cleanups,
                           std::shared_ptr<std::atomic<unsigned>> cleanup_errors);
    void receive(const std::string& type, const std::string& envelope);
    async::QtRequestContext pushes_;
    std::shared_ptr<PreparedAccountWork> work_;
    AccountConnection connection_;
    std::string identifier_;
    backend::LoginResult authentication_;
    backend::SyncResult synchronization_;
    backend::DraftListResult drafts_;
    backend::ChatBackend::PushHandler forward_;
    std::vector<std::pair<std::string, std::string>> buffered_;
    std::size_t buffered_bytes_ = 0;
    bool overflow_ = false;
};

struct SecondarySignInUi {
    std::function<bool()> current;
    std::function<void(const AccountSignInProgress&)> changed;
    std::function<void(std::unique_ptr<PreparedAccountSession>)> ready;
};

class SecondarySignInController final : public QObject {
public:
    explicit SecondarySignInController(QObject* parent = nullptr);
    ~SecondarySignInController() override;
    void sign_in(AccountSignInRequest request, SecondarySignInUi ui);
    void cancel();
    [[nodiscard]] unsigned pending() const;
    [[nodiscard]] unsigned cleanup_errors() const;
    [[nodiscard]] const AccountSignInProgress& progress() const;

private:
    void publish();
    async::QtRequestContext requests_;
    std::unique_ptr<PreparedAccountSession> candidate_;
    SecondarySignInUi ui_;
    AccountSignInProgress progress_;
    std::shared_ptr<std::atomic<unsigned>> cleanups_;
    std::shared_ptr<std::atomic<unsigned>> cleanup_errors_;
};
struct AccountSignOutProgress {
    bool working = false;
    bool ended = false;
    std::string error_code;
    QString error;
};

struct AccountSignOutUi {
    std::function<bool()> current;
    std::function<void(const AccountSignOutProgress&)> changed;
    std::function<void()> ended;
    std::function<void()> settled;
};

struct AccountSignOutWork;

class AccountSignOutController final : public QObject {
public:
    explicit AccountSignOutController(QObject* parent = nullptr);
    ~AccountSignOutController() override;
    void sign_out(std::shared_ptr<backend::ChatBackend> provider, AccountConnection connection, AccountSignOutUi ui);
    void cancel();
    [[nodiscard]] const AccountSignOutProgress& progress() const;
    [[nodiscard]] unsigned pending() const;

private:
    async::QtRequestContext requests_;
    std::shared_ptr<AccountSignOutWork> active_;
    AccountSignOutProgress progress_;
    AccountSignOutUi ui_;
};
} // namespace telegram_like::client::app_desktop
