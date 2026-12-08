#pragma once

#include "backend/chat_backend.h"

#include <QObject>

#include <functional>
#include <memory>
#include <optional>

namespace telegram_like::client::app_desktop {

struct ConversationCallsOptions {
    std::shared_ptr<backend::ChatBackend> provider;
    std::function<bool()> account_valid;
    using Replacement = std::function<backend::AckResult()>;
    std::function<Replacement()> prepare_replacement;
    std::function<void(backend::ConversationCallResult)> opened;
    std::function<void(backend::AckResult)> failed;
};

class ConversationCallsController final : public QObject {
public:
    explicit ConversationCallsController(ConversationCallsOptions options, QObject* parent = nullptr);
    ~ConversationCallsController() override;

    bool valid() const;
    void observe(QObject* owner, std::function<void()> changed);
    void refresh();
    void select_conversation(std::string conversation_id);
    void activate(const std::string& conversation_id);
    const backend::ConversationCallsResult& calls() const;
    const std::optional<backend::ConversationCallResult>& selected() const;
    bool loading() const;
    bool activating() const;

private:
    struct State;
    std::unique_ptr<State> state_;
    void notify();
    void refresh_list();
    void refresh_selected();
    void perform_activation(backend::ConversationCallResult target);
};

} // namespace telegram_like::client::app_desktop
