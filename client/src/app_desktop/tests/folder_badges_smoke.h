#pragma once

#include "app_desktop/folders/native_folder_tab.h"
#include "backend/chat_backend.h"
#include <functional>
#include <memory>

class QDialog;

namespace telegram_like::client::app_desktop {

class DesktopChatStore;

struct FolderBadgesSmokeActions {
    QWidget* window = nullptr;
    QString output;
    std::shared_ptr<backend::ChatBackend> provider;
    std::shared_ptr<backend::ChatBackend> sender;
    std::function<void()> refresh, notifications, cover, close, invalidate, restore_owner;
    std::function<void(const QString&)> select_conversation;
    std::function<QDialog*()> active;
    std::function<NativeFolderTab*(const QString&)> tab;
    std::function<QString()> selected_folder;
    std::function<int()> visible_conversations;
    std::function<desktop_assets::UnreadBadgeState()> tray_state;
};

void verify_folder_badges(const DesktopChatStore& store, const FolderBadgesSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
