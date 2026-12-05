#pragma once
#include <QImage>
#include <QString>
#include <functional>
#include <memory>
class QWidget;
namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::app_desktop {
class DesktopChatStore;
struct ViewerDownloadSmokeActions {
    QString output;
    std::function<void()> refresh, invalidate, restoreOwner, retireTemporary;
    std::function<void(QString, QString)> setLocations;
    std::function<void(std::function<QString(QString)>)> setPicker;
    std::function<void(std::function<bool(const QString&)>)> setFolder;
    std::function<QWidget*(QString)> openAttachment;
    std::function<QWidget*(bool, QImage)> openProfile;
    std::function<QImage(QWidget*)> image;
    std::function<QString(QWidget*)> itemId;
    std::function<std::function<void()>(QWidget*, bool)> command;
    std::function<void(QWidget*, QImage)> replaceImage;
    std::function<bool(QWidget*)> streaming;
    std::function<QString()> temporary;
    std::function<bool()> pending;
};
void run_viewer_download_smoke(const std::shared_ptr<backend::ChatBackend>&, const DesktopChatStore&,
                               const ViewerDownloadSmokeActions&);
} // namespace telegram_like::client::app_desktop
