#include "downloads/download_registry.h"

#include <algorithm>
#include <utility>

namespace telegram_like::client::downloads {
DownloadRegistry::DownloadRegistry(QString metadata_path)
    : index_(std::make_shared<LocalDownloadIndex>(std::move(metadata_path))) {}
DownloadTasks& DownloadRegistry::tasks() { return tasks_; }
std::shared_ptr<LocalDownloadIndex> DownloadRegistry::index() const { return index_; }
void DownloadRegistry::observe(QObject* context, std::function<void()> changed) {
    std::erase_if(observers_,
                  [context](const Observer& observer) { return !observer.context || observer.context == context; });
    if (context && changed) {
        observers_.push_back({context, std::move(changed)});
    }
}
void DownloadRegistry::notify() {
    std::erase_if(observers_, [](const Observer& observer) { return !observer.context; });
    // A callback may close another view, replace its subscription or cancel a
    // task synchronously. Keep this delivery stable and recheck each lifetime.
    const auto observers = observers_;
    for (const auto& observer : observers) {
        if (observer.context) {
            observer.changed();
        }
    }
}
} // namespace telegram_like::client::downloads
