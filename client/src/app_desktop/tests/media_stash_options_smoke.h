#pragma once
#include "backend/message_send_options.h"
#include <QByteArray>
#include <QString>
#include <functional>
#include <memory>
#include <optional>
#include <vector>
class QWidget;
class QMenu;
class QDialog;
namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::app_desktop {
struct MediaStashFixtureFile {
    QString name;
    QByteArray bytes;
    QString caption;
    bool silent = false;
    qint64 scheduled = 0;
};
struct MediaStashSmokeState {
    bool exists = false, sending = false;
    QString name, caption;
    QByteArray bytes;
    backend::MessageSendOptions options;
};
struct MediaStashSmokeActions {
    QWidget* window = nullptr;
    QString output, peer, reply;
    std::function<void(std::vector<MediaStashFixtureFile>, QString, QString)> seed;
    std::function<QMenu*()> menu;
    std::function<QDialog*()> dialog;
    std::function<qint64()> date;
    std::function<void()> submitDate, invalidate, restore, close;
    std::function<void(bool)> capability;
    std::function<void(QByteArray)> repairPayload;
    std::function<bool()> busy;
    std::function<QString()> composer, toast;
    std::function<MediaStashSmokeState()> state;
    std::function<std::optional<backend::MessageSendOptions>()> pendingOptions;
};
void run_media_stash_options_smoke(const std::shared_ptr<backend::ChatBackend>&, const MediaStashSmokeActions&);
} // namespace telegram_like::client::app_desktop
