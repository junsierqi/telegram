#pragma once

#include "downloads/download_tasks.h"
#include "downloads/local_download_index.h"

#include <QObject>
#include <QPointer>
#include <functional>
#include <memory>
#include <vector>

namespace telegram_like::client::downloads {
// One frontend owner shares this with its views. All operations/notifications
// run on the frontend thread; the registry is not service permission state.
class DownloadRegistry final {
public:
    explicit DownloadRegistry(QString metadata_path);
    DownloadRegistry(const DownloadRegistry&) = delete;
    DownloadRegistry& operator=(const DownloadRegistry&) = delete;
    DownloadTasks& tasks();
    std::shared_ptr<LocalDownloadIndex> index() const;
    void observe(QObject* context, std::function<void()> changed);
    void notify();

private:
    struct Observer {
        QPointer<QObject> context;
        std::function<void()> changed;
    };
    DownloadTasks tasks_;
    std::shared_ptr<LocalDownloadIndex> index_;
    std::vector<Observer> observers_;
};
} // namespace telegram_like::client::downloads
