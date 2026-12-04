#pragma once

#include <QString>
#include <functional>
#include <string>

class QWidget;
class QDialog;

namespace telegram_like::client::chat {
class ChatStore;
}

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
    std::function<const chat::ChatStore&()> cached_store;
    std::function<QString()> cache_path;
    std::function<void(const QString&)> open_cached_conversation;
    std::function<void(const QString&, const QString&)> send_cached_text;
};

void verify_account_recovery(const AccountRecoverySmokeActions& actions);
} // namespace telegram_like::client::app_desktop
