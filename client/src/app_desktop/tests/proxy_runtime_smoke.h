#pragma once

#include "backend/chat_backend.h"

#include <QString>
#include <functional>
#include <memory>

class QWidget;
namespace telegram_like::client::chat { class ChatStore; }

namespace telegram_like::client::app_desktop {
struct ProxyRuntimeSmokeActions {
    QWidget* window = nullptr;
    QString evidence;
    std::string host;
    unsigned short port = 0;
    std::function<std::shared_ptr<backend::ChatBackend>()> provider;
    std::function<void()> open_settings;
    std::function<void()> open_editor;
    std::function<QString()> composer_text;
    std::function<void(const QString&)> set_composer_text;
    std::function<void()> send_message;
    std::function<const chat::ChatStore&()> store;
};

void verify_proxy_runtime(const ProxyRuntimeSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
