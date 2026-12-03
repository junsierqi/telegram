#pragma once

#include <QStringList>

#include <functional>

class QDialog;
class QPushButton;
class QWidget;

namespace telegram_like::client::app_desktop {
struct MessageDeletionSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::function<QDialog*(const QStringList&, bool)> open;
    std::function<QPushButton*(QDialog*, bool)> button;
    std::function<bool(const QString&)> visible;
    std::function<bool()> idle;
    std::function<QStringList()> selection;
    std::function<void(const QString&)> set_draft;
    std::function<QString()> draft;
    std::function<void(int)> timeout;
    std::function<bool(bool)> synchronize;
    std::function<void()> invalidate;
    std::function<bool()> context_unchanged;
};

void verify_message_deletion(const MessageDeletionSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
