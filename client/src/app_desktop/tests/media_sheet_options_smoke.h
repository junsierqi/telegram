#pragma once
#include "backend/message_send_options.h"
#include <QByteArray>
#include <QString>
#include <functional>
#include <memory>
#include <optional>
class QWidget;
class QMenu;
class QDialog;
namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::app_desktop {
struct MediaSheetSmokeActions {
    QWidget* window = nullptr;
    QString output, peer, reply;
    std::function<QDialog*(QByteArray, QString, QString)> open;
    std::function<QMenu*()> menu;
    std::function<QDialog*()> sheet, dateDialog;
    std::function<qint64()> date;
    std::function<void()> submitDate, close, invalidate, restore;
    std::function<void(bool)> capability;
    std::function<bool()> busy;
    std::function<QString()> composer, caption;
    std::function<QByteArray()> payload;
    std::function<void(QString)> setComposer;
    std::function<std::optional<backend::MessageSendOptions>()> pendingOptions;
};
void run_media_sheet_options_smoke(const std::shared_ptr<backend::ChatBackend>&, const MediaSheetSmokeActions&);
} // namespace telegram_like::client::app_desktop
