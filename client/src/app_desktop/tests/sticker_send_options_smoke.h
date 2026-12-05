#pragma once
#include "backend/message_send_options.h"
#include <QString>
#include <functional>
#include <memory>
#include <optional>
class QWidget;
class QDialog;
namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::app_desktop {
struct StickerSendSmokeActions {
    QWidget* window = nullptr;
    QString output, peer, reply;
    std::function<QWidget*(QString, QString)> open;
    std::function<QDialog*()> dateDialog;
    std::function<qint64()> date;
    std::function<void()> submitDate, close, invalidate, restore, refresh;
    std::function<bool()> busy;
    std::function<void(bool)> capability;
    std::function<void(QString)> setComposer;
    std::function<QString()> composer, replyTarget;
    std::function<std::optional<backend::MessageSendOptions>()> pendingOptions;
};
void run_sticker_send_options_smoke(const std::shared_ptr<backend::ChatBackend>&, const StickerSendSmokeActions&);
} // namespace telegram_like::client::app_desktop
