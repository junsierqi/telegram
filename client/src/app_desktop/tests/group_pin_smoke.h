#pragma once

#include "app_desktop/desktop_chat_store.h"
#include "backend/chat_backend.h"

#include <QString>
#include <functional>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {
class BubbleListView;

struct GroupPinSmokeActions {
    QWidget* host = nullptr;
    BubbleListView* messages = nullptr;
    QString output;
    std::shared_ptr<backend::ChatBackend> provider, peer, mirror;
    std::function<QDialog*(bool, const std::string&)> open;
    std::function<QDialog*()> notification_settings;
    std::function<void(const std::string&)> refresh;
    std::function<void()> cover, close, invalidate, restore, close_profile, seed_notifications;
    std::function<QString()> profile_user, sidebar_preview;
    std::function<DesktopConversation()> current;
    std::function<std::optional<bool>(const std::string&)> notification_allowed;
    std::function<bool(const std::string&)> notification_processed;
    std::function<QWidget*()> notification;
};

void verify_group_pin(const GroupPinSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
