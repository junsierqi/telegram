#pragma once

#include <QString>
#include <QJsonObject>
#include <QStringList>
#include <functional>

class QWidget;
namespace telegram_like::client::chat {
class ChatStore;
}
namespace telegram_like::client::app_desktop {
class SavedGroupsController;
struct SavedGroupsSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<void()> open_info;
    std::function<void()> toggle_theme;
    std::function<void()> restore_saved;
    std::function<void()> invalidate_context;
    std::function<QStringList()> sync_cursors;
    SavedGroupsController* controller = nullptr;
    std::function<QJsonObject()> media_state;
    std::function<QJsonObject()> audio_state;
    std::function<void(std::function<QString(QString)>)> set_save_picker;
    std::function<const telegram_like::client::chat::ChatStore&()> store;
};
void verify_saved_groups(const SavedGroupsSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
