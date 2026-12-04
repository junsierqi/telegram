#pragma once

#include <QString>
#include <functional>
#include <string>

class QWidget;
class QDialog;

namespace telegram_like::client::app_desktop {
struct AccountRecoverySmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<void()> primary_sign_in;
    std::function<void()> restore;
    std::function<void()> open_add_account;
    std::function<QWidget*()> open_drawer;
    std::function<QDialog*()> login;
    std::function<std::string()> current_user;
    std::function<bool()> logged_in;
    std::function<void()> sign_out;
    std::function<void()> lock_fixture;
};

void verify_account_recovery(const AccountRecoverySmokeActions& actions);
} // namespace telegram_like::client::app_desktop
