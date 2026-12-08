#pragma once

#include "backend/chat_backend.h"

#include <QString>

#include <functional>

class QDialog;
class QToolButton;

namespace telegram_like::client::app_desktop {

struct ConversationCallsSmokeActions {
    std::shared_ptr<backend::ChatBackend> provider;
    QString output;
    std::function<QDialog*()> open;
    std::function<void(const std::string&)> select;
    std::function<std::string()> selected;
    std::function<QToolButton*()> header;
    std::function<void()> invalidate;
    std::function<void()> restore;
};

void verify_conversation_calls(const ConversationCallsSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
