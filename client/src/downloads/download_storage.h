#pragma once
#include <QByteArrayView>
#include <QString>
#include <memory>
class QThread;
namespace telegram_like::client::backend {struct AttachmentFetchResult;}
namespace telegram_like::client::downloads {
enum class SaveIntent {Download,SaveAs};
QString safe_filename(QString);
bool valid_attachment_payload(const QString& requested,const backend::AttachmentFetchResult&);
struct WriteResult {
    QString path,error;
    [[nodiscard]] bool ok()const{return !path.isEmpty()&&error.isEmpty();}
};
// Ordinary downloads exclusively create a new file, with source (2), (3)...
// suffixes. Explicit Save As atomically replaces only the user-selected file.
WriteResult write_download(QString directory,QString filename,QByteArrayView);
WriteResult write_selected(QString path,QByteArrayView);
// Create/write on the worker, hand off once, then commit/discard on the receiver.
// Until commit, an existing selected file is unchanged and no final name exists.
class StagedDownload final {
public:
    StagedDownload(QString directory, QString filename, QString selected_path = {});
    ~StagedDownload();
    StagedDownload(const StagedDownload&) = delete;
    StagedDownload& operator=(const StagedDownload&) = delete;
    bool write(QByteArrayView);
    bool handoff(QThread* receiver);
    WriteResult commit();
    QString error() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
class TemporaryDownloads final {
public:
    TemporaryDownloads();
    ~TemporaryDownloads();
    QString directory(const QString& account_key,const QString& parent);
    // Files survive helper/process shutdown. Only explicit retirement removes
    // a proven owned directory; parent also supports logout after restart.
    bool retire(const QString& account_key,const QString& parent={});
    TemporaryDownloads(const TemporaryDownloads&)=delete;
    TemporaryDownloads& operator=(const TemporaryDownloads&)=delete;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
