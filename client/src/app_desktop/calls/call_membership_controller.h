#pragma once

#include "backend/chat_backend.h"

#include <QObject>

namespace telegram_like::client::app_desktop {

struct CallMembershipOptions {
    std::shared_ptr<backend::ChatBackend> provider;
    std::string call_id;
    int timeout_ms = 0;
    std::function<bool()> account_valid;
    std::function<void(backend::CallStateResult)> renewed;
    std::function<void(std::string)> lost;
};

class CallMembershipController final : public QObject {
public:
    explicit CallMembershipController(CallMembershipOptions options, QObject* parent = nullptr);
    ~CallMembershipController() override;

private:
    struct State;
    std::unique_ptr<State> state_;
    void refresh();
};

} // namespace telegram_like::client::app_desktop
