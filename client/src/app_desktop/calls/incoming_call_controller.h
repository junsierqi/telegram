#pragma once

#include "backend/chat_backend.h"

#include <QObject>
#include <optional>

namespace telegram_like::client::app_desktop {

struct IncomingCallOptions {
    std::shared_ptr<backend::ChatBackend> provider;
    std::string actor_user_id;
    std::function<bool()> account_valid;
    std::function<std::string()> outgoing_request_id;
};

class IncomingCallController final : public QObject {
public:
    explicit IncomingCallController(IncomingCallOptions options, QObject* parent = nullptr);
    ~IncomingCallController() override;

    void observe(backend::CallStateResult state);
    std::optional<backend::CallStateResult> latest_state(const std::string& id) const;
    std::function<void(const backend::CallStateResult&)> changed;
    std::function<void(const std::string&)> unavailable;

private:
    struct State;
    std::unique_ptr<State> state_;
    void refresh();
};

} // namespace telegram_like::client::app_desktop
