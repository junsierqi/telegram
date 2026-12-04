#pragma once

#include "backend/chat_backend.h"

#include <QByteArray>
#include <QString>
#include <functional>
#include <memory>

class QWidget;
namespace telegram_like::client::app_desktop {
struct ScheduledSnapshotSmokeActions {
    QWidget* window = nullptr;
    QString evidence;
    std::string host;
    unsigned short port = 0;
    QByteArray video;
    std::function<void(std::shared_ptr<backend::ChatBackend>)> bind_provider;
    std::function<void(const QString&, bool, const QString&)> send_file;
    std::function<qint64()> set_tomorrow;
    std::function<bool()> submit_silent;
    std::function<void()> refresh;
    std::function<bool()> read_pending;
    std::function<bool()> snapshot_ready;
    std::function<bool()> uploads_idle;
    std::function<bool()> queue_visible;
    std::function<void()> open_queue;
    std::function<bool()> queue_active;
    std::function<bool(const std::string&)> select_message;
    std::function<void()> send_now;
    std::function<void()> leave_queue;
};
void verify_scheduled_snapshot(const ScheduledSnapshotSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
