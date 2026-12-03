#pragma once

#include "backend/backend_models.h"
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace telegram_like::client::notifications {

// Plain C++ reconciliation shared by all frontends. Authentication belongs to
// the service/parser and receiver scope; this class owns only event versions.
class NotificationActivityState final {
public:
    using Key = std::tuple<std::string, std::string, backend::NotificationActivityKind, std::string>;

    void reset();
    void begin_refresh();
    void append_snapshot(const backend::NotificationActivityPage& page);
    void finish_refresh();
    void fail_refresh();
    [[nodiscard]] std::vector<backend::NotificationActivity> apply_live(const backend::NotificationActivityPage& page,
                                                                        bool allow_alerts = true);
    // A targeted policy check runs after snapshot synchronization, immediately
    // before presentation. It may refresh policy at the same data version.
    bool apply_verified(const backend::NotificationActivityPage& page);
    void forget_event(const std::string& event_id);
    void forget_target(const std::string& conversation_id, const std::string& message_id);
    [[nodiscard]] const backend::NotificationActivity* find(const std::string& event_id) const;
    [[nodiscard]] std::vector<backend::NotificationActivity> unread() const;
    [[nodiscard]] bool refreshing() const;

private:
    using Records = std::map<Key, backend::NotificationActivity>;
    [[nodiscard]] static Key key(const backend::NotificationActivity& activity);
    bool merge(Records& destination, const backend::NotificationActivity& activity);

    Records records_;
    Records snapshot_;
    Records live_during_refresh_;
    std::set<std::string> observed_ids_;
    std::set<std::pair<std::string, std::string>> removed_targets_;
    bool refreshing_ = false;
};

} // namespace telegram_like::client::notifications
