#pragma once
#include <QMap>
#include <QString>
#include <QVector>
#include <optional>
namespace telegram_like::client::downloads {
// Transient client requests, never completed-file records or server authority.
struct DownloadTask {
    QString id,owner,peer,attachment,name;
    qint64 started_ms=0;
    bool cancelled=false;
};
class DownloadTasks {
public:
    QString begin(QString owner,QString peer,QString attachment,QString name,qint64 started_ms);
    QVector<DownloadTask> active(const QString& owner) const;
    std::optional<DownloadTask> task(const QString& id,const QString& owner) const;
    bool mayCommit(const QString& id,const QString& owner) const;
    bool cancel(const QString& id,const QString& owner);
    bool finish(const QString& id,const QString& owner);
private:
    quint64 next_=0;
    QMap<QString,DownloadTask> tasks_;
};
}
