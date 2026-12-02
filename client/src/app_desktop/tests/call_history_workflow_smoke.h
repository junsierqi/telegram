#pragma once

#include "backend/chat_backend.h"

#include <QString>

#include <functional>
#include <memory>

class QDialog;

namespace telegram_like::client::app_desktop {

struct CallHistoryWorkflowActions {
    std::shared_ptr<backend::ChatBackend> provider;
    QString output;
    std::function<QDialog*()> open;
    std::function<std::string()> current_call;
    std::function<void()> invalidate;
    std::function<void()> restore;
};

void verify_call_history_workflow(const CallHistoryWorkflowActions& actions);

} // namespace telegram_like::client::app_desktop
