#pragma once

#include "backend/chat_backend.h"
#include "chat/pinned_messages.h"

#include <QObject>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace telegram_like::client::app_desktop {

struct PinnedMessagesContext {
    std::shared_ptr<backend::ChatBackend> provider;
    std::string actor;
    std::string session;
    std::string scope;
    std::string conversation;
    std::uint64_t generation {0};
    std::uint64_t route {0};
    std::uint64_t clear_epoch {0};
    bool operator==(const PinnedMessagesContext&) const = default;
};

class PinnedMessagesController final : public QObject {
public:
    using Context = std::function<PinnedMessagesContext()>;
    PinnedMessagesController(QObject* parent, Context context, std::function<void()> changed);
    void synchronize();
    void set_preview(const backend::MessagePinsResult& result);
    void refresh(std::string around = {}, bool include_anchor = true, std::string search = {},
                 std::string sender = {}, long long around_created_at_ms = 0);
    // Requery the latest requested position, including a pending refresh.
    void refresh_current();
    void load_older();
    void load_newer();
    void clear_all(std::function<void(const backend::MessagePinsClearResult&)> completed);
    [[nodiscard]] bool loading() const { return pending_ || queued_.has_value(); }
    [[nodiscard]] bool clearing() const { return clearing_; }
    [[nodiscard]] const chat::PinnedMessagesState& state() const { return state_; }
    [[nodiscard]] const std::string& error() const { return error_; }

private:
    void pump();
    void page(bool older);
    [[nodiscard]] bool update_context();
    Context context_;
    std::function<void()> changed_;
    PinnedMessagesContext owner_;
    chat::PinnedMessagesState state_;
    std::optional<backend::MessagePinsQuery> queued_;
    backend::MessagePinsQuery refresh_query_;
    std::string error_;
    std::uint64_t epoch_ {0};
    bool pending_ {false};
    bool clearing_ {false};
};

} // namespace telegram_like::client::app_desktop
