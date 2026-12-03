#pragma once

#include "backend/chat_backend.h"

#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

class QDialog;
class QWidget;

namespace telegram_like::client::app_desktop {
class BubbleListView;

struct CallMessageSmokeActions {
    QWidget* host = nullptr;
    BubbleListView* timeline = nullptr;
    QString evidence;
    std::shared_ptr<backend::ChatBackend> provider;
    std::function<QDialog*()> open_calls;
    std::function<QString()> current_call;
    std::function<QString(const QStringList&)> latest_message;
    std::function<void(QDialog*)> confirm_delete;
    std::function<bool()> delete_idle;
};

void verify_call_messages(const CallMessageSmokeActions& actions);
} // namespace telegram_like::client::app_desktop
