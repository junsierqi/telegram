#pragma once

#include "backend/chat_backend.h"
#include <QString>
#include <functional>
#include <memory>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {
struct SecondarySignInSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<QDialog*()> open_secondary;
    std::function<QDialog*()> active_dialog;
    std::function<bool()> current_unchanged;
    std::function<std::string()> current_user;
    std::function<std::shared_ptr<backend::ChatBackend>()> client;
    std::function<void()> invalidate;
    std::function<void()> destroy_controller;
    std::function<unsigned()> pending;
    std::function<unsigned()> cleanup_errors;
    std::function<void(const QString&)> send_text;
    std::function<int()> send_completions;
    std::function<bool(const std::string&)> has_conversation;
    std::function<QDialog*()> cover;
};

void verify_secondary_sign_in(const SecondarySignInSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
