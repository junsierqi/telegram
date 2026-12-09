#pragma once

#include "backend/chat_backend.h"

#include <QObject>
#include <cstdint>
#include <functional>
#include <optional>

namespace telegram_like::client::app_desktop {

struct CallAuthorizationOptions {
    std::shared_ptr<backend::ChatBackend> provider;
    std::function<bool()> account_valid;
};

struct CallAuthorizationState {
    bool loaded = false;
    bool calls_disabled = true;
    bool pending = false;
    std::string error_code;
    std::string error_message;
};

class CallAuthorizationController final : public QObject {
    Q_OBJECT

public:
    explicit CallAuthorizationController(CallAuthorizationOptions options, QObject* parent = nullptr);
    const CallAuthorizationState& state() const noexcept;
    bool accepts_calls() const;
    void refresh();
    void set_calls_disabled(bool disabled);

signals:
    void state_changed();

private:
    bool account_valid() const;
    void request(std::optional<bool> disabled);

    CallAuthorizationOptions options_;
    std::string actor_;
    std::string session_;
    CallAuthorizationState state_;
    std::uint64_t operation_ = 0;
};

} // namespace telegram_like::client::app_desktop
