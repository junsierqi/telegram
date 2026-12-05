#pragma once
#include "downloads/download_history.h"
#include "downloads/file_launch_policy.h"
#include <QImage>
#include <functional>
#include <memory>
class QDialog;
class QWidget;
namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::app_desktop {
class DesktopChatStore;
class NativeDownloadsPane;
struct DownloadHistorySmokeActions {
    QString output;
    std::function<void()> advanced, manager, search, close, refresh, invalidate, restoreOwner, reload;
    std::function<QDialog*()> active;
    std::function<NativeDownloadsPane*()> pane;
    std::function<void(QString)> ordinary, setIndex;
    std::function<void(QString, QString)> saveAs, setLocations;
    std::function<void(std::function<QString(QString)>)> setPicker;
    std::function<void(std::function<bool(downloads::FileOpenAction, QString)>)> setOpen;
    std::function<void(std::function<bool(QString)>)> setFolder;
    std::function<bool()> pending;
    std::function<QString()> toast;
    std::function<QWidget*(QImage)> profile;
    std::function<bool(QString, QString)> generated;
    std::function<bool(QString)> foreign;
};
void run_download_history_smoke(const std::shared_ptr<backend::ChatBackend>&, const DesktopChatStore&,
                                const DownloadHistorySmokeActions&);
} // namespace telegram_like::client::app_desktop
