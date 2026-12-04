#pragma once

#include "backend/chat_backend.h"
#include <QString>
#include <functional>
#include <memory>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {
struct AccountSignOutSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<void()> open_settings;
    std::function<QDialog*()> active_dialog;
    std::function<bool()> logged_in;
    std::function<std::shared_ptr<backend::ChatBackend>()> client;
};

void verify_account_sign_out(const AccountSignOutSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
