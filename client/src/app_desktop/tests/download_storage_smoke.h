#pragma once
#include <QString>
#include <functional>
#include <memory>
class QProgressBar;
namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::app_desktop {
class DesktopChatStore;
struct DownloadStorageSmokeActions {
    QString output;
    QProgressBar* progress = nullptr;
    std::function<void()> refresh, invalidate, restoreOwner, retireTemporary, forgetLocal;
    std::function<bool()> pending;
    std::function<void(QString)> ordinary, saveAs;
    std::function<void(QString, QString)> setLocations;
    std::function<void(std::function<QString(QString)>)> setPicker;
    std::function<QString()> status, temporary, owner;
};
void run_download_storage_smoke(const std::shared_ptr<backend::ChatBackend>&, const DesktopChatStore&,
                                const DownloadStorageSmokeActions&);
} // namespace telegram_like::client::app_desktop
