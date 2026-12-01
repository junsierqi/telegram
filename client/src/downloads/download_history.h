#pragma once
#include "downloads/local_download_index.h"
#include <QStringList>
namespace telegram_like::client::downloads {
struct DownloadHistoryRow {
    QString id, name;
    QStringList search_terms;
    LocalDownload latest;
    QVector<LocalDownload> copies;
    std::optional<LocalDownload> usable;
    bool available = false;
};
QString history_row_id(const LocalDownload&);
QVector<DownloadHistoryRow> history_rows(const LocalDownloadIndex&,const QString& account,const QString& query={});
struct DownloadDeletePlan {
    QVector<LocalDownload> files;
    QString error;
    bool ok() const {return error.isEmpty();}
};
// Capture the copies covered by a confirmation before presenting it.
QVector<LocalDownload> snapshot_history_delete(const LocalDownloadIndex&, const QString& account,
                                              const QStringList& row_ids);
DownloadDeletePlan commit_history_delete(LocalDownloadIndex&, const QString& account,
                                         const QVector<LocalDownload>& confirmed);
// First commit the exact metadata removal. On failure no file operation is
// authorized. The UI schedules small file batches from this immutable plan.
DownloadDeletePlan prepare_history_delete(LocalDownloadIndex&,const QString& account,const QStringList& row_ids);
enum class DownloadFileRemoval { Removed, AlreadyMissing, Changed, Failed };
DownloadFileRemoval remove_recorded_file(const LocalDownload&,const LocalDownloadIndex* current_index=nullptr);
}
