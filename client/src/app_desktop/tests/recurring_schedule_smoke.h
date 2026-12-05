#pragma once

#include <QString>
#include <QStringList>
#include <functional>
#include <string>

class QWidget;
class QDialog;
class QMenu;
namespace telegram_like::client::chat {
class ChatStore;
}

namespace telegram_like::client::app_desktop {
struct RecurringScheduleSmokeActions {
    QWidget* window = nullptr;
    QString evidence;
    std::string host;
    unsigned short port = 0;
    std::function<const chat::ChatStore&()> store;
    std::function<bool()> premium_ready;
    std::function<void(const QString&, const QString&, bool)> prepare_text;
    std::function<void(const QStringList&, bool)> prepare_files;
    std::function<bool()> stash_text;
    std::function<QMenu*(bool)> open_send_menu;
    std::function<qint64(QDialog*, int)> choose_day;
    std::function<QString()> composer_text;
    std::function<void()> open_queue;
    std::function<void()> leave_queue;
    std::function<bool(const QString&, const QString&)> scheduled_action;
    std::function<void(const QStringList&)> select_messages;
    std::function<void()> clear_selection;
    std::function<int()> file_count;
};
void verify_recurring_schedule(const RecurringScheduleSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
