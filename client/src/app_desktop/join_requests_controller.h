#pragma once

#include "backend/chat_backend.h"

#include <QObject>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace telegram_like::client::app_desktop {

struct NativeJoinRequestsState {
    std::vector<backend::ConversationJoinRequest> entries;
    std::string error_code;
    std::string pending_user_id;
    std::uint64_t revision = 0;
    bool loaded = false;
    bool loading = false;
    bool busy = false;
    bool permission_denied = false;
};

class NativeJoinRequestsController final : public QObject {
public:
    NativeJoinRequestsController(QObject* parent, std::shared_ptr<backend::ChatBackend> provider,
        std::string conversation_id, std::uint64_t context_generation,
        std::function<bool()> context_valid, std::function<void()> changed,
        std::function<void(bool)> resolved);

    [[nodiscard]] const NativeJoinRequestsState& state() const noexcept;
    [[nodiscard]] bool matches(const std::shared_ptr<backend::ChatBackend>& provider,
        const std::string& conversation_id, std::uint64_t context_generation) const;
    [[nodiscard]] bool active() const;
    void ensure_loaded();
    void refresh();
    [[nodiscard]] bool resolve(const std::string& user_id, bool approved);
    void retire();

private:
    struct Decision {
        std::string user_id;
        bool approved = false;
    };

    [[nodiscard]] bool current() const;
    void notify_changed();
    void begin_read();
    void finish_read(std::uint64_t operation, backend::ConversationJoinRequestsResult result);
    void begin_decision();
    void finish_decision(std::uint64_t operation, Decision decision, backend::AckResult result);
    void clear_pending();

    std::shared_ptr<backend::ChatBackend> provider_;
    std::string conversation_id_;
    std::string actor_;
    std::string session_;
    std::uint64_t context_generation_ = 0;
    std::uint64_t operation_ = 0;
    std::function<bool()> context_valid_;
    std::function<void()> changed_;
    std::function<void(bool)> resolved_;
    NativeJoinRequestsState state_;
    std::optional<Decision> pending_;
    QTimer refresh_timer_;
    bool reading_ = false;
    bool refresh_requested_ = false;
    bool retired_ = false;
};

} // namespace telegram_like::client::app_desktop
