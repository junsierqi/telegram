#pragma once

#include <QObject>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>

namespace telegram_like::client::app_desktop {

struct MessageAnchorCursor {
    bool has_more = false;
    std::string before;
};

enum class MessageAnchorFailure { Unavailable, LoadingFailed, Stalled, BudgetExceeded };

struct MessageAnchorActions {
    // Actions execute on the UI thread; load completion may arrive on any thread.
    // The host owns account/route validity,
    // applies each loaded page, and provides its resulting cursor before done.
    std::function<bool()> valid;
    std::function<bool()> focus;
    std::function<MessageAnchorCursor()> cursor;
    std::function<void(std::function<void(bool)>)> load_page;
    std::function<void(MessageAnchorFailure)> failed;
};

// Desktop navigation ownership only. Protocols and message state remain in the
// shared core; this adapter never fabricates a message or skips history gaps.
class MessageAnchorNavigator final : public QObject {
public:
    explicit MessageAnchorNavigator(QObject* parent = nullptr, std::size_t max_pages = 256);
    void navigate(MessageAnchorActions actions);
    void cancel();
    [[nodiscard]] bool active() const noexcept;

private:
    struct Job {
        MessageAnchorActions actions;
        std::set<std::string> requested_cursors;
        std::size_t pages = 0;
        bool waiting = false;
    };

    void advance(std::uint64_t serial);
    void completed(std::uint64_t serial, std::size_t page, bool ok);
    void fail(MessageAnchorFailure failure);

    std::optional<Job> job_;
    std::uint64_t serial_ = 0;
    std::size_t max_pages_;
};

} // namespace telegram_like::client::app_desktop
