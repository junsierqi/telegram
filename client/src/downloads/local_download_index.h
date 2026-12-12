#pragma once
#include <QString>
#include <QVector>
#include <optional>
#include <set>

namespace telegram_like::client::downloads {

enum class LocalDownloadOrigin { Attachment, GeneratedFile, PrivateTemplate };
QString download_origin_name(LocalDownloadOrigin origin);
struct LocalDownloadKey {
    QString account, peer, attachment;
    LocalDownloadOrigin origin = LocalDownloadOrigin::Attachment;
    bool operator==(const LocalDownloadKey&) const = default;
};
struct LocalDownloadDetails {
    QString message_id, display_name, mime_type;
    qint64 started_ms = 0; // Zero means unknown, including legacy v1 entries.
    bool operator==(const LocalDownloadDetails&) const = default;
};
struct LocalDownload {
    LocalDownloadKey key;
    QString path;
    qint64 size = 0, modified_ms = 0;
    LocalDownloadDetails details;
    bool operator==(const LocalDownload&) const = default;
};

// Device-local metadata only. Native launchers, UI, network and file deletion
// belong to callers. A document may have multiple saved copies.
class LocalDownloadIndex final {
public:
    explicit LocalDownloadIndex(QString metadata_path);
    bool reload(); // Atomic: invalid input never replaces the current snapshot.
    bool loaded() const { return loaded_; }
    bool writable() const { return loaded_&&writable_; }
    bool contains_location(const QString&) const;
    bool record(const LocalDownloadKey&, const QString& path, LocalDownloadDetails = {});
    bool forget_account(const QString&);
    bool forget_entries(const QVector<LocalDownload>& expected);
    bool restore_entries(const QVector<LocalDownload>& expected);
    std::optional<LocalDownload> find(const LocalDownloadKey&) const;
    const QVector<LocalDownload>& records() const { return records_; }
    static bool valid(const LocalDownload&);
private:
    struct PathLess { bool operator()(const QString&,const QString&) const; };
    void rebuild_paths();
    bool commit(QVector<LocalDownload>);
    QString metadata_path_;
    QVector<LocalDownload> records_;
    bool loaded_ = false;
    bool writable_ = false;
    std::set<QString,PathLess> paths_;
};

}
