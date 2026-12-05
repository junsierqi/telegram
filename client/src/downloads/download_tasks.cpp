#include "downloads/download_tasks.h"
#include <algorithm>
#include <limits>
#include <utility>
namespace telegram_like::client::downloads {
QString DownloadTasks::begin(QString owner, QString peer, QString attachment, QString name, qint64 started,
                             bool ordinary) {
    if (owner.isEmpty() || attachment.isEmpty() || name.isEmpty() || started < 0 ||
        next_ == std::numeric_limits<quint64>::max()) {
        return {};
    }
    const auto id = QString::number(++next_);
    DownloadTask value{id, std::move(owner), std::move(peer), std::move(attachment), std::move(name), started};
    value.ordinary = ordinary;
    tasks_.insert(id, std::move(value));
    stops_.insert(id, std::stop_source());
    return id;
}
std::optional<DownloadTask> DownloadTasks::ordinary_task(const QString& owner, const QString& peer,
                                                         const QString& attachment) const {
    for (const auto& value : tasks_) {
        if (value.owner == owner && value.peer == peer && value.attachment == attachment && value.ordinary &&
            !value.cancelled) {
            return value;
        }
    }
    return {};
}
void DownloadTasks::cancel_owner(const QString& owner) {
    for (auto& value : tasks_) {
        if (value.owner == owner && !value.cancelled) {
            value.cancelled = true;
            stops_[value.id].request_stop();
        }
    }
}
std::optional<DownloadTask> DownloadTasks::task(const QString& id, const QString& owner) const {
    const auto i = tasks_.constFind(id);
    if (i == tasks_.cend() || i->owner != owner) {
        return {};
    }
    return *i;
}
QVector<DownloadTask> DownloadTasks::active(const QString& owner) const {
    QVector<DownloadTask> result;
    for (const auto& task : tasks_) {
        if (task.owner == owner && !task.cancelled) {
            result.push_back(task);
        }
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return a.started_ms != b.started_ms ? a.started_ms > b.started_ms : a.id.toULongLong() > b.id.toULongLong();
    });
    return result;
}
bool DownloadTasks::mayCommit(const QString& id, const QString& owner) const {
    const auto value = task(id, owner);
    return value && !value->cancelled;
}
bool DownloadTasks::cancel(const QString& id, const QString& owner) {
    if (!mayCommit(id, owner)) {
        return false;
    }
    tasks_[id].cancelled = true;
    stops_[id].request_stop();
    return true;
}

std::stop_source DownloadTasks::stop_source(const QString& id, const QString& owner) const {
    return task(id, owner) ? stops_.value(id) : std::stop_source(std::nostopstate);
}
bool DownloadTasks::update_progress(const QString& id, const QString& owner, qint64 received, qint64 total) {
    if (!mayCommit(id, owner) || received < 0 || total < received) {
        return false;
    }
    auto& value = tasks_[id];
    if (received < value.received_bytes || (value.total_bytes >= 0 && value.total_bytes != total)) {
        return false;
    }
    value.received_bytes = received;
    value.total_bytes = total;
    return true;
}
void DownloadTasks::cancel_all() {
    for (auto& value : tasks_) {
        value.cancelled = true;
        stops_[value.id].request_stop();
    }
}
bool DownloadTasks::finish(const QString& id, const QString& owner) {
    if (!task(id, owner)) {
        return false;
    }
    tasks_.remove(id);
    stops_.remove(id);
    return true;
}
} // namespace telegram_like::client::downloads
