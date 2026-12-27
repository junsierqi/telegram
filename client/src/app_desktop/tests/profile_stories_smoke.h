#pragma once

#include <QString>
#include <functional>
#include <string>

class QDialog;
class QWidget;
class QMenu;
namespace telegram_like::client::chat {
class ChatStore;
}

namespace telegram_like::client::app_desktop {
struct ProfileStoriesSmokeActions {
    QString evidence;
    std::function<QDialog*()> open_profile;
    QWidget* host = nullptr;
    std::function<QDialog*()> active;
    std::function<QDialog*()> cover;
    std::function<void()> switch_account;
    QWidget* messages = nullptr;
    std::function<void()> open_source_chat;
    std::function<const chat::ChatStore&()> store;
    std::function<QString()> cache_path;
    std::function<QString()> composer_text;
    std::function<QMenu*(const std::string&, const std::string&)> open_message_menu;
};
void verify_profile_stories(const ProfileStoriesSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
