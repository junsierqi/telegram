#pragma once

#include "downloads/download_tasks.h"
#include "downloads/local_download_index.h"

#include <QString>
#include <functional>
#include <memory>

class QObject;
class QWidget;
namespace telegram_like::client::backend {
class ChatBackend;
}
namespace telegram_like::client::app_desktop {
class NativeDownloadsPane;
class BubbleListView;
struct RealDownloadTransferSmokeActions {
    QString output, peer;
    std::shared_ptr<backend::ChatBackend> provider;
    std::function<void()> prepare_views, reopen_archive, retire_owner;
    std::function<QWidget*(bool)> window;
    std::function<BubbleListView*(bool)> timeline;
    std::function<NativeDownloadsPane*(bool)> open;
    std::function<void(bool)> close_manager, close_window;
    std::function<QString(bool, QString, QString, QString)> start;
    std::function<bool()> same_owner;
    std::function<int()> pending, saved_count;
    std::function<QVector<downloads::DownloadTask>()> active;
    std::function<bool(QString, QString)> task_exists;
    std::function<std::shared_ptr<downloads::LocalDownloadIndex>()> index;
    std::function<void(QObject*, std::function<void()>)> observe;
};
void verify_real_download_transfers(const RealDownloadTransferSmokeActions&);
} // namespace telegram_like::client::app_desktop
