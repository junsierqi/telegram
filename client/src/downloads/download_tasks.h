#pragma once
#include <QMap>
#include <QString>
#include <QVector>
#include <optional>
#include <stop_token>
namespace telegram_like::client::downloads {
// Transient client requests, never completed-file records or server authority.
struct DownloadTask {
    QString id, owner, peer, attachment, name;
    qint64 started_ms = 0;
    bool cancelled = false;
    qint64 received_bytes = 0, total_bytes = -1;
    bool ordinary = false;
};
class DownloadTasks {
public:
    QString begin(QString owner, QString peer, QString attachment, QString name, qint64 started_ms,
                  bool ordinary = false);
    std::optional<DownloadTask> ordinary_task(const QString& owner, const QString& peer,
                                              const QString& attachment) const;
    void cancel_owner(const QString& owner);
    QVector<DownloadTask> active(const QString& owner) const;
    std::optional<DownloadTask> task(const QString& id, const QString& owner) const;
    bool mayCommit(const QString& id, const QString& owner) const;
    bool cancel(const QString& id, const QString& owner);
    bool finish(const QString& id, const QString& owner);
    std::stop_source stop_source(const QString& id, const QString& owner) const;
    bool update_progress(const QString& id, const QString& owner, qint64 received, qint64 total);
    void cancel_all();

private:
    quint64 next_ = 0;
    QMap<QString, DownloadTask> tasks_;
    QMap<QString, std::stop_source> stops_;
};
} // namespace telegram_like::client::downloads
