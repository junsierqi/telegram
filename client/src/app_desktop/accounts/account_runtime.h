#pragma once

#include "app_desktop/accounts/authentication_controller.h"
#include "sync/read_acknowledgement_queue.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QTimer;

namespace telegram_like::client::app_desktop {

class MessageMentionsController;

struct AccountRuntimeView {
    std::string selected_peer;
    std::string cache_file;
    QString cache_owner;
    bool cache_write_blocked = false;
    bool cache_migrated = false;
    QString cache_error;
    bool initial_snapshot_applied = false;
};

enum class AccountRetirement { AccountRemoval, TransportReplacement, CapacityEviction, Shutdown };

class AccountRuntimes;
class AccountRuntime final : public QObject {
public:
    ~AccountRuntime() override;
    const std::shared_ptr<accounts::AccountSession>& session() const noexcept { return session_; }
    const AccountConnection& connection() const noexcept { return connection_; }
    const std::string& identifier() const noexcept { return identifier_; }
    AccountRuntimeView view;
    QPointer<QObject> view_owner;
    std::uint64_t locally_saved_draft_revision = 0;
    bool local_draft_checkpoint = false;
    bool notification_rules_pending = false;
    QElapsedTimer notification_rules_cooldown;
    const QHash<QString, backend::ConversationDraft>& desired_drafts() const noexcept { return desired_drafts_; }
    bool drafts_idle() const noexcept { return !draft_worker_active_ && pending_drafts_.isEmpty(); }
    bool reads_idle() const { return !read_worker_active_ && !reads_.has_pending(); }
    bool transport_idle() const noexcept { return !draft_worker_active_ && !read_worker_active_; }
    MessageMentionsController* mention_reads = nullptr;
    std::function<void()> mention_settled;

private:
    friend class AccountRuntimes;
    AccountRuntime(std::shared_ptr<accounts::AccountSession> session, AccountConnection connection,
                   std::string identifier);
    std::shared_ptr<accounts::AccountSession> session_;
    AccountConnection connection_;
    std::string identifier_;
    std::unique_ptr<PreparedAccountSession> prepared_;
    async::QtRequestContext events_;
    std::uint64_t last_used_ = 0;
    QHash<QString, backend::ConversationDraft> desired_drafts_;
    QHash<QString, chat::LocalDraftState> pending_drafts_;
    bool draft_worker_active_ = false;
    sync::ReadAcknowledgementQueue reads_;
    bool read_worker_active_ = false;
    QTimer* read_retry_timer_ = nullptr;
};

struct RetainedAccountUi {
    std::function<bool()> current;
    std::function<void(const AccountSignInProgress&)> changed;
    std::function<void(AccountActivation)> ready;
};

// Qt marshalling and retained view activation only. The portable session owns
// account data/provider identity; Python still authorizes every operation.
class AccountRuntimes final : public QObject {
public:
    explicit AccountRuntimes(QObject* parent = nullptr);
    ~AccountRuntimes() override;
    std::function<void(std::shared_ptr<AccountRuntime>, const std::string&, const std::string&)> push;
    std::function<void(const QString&, AccountRetirement)> retired;
    std::function<void(std::shared_ptr<AccountRuntime>)> draft_error;
    std::function<bool(std::shared_ptr<AccountRuntime>)> persist_drafts;
    std::function<void(std::shared_ptr<AccountRuntime>)> drafts_settled;
    std::function<void(std::shared_ptr<AccountRuntime>)> read_settled;
    std::function<bool(const QString&)> view_pinned;

    std::shared_ptr<AccountRuntime> adopt(const QString& key, const AccountActivation& activation,
        chat::ChatStore canonical_view, std::unique_ptr<PreparedAccountSession>& prepared);
    // Capacity/pending eligibility only; adopt still validates the incoming binding.
    bool can_adopt(const QString& key) const;
    std::shared_ptr<AccountRuntime> find(const QString& key) const;
    std::shared_ptr<AccountRuntime> find(const std::shared_ptr<backend::ChatBackend>& provider) const;
    std::vector<std::shared_ptr<AccountRuntime>> all() const;
    bool dispatch(const std::shared_ptr<backend::ChatBackend>& provider,
                  const std::string& type, const std::string& envelope);
    void set_active(const QString& key);
    void erase(const QString& key, AccountRetirement reason = AccountRetirement::AccountRemoval);
    void clear(AccountRetirement reason = AccountRetirement::Shutdown);
    bool queue_drafts(const std::shared_ptr<backend::ChatBackend>& provider,
                      const QHash<QString, backend::ConversationDraft>& drafts);
    bool retry_drafts(const std::shared_ptr<backend::ChatBackend>& provider);
    bool queue_read(const std::shared_ptr<backend::ChatBackend>& provider,
                    const std::string& conversation_id, const std::string& message_id);
    bool prepare_activation(const QString& key, RetainedAccountUi ui);
    void cancel_activation();
    bool activating() const noexcept { return activating_; }

private:
    std::optional<QString> admission_eviction(const QString& key) const;
    void receive(const std::shared_ptr<AccountRuntime>& runtime,
                 const std::string& type, const std::string& envelope);
    void drain_drafts(const std::shared_ptr<AccountRuntime>& runtime);
    void drain_reads(const std::shared_ptr<AccountRuntime>& runtime);
    void continue_activation(const QString& key, RetainedAccountUi ui);
    QHash<QString, std::shared_ptr<AccountRuntime>> accounts_;
    QString active_;
    QString activation_target_;
    std::uint64_t sequence_ = 0;
    bool activating_ = false;
    async::QtRequestContext activation_requests_;
};

} // namespace telegram_like::client::app_desktop
