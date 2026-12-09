#pragma once

#include "app_desktop/desktop_chat_store.h"
#include "backend/chat_backend.h"

#include <QString>
#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {
class BubbleListView;

struct PinnedMessagesSmokeActions {
    QWidget* host = nullptr;
    QWidget* bar = nullptr;
    BubbleListView* messages = nullptr;
    QString output;
    std::string conversation;
    std::shared_ptr<backend::ChatBackend> provider;
    std::function<void(bool)> refresh;
    std::function<void()> show_list;
    std::function<QDialog*(const std::string&)> pin;
    std::function<DesktopConversation()> current;
    std::function<QString()> focused;
    std::function<void()> close;
    std::function<void()> pin_newer;
    std::function<bool()> media_ready;
    std::function<bool()> audio_playing;
};

void verify_pinned_messages(const PinnedMessagesSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
