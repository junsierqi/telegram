#pragma once

#include <QString>
#include <functional>
#include <string>

class QWidget;
class QMenu;
namespace telegram_like::client::chat {
class ChatStore;
}

namespace telegram_like::client::app_desktop {
struct TextOutboxSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<void()> primary_sign_in;
    std::function<void()> restore;
    std::function<bool()> logged_in;
    std::function<const chat::ChatStore&()> store;
    std::function<QString()> cache_path;
    std::function<void(bool)> send;
    std::function<void(bool)> send_media;
    std::function<bool()> media_ready;
    std::function<bool()> media_sheet_kept;
    std::function<void()> disconnect_provider;
    std::function<QString()> composer_text;
    std::function<QMenu*(const std::string&)> open_menu;
};
void verify_text_outbox(const TextOutboxSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
