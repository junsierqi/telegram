#pragma once
#include <QString>
#include <functional>
#include <memory>
class QWidget;
class QDialog;
namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::app_desktop {
class NativeDownloadsPane;
struct DownloadTasksSmokeActions {
    QWidget* window = nullptr;
    QString output, peer;
    std::function<QString(QString, QString, QString)> start;
    std::function<QDialog*()> open;
    std::function<NativeDownloadsPane*()> pane;
    std::function<void(QString)> setIndex;
    std::function<void(QString, QString)> setLocations;
    std::function<void()> refresh, close, invalidate, restoreOwner;
    std::function<bool()> pending;
    std::function<int()> savedCount, historyCount;
    std::function<QString()> toast;
};
void run_download_tasks_smoke(const std::shared_ptr<backend::ChatBackend>&, const DownloadTasksSmokeActions&);
} // namespace telegram_like::client::app_desktop
