#include "downloads/local_download_index.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QHash>
#include <set>
#include <algorithm>

namespace telegram_like::client::downloads {
QString download_origin_name(LocalDownloadOrigin origin) {
    switch (origin) {
    case LocalDownloadOrigin::Attachment: return "attachment";
    case LocalDownloadOrigin::GeneratedFile: return "generated-file";
    case LocalDownloadOrigin::PrivateTemplate: return "private-template";
    }
    return {};
}
namespace {
constexpr qint64 max_file_size = 4000LL * 1024 * 1024;
constexpr qint64 max_metadata_size = 16 * 1024 * 1024;
constexpr qsizetype max_records = 50000;
bool text(const QString& s) { return !s.isEmpty() && !s.contains(QChar(u'\0')); }
bool path(const QString& s) { return text(s) && !s.startsWith(':') && QDir::isAbsolutePath(s); }
bool key(const LocalDownloadKey& k) { return text(k.account) && text(k.peer) && text(k.attachment)
    && !download_origin_name(k.origin).isEmpty(); }
bool details_valid(const LocalDownloadDetails& d) {
    return !d.message_id.contains(QChar(u'\0')) && !d.display_name.contains(QChar(u'\0'))
        && !d.mime_type.contains(QChar(u'\0')) && d.started_ms >= 0;
}
bool same_path(const QString& a, const QString& b) {
#ifdef Q_OS_WIN
    return a.compare(b,Qt::CaseInsensitive)==0;
#else
    return a==b;
#endif
}
bool integer(const QJsonValue& value, qint64& result) {
    if (!value.isString()) return false;
    bool ok = false;
    result = value.toString().toLongLong(&ok);
    return ok && QString::number(result) == value.toString();
}
}

LocalDownloadIndex::LocalDownloadIndex(QString metadata_path)
    : metadata_path_(std::move(metadata_path)) { reload(); }

bool LocalDownloadIndex::PathLess::operator()(const QString& a,const QString& b) const {
#ifdef Q_OS_WIN
    return a.compare(b,Qt::CaseInsensitive)<0;
#else
    return a<b;
#endif
}
void LocalDownloadIndex::rebuild_paths(){paths_.clear();for(const auto& value:records_)paths_.insert(value.path);}
bool LocalDownloadIndex::contains_location(const QString& path)const{return paths_.contains(path);}

bool LocalDownloadIndex::reload() {
    writable_=false;
    if (!path(metadata_path_)) return false;
    QFile file(metadata_path_);
    if (!file.exists()) { records_.clear(); paths_.clear(); loaded_ = true; writable_=true; return true; }
    if (!file.open(QIODevice::ReadOnly) || file.size() > max_metadata_size) return false;
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.read(max_metadata_size + 1), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) return false;
    const auto object = document.object();
    const bool legacy = object.value("version") == QJsonValue(1);
    if ((!legacy && object.value("version") != QJsonValue(2)) || !object.value("files").isArray()) return false;
    const auto files = object.value("files").toArray();
    if (files.size() > max_records) return false;
    QVector<LocalDownload> next;
    for (const auto& value : files) {
        if (!value.isObject()) return false;
        const auto o = value.toObject();
        LocalDownload entry{{o.value("account").toString(), o.value("peer").toString(), o.value("attachment").toString()}, o.value("path").toString()};
        if (!legacy) {
            if (o.value("origin") == QJsonValue("generated-file")) entry.key.origin = LocalDownloadOrigin::GeneratedFile;
            else if (o.value("origin") == QJsonValue("private-template")) entry.key.origin = LocalDownloadOrigin::PrivateTemplate;
            else if (o.value("origin") != QJsonValue("attachment")) return false;
            if (!o.value("message_id").isString() || !o.value("display_name").isString() || !o.value("mime_type").isString()
                || !integer(o.value("started_ms"),entry.details.started_ms)) return false;
            entry.details.message_id=o.value("message_id").toString();
            entry.details.display_name=o.value("display_name").toString();
            entry.details.mime_type=o.value("mime_type").toString();
            if (!details_valid(entry.details) || (entry.key.origin != LocalDownloadOrigin::Attachment && !entry.details.message_id.isEmpty())) return false;
        }
        if (!key(entry.key) || !path(entry.path) || !integer(o.value("size"), entry.size)
            || entry.size < 0 || entry.size > max_file_size || !integer(o.value("modified_ms"), entry.modified_ms)) return false;
        next.push_back(std::move(entry));
    }
    records_ = std::move(next);
    rebuild_paths();
    loaded_ = true;
    writable_=true;
    return true;
}

