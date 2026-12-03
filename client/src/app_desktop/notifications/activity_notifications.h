#pragma once

#include "async/qt_request_context.h"
#include "backend/chat_backend.h"
#include "notifications/activity_state.h"
#include <QElapsedTimer>
#include <QPixmap>
#include <QPointer>
#include <QString>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <vector>

class QPushButton;
class QTimer;
class QWidget;

namespace telegram_like::client::app_desktop {

struct ActivityNotificationAccount {
    std::shared_ptr<backend::ChatBackend> provider;
    std::string actor;
    std::uint64_t generation = 0;
    std::function<bool()> current;
};

struct ActivityNotificationPeer {
    bool available = false;
    QString title;
    std::string kind;
    QPixmap avatar;
};

struct ActivityNotificationUi {
    QPointer<QWidget> window;
    std::function<ActivityNotificationPeer(const backend::NotificationActivity&)> peer;
    std::function<bool()> enabled;
    std::function<bool()> show_names;
    std::function<bool()> show_content;
    std::function<bool(const backend::NotificationActivity&)> reading_target;
    std::function<void(const backend::NotificationActivity&)> open_target;
    std::function<void(QWidget*)> show_notice;
    std::function<void()> notices_changed;
    // Optional fixture clock; normal callers use the controller's monotonic timer.
    std::function<long long()> monotonic_ms;
};

class ActivityNotificationController final : public QObject {
public:
    explicit ActivityNotificationController(ActivityNotificationUi ui, QObject* parent = nullptr);
    ~ActivityNotificationController() override;

    void set_account(ActivityNotificationAccount account);
    void reset();
    void refresh();
    void policy_changed();
    void refresh_presentations();
    void handle_push(const std::string& envelope);
    void mark_visible();
    void forget_target(const std::string& conversation_id, const std::string& message_id);
    [[nodiscard]] std::size_t unread_count() const;
    [[nodiscard]] unsigned pending() const;
    [[nodiscard]] int completed_requests() const;
    [[nodiscard]] QString last_error() const;
    [[nodiscard]] std::vector<QPushButton*> notices() const;

private:
    struct Pending {
        backend::NotificationActivity activity;
        long long due_ms = 0;
        int attempts = 0;
        bool existing = false;
    };
    bool current(std::uint64_t epoch) const;
    long long now_ms() const;
    void request_page(const std::string& cursor, std::uint64_t epoch);
    void pump();
    void verify(Pending candidate);
    void read_event(backend::NotificationActivity activity, int attempt = 0);
    void show_event(const backend::NotificationActivity& activity, bool existing);
    void reconcile_views();
    void close_views();
    void publish();

    ActivityNotificationUi ui_;
    ActivityNotificationAccount account_;
    std::string session_;
    async::QtRequestContext requests_;
    notifications::NotificationActivityState state_;
    QElapsedTimer uptime_;
    QTimer* timer_ = nullptr;
    std::map<std::string, Pending> candidates_;
    std::map<std::string, QPointer<QPushButton>> notices_;
    std::map<std::tuple<std::string, std::string, backend::NotificationActivityKind>, long long> shown_;
    std::set<std::string> reads_;
    std::set<std::string> cursors_;
    std::uint64_t epoch_ = 0;
    long long retry_refresh_at_ = -1;
    bool refreshing_ = false;
    bool refresh_wanted_ = false;
    bool verifying_ = false;
    int completed_ = 0;
    QString error_;
};

} // namespace telegram_like::client::app_desktop
