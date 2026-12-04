#pragma once

#include <QtGlobal>
#include <QString>
#include <functional>
#include <memory>

class QWidget;
namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::chat {
class ChatStore;
}

namespace telegram_like::client::app_desktop {
struct OwnedConversationsSmokeActions {
    chat::ChatStore* store = nullptr;
    std::shared_ptr<backend::ChatBackend>* provider = nullptr;
    quint64* generation = nullptr;
    bool* logged_in = nullptr;
    QString evidence;
    std::function<QWidget*()> open_drawer;
    std::function<void()> close_drawer;
    std::function<void(bool)> open_list;
    std::function<void()> close_all;
    std::function<void()> render;
};
void verify_owned_conversations(const OwnedConversationsSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
