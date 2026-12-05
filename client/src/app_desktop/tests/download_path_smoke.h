#pragma once
#include "app_desktop/settings/native_download_path_pane.h"
#include <functional>
class QDialog;
namespace telegram_like::client::app_desktop {
struct DownloadPathSmokeActions {
    QWidget* window = nullptr;
    QString output;
    std::function<void()> openAdvanced, openChooser, openSearch, close, invalidate;
    std::function<QDialog*()> active;
    std::function<void(std::function<void(QString, NativeDownloadPathPane::FolderResult)>)> setPicker;
};
void run_download_path_smoke(const DownloadPathSmokeActions&);
} // namespace telegram_like::client::app_desktop