bool LocalDownloadIndex::valid(const LocalDownload& entry) {
    if (!key(entry.key) || !path(entry.path) || !details_valid(entry.details)
        || (entry.key.origin != LocalDownloadOrigin::Attachment && !entry.details.message_id.isEmpty())) return false;
    const QFileInfo info(entry.path);
    return info.isFile() && info.isReadable() && info.size() >= 0 && info.size() <= max_file_size
        && info.size() == entry.size && info.lastModified().toMSecsSinceEpoch() == entry.modified_ms;
}

std::optional<LocalDownload> LocalDownloadIndex::find(const LocalDownloadKey& wanted) const {
    if (!loaded_ || !key(wanted)) return {};
    for (auto i = records_.crbegin(); i != records_.crend(); ++i)
        if (i->key == wanted && valid(*i)) return *i;
    return {};
}

bool LocalDownloadIndex::record(const LocalDownloadKey& wanted, const QString& filename, LocalDownloadDetails details) {
    if (!writable() || !key(wanted) || !path(filename) || !details_valid(details)
        || (wanted.origin != LocalDownloadOrigin::Attachment && !details.message_id.isEmpty())) return false;
    const QFileInfo info(filename);
    LocalDownload entry{wanted, QDir::cleanPath(info.absoluteFilePath()), info.size(), info.lastModified().toMSecsSinceEpoch()};
    entry.details=std::move(details);
    if (!valid(entry)) return false;
    auto next = records_;
    // Updating the same physical pathname must invalidate any old association,
    // including a different attachment explicitly saved over that pathname.
    next.erase(std::remove_if(next.begin(), next.end(), [&](const auto& old) {
        return same_path(old.path,entry.path);
    }), next.end());
    next.push_back(std::move(entry));
    return commit(std::move(next));
}

bool LocalDownloadIndex::forget_account(const QString& account) {
    if (!writable() || !text(account)) return false;
    auto next = records_;
    next.erase(std::remove_if(next.begin(), next.end(), [&](const auto& value) { return value.key.account == account; }), next.end());
    if (next == records_) return true;
    return commit(std::move(next));
}

bool LocalDownloadIndex::forget_entries(const QVector<LocalDownload>& expected) {
    if (!writable()) return false;
    QHash<QString,QVector<LocalDownload>> targets;
    for(const auto& value:expected)targets[value.path].push_back(value);
    auto next=records_;
    next.erase(std::remove_if(next.begin(),next.end(),[&](const auto& value){const auto found=targets.constFind(value.path);return found!=targets.cend()&&found->contains(value);}),next.end());
    return next==records_ || commit(std::move(next));
}

bool LocalDownloadIndex::restore_entries(const QVector<LocalDownload>& expected) {
    if (!writable()) return false;
    auto next=records_;
    const auto less=[](const QString& a,const QString& b){
#ifdef Q_OS_WIN
        return a.compare(b,Qt::CaseInsensitive)<0;
#else
        return a<b;
#endif
    };
    std::set<QString,decltype(less)> occupied(less);
    for(const auto& value:next)occupied.insert(value.path);
    for (const auto& value:expected) {
        if (!valid(value) || !details_valid(value.details)) continue;
        if (occupied.insert(value.path).second) next.push_back(value);
    }
    return next==records_ || commit(std::move(next));
}

bool LocalDownloadIndex::commit(QVector<LocalDownload> next) {
    if (!path(metadata_path_) || next.size() > max_records) return false;
    QJsonArray files;
    for (const auto& entry : next) files.push_back(QJsonObject{
        {"account", entry.key.account}, {"peer", entry.key.peer}, {"attachment", entry.key.attachment},
        {"path", entry.path}, {"size", QString::number(entry.size)}, {"modified_ms", QString::number(entry.modified_ms)},
        {"origin",download_origin_name(entry.key.origin)},
        {"message_id",entry.details.message_id},{"display_name",entry.details.display_name},
        {"mime_type",entry.details.mime_type},{"started_ms",QString::number(entry.details.started_ms)}});
    const auto bytes = QJsonDocument(QJsonObject{{"version", 2}, {"files", files}}).toJson(QJsonDocument::Compact);
    if (bytes.size() > max_metadata_size || !QDir().mkpath(QFileInfo(metadata_path_).absolutePath())) return false;
    QSaveFile file(metadata_path_);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) return false;
    records_ = std::move(next);
    rebuild_paths();
    return true;
}
}
