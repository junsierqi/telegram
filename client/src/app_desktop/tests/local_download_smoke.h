#pragma once
#include "downloads/local_download_index.h"
#include "downloads/file_launch_policy.h"
#include <functional>
#include <memory>
class QDialog;
namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::app_desktop {
class DesktopChatStore;
class BubbleListView;
struct LocalDownloadSmokeActions {
    QString output;
    BubbleListView* view = nullptr;
    std::function<void()> refresh, reload, invalidate, restoreOwner, close;
    std::function<void(QString)> click, saveAs, setIndex;
    std::function<void(QString, QString)> setLocations;
    std::function<void(std::function<QString(QString)>)> setPicker;
    std::function<void(std::function<bool(downloads::FileOpenAction, QString)>)> setOpen;
    std::function<std::optional<downloads::LocalDownload>(QString)> lookup;
    std::function<bool()> pending;
    std::function<QString()> toast;
    std::function<QDialog*()> active;
};
void run_local_download_smoke(const std::shared_ptr<backend::ChatBackend>&, const DesktopChatStore&,
                              const LocalDownloadSmokeActions&);
} // namespace telegram_like::client::app_desktop
