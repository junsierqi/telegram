#pragma once
#include "downloads/file_launch_policy.h"
#include <QString>
#include <functional>
class QDialog;
namespace telegram_like::client::app_desktop {
struct FileOpenConfirmationsSmokeActions {
    QString output;
    std::function<void()> privacy, search, settings, close, invalidate, restoreOwner;
    std::function<QDialog*()> active;
    std::function<void(QString, bool, std::function<bool(downloads::FileOpenAction, QString)>)> request;
};
void run_file_open_confirmations_smoke(const FileOpenConfirmationsSmokeActions&);
} // namespace telegram_like::client::app_desktop
