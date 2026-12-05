#include "downloads/download_storage.h"
#include "downloads/download_preferences.h"
#include "backend/backend_models.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QThread>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <limits>
#include <map>

namespace telegram_like::client::downloads {
QString safe_filename(QString name){
    for(auto& ch:name){const auto code=ch.unicode();
        const bool bidi=code==0x061c||code==0x200e||code==0x200f||(code>=0x202a&&code<=0x202e)||(code>=0x2066&&code<=0x2069);
        if(code<32||bidi||QStringLiteral("/\\<>:\"|?*").contains(ch))ch='_';
    }
    if(name.isEmpty()||name.endsWith(' ')||name.endsWith('.'))name+='_';
#ifdef Q_OS_WIN
    if(name.endsWith(".lnk",Qt::CaseInsensitive)||name.endsWith(".scf",Qt::CaseInsensitive))name+=".download";
    const auto extension = name.indexOf('.');
    const auto stem = name.left(extension < 0 ? name.size() : extension).trimmed().toUpper();
    const bool console_or_device = stem == "CON" || stem == "PRN" || stem == "AUX"
        || stem == "NUL" || stem == "CONIN$" || stem == "CONOUT$";
    const bool port = stem.size() == 4 && (stem.startsWith("COM") || stem.startsWith("LPT"))
        && QStringLiteral("123456789\u00b9\u00b2\u00b3").contains(stem.back());
    if (console_or_device || port) name.prepend('_');
#endif
    return name;
}
bool valid_attachment_payload(const QString& requested,const backend::AttachmentFetchResult& value){
    return value.ok&&!requested.isEmpty()&&value.attachment_id==requested.toStdString()&&value.size_bytes>=0
        &&static_cast<unsigned long long>(value.size_bytes)==value.content.size()
        &&value.content.size()<=static_cast<std::size_t>(std::numeric_limits<qsizetype>::max());
}
WriteResult write_download(QString directory,QString filename,QByteArrayView bytes){
    directory=normalized_custom_directory(std::move(directory));
    if(directory.isEmpty()||!QDir().mkpath(directory))return {{},QStringLiteral("The download directory could not be opened.")};
    filename=safe_filename(std::move(filename));const auto dot=filename.lastIndexOf('.');
    const auto stem=dot>0?filename.left(dot):filename;const auto extension=dot>0?filename.mid(dot):QString();
    for(int number=1;number<=100000;++number){
        const auto path=QDir(directory).filePath(number==1?filename:stem+QString(" (%1)").arg(number)+extension);
        QFile file(path);
        if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)){
            const QFileInfo info(path);if(info.exists()||info.isSymLink())continue;
            return {{},file.errorString()};
        }
        if(file.write(bytes.data(),bytes.size())!=bytes.size()||!file.flush()){
            const auto error=file.errorString();file.close();file.remove();return {{},error};
        }
        file.close();return {path,{}};
    }
    return {{},QStringLiteral("Too many files with the same name.")};
}
WriteResult write_selected(QString path,QByteArrayView bytes){
    if(path.isEmpty())return {{},QStringLiteral("No file was selected.")};
#ifdef Q_OS_WIN
    const auto lower=path.trimmed().toLower();
    if(lower.endsWith(".lnk")||lower.endsWith(".scf"))path+=".download";
#endif
    QSaveFile file(path);
    if(!file.open(QIODevice::WriteOnly)||file.write(bytes.data(),bytes.size())!=bytes.size()||!file.commit())return {{},file.errorString()};
    return {path,{}};
}
struct StagedDownload::Impl {
    QString directory, filename, selected_path, error;
    std::unique_ptr<QTemporaryFile> ordinary;
    std::unique_ptr<QSaveFile> selected;
    bool sealed = false, committed = false;
    QFileDevice* file() const { return ordinary ? static_cast<QFileDevice*>(ordinary.get()) : selected.get(); }
};
StagedDownload::StagedDownload(QString directory, QString filename, QString selected_path)
    : impl_(std::make_unique<Impl>()) {
    auto& state = *impl_;
    if (!selected_path.isEmpty()) {
#ifdef Q_OS_WIN
        const auto lower = selected_path.trimmed().toLower();
        if (lower.endsWith(".lnk") || lower.endsWith(".scf")) {
            selected_path += ".download";
        }
#endif
        state.selected_path = std::move(selected_path);
        state.selected = std::make_unique<QSaveFile>(state.selected_path);
        state.selected->setDirectWriteFallback(false);
        if (!state.selected->open(QIODevice::WriteOnly)) {
            state.error = state.selected->errorString();
        }
        return;
    }
    state.directory = normalized_custom_directory(std::move(directory));
    state.filename = safe_filename(std::move(filename));
    if (state.directory.isEmpty() || !QDir().mkpath(state.directory)) {
        state.error = "The download directory could not be opened.";
        return;
    }
    state.ordinary = std::make_unique<QTemporaryFile>(QDir(state.directory).filePath(".download-XXXXXX.part"));
    if (!state.ordinary->open()) {
        state.error = state.ordinary->errorString();
    }
}
StagedDownload::~StagedDownload() = default;
QString StagedDownload::error() const { return impl_->error; }
bool StagedDownload::write(QByteArrayView bytes) {
    auto& state = *impl_;
    auto* file = state.file();
    if (!state.error.isEmpty() || state.sealed || !file || file->thread() != QThread::currentThread()) {
        return false;
    }
    if (file->write(bytes.data(), bytes.size()) != bytes.size()) {
        state.error = file->errorString();
        return false;
    }
    return true;
}
bool StagedDownload::handoff(QThread* receiver) {
    auto& state = *impl_;
    auto* file = state.file();
    if (!state.error.isEmpty() || state.sealed || !receiver || !file || file->thread() != QThread::currentThread()) {
        return false;
    }
    if (!file->flush()) {
        state.error = file->errorString();
        return false;
    }
    if (state.ordinary) {
        state.ordinary->close();
    }
    if (file->thread() != receiver && !file->moveToThread(receiver)) {
        state.error = "The prepared download could not be handed to its owner.";
        return false;
    }
    state.sealed = true;
    return true;
}
WriteResult StagedDownload::commit() {
    auto& state = *impl_;
    auto* file = state.file();
    if (!state.error.isEmpty() || !state.sealed || state.committed || !file ||
        file->thread() != QThread::currentThread()) {
        return {{}, state.error.isEmpty() ? QStringLiteral("The download is not ready to save.") : state.error};
    }
    if (state.selected) {
        if (!state.selected->commit()) {
            return {{}, state.selected->errorString()};
        }
        state.committed = true;
        return {state.selected_path, {}};
    }
    const auto dot = state.filename.lastIndexOf('.');
    const auto stem = dot > 0 ? state.filename.left(dot) : state.filename;
    const auto extension = dot > 0 ? state.filename.mid(dot) : QString();
    for (int number = 1; number <= 100000; ++number) {
        const auto path = QDir(state.directory)
                              .filePath(number == 1 ? state.filename : stem + QString(" (%1)").arg(number) + extension);
        const QFileInfo existing(path);
        if (existing.exists() || existing.isSymLink()) {
            continue;
        }
        // QFile::rename refuses an existing destination, including a concurrent arrival.
        if (state.ordinary->rename(path)) {
            state.ordinary->setAutoRemove(false);
            state.committed = true;
            return {path, {}};
        }
        const QFileInfo arrived(path);
        if (!arrived.exists() && !arrived.isSymLink()) {
            return {{}, state.ordinary->errorString()};
        }
    }
    return {{}, QStringLiteral("Too many files with the same name.")};
}
namespace {
constexpr auto owner_file = ".download-owner.json";
struct TemporaryEntry { QString path, parent, hash; };
bool account_valid(const QString& account) { return !account.isEmpty() && !account.contains(QChar(u'\0')); }
bool same_path(const QString& a, const QString& b) {
#ifdef Q_OS_WIN
    return a.compare(b, Qt::CaseInsensitive) == 0;
#else
    return a == b;
#endif
}
bool inside(const QString& root, const QString& child) {
#ifdef Q_OS_WIN
    return same_path(root,child) || child.startsWith(root+'/',Qt::CaseInsensitive);
#else
    return same_path(root,child) || child.startsWith(root+'/');
#endif
}
TemporaryEntry temporary_entry(const QString& account, const QString& parent) {
    const auto hash = QString::fromLatin1(QCryptographicHash::hash(account.toUtf8(),QCryptographicHash::Sha256).toHex());
    return {QDir(parent).filePath("account-"+hash),parent,hash};
}
bool valid_root(const TemporaryEntry& entry) {
    const QFileInfo info(entry.path);
    return info.isDir() && !info.isSymLink() && !info.isJunction()
        && info.fileName() == "account-"+entry.hash
        && same_path(info.dir().canonicalPath(),entry.parent)
        && same_path(info.canonicalFilePath(),entry.path);
}
bool owned(const TemporaryEntry& entry) {
    if (!valid_root(entry)) return false;
    const QFileInfo marker(QDir(entry.path).filePath(owner_file));
    if (!marker.isFile() || marker.isSymLink() || marker.isJunction() || marker.size()>4096) return false;
    QFile file(marker.filePath());
    if (!file.open(QIODevice::ReadOnly)) return false;
    const auto document = QJsonDocument::fromJson(file.read(4097));
    const auto value = document.object();
    return document.isObject() && value.value("schema")==QJsonValue(1)
        && value.value("kind")==QJsonValue("account-temporary-downloads")
        && value.value("account_hash")==QJsonValue(entry.hash);
}
bool write_owner(const QString& directory,const QString& hash) {
    const auto bytes=QJsonDocument(QJsonObject{{"schema",1},{"kind","account-temporary-downloads"},{"account_hash",hash}}).toJson(QJsonDocument::Compact);
    QSaveFile file(QDir(directory).filePath(owner_file));
    return file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit();
}
// Each traversal checks the canonical containment again. Links/junctions are
// removed as directory entries, never traversed to their targets.
bool remove_children(const QString& directory,const QString& root) {
    const QFileInfo current(directory);
    if (!current.isDir() || current.isSymLink() || current.isJunction()
        || !inside(root,current.canonicalFilePath())) return false;
    bool success=true;
    const auto entries=QDir(directory).entryInfoList(QDir::AllEntries|QDir::Hidden|QDir::System|QDir::NoDotAndDotDot,QDir::NoSort);
    for (const auto& entry:entries) {
        if (same_path(directory,root) && entry.fileName()==owner_file) continue;
        if (!inside(root,entry.dir().canonicalPath())) {success=false;continue;}
        bool removed=false;
        if (entry.isJunction()) removed=QDir().rmdir(entry.filePath());
        else if (entry.isSymLink() || !entry.isDir()) removed=QFile::remove(entry.filePath());
        else removed=remove_children(entry.filePath(),root) && QDir().rmdir(entry.filePath());
        if (!removed) success=false;
    }
    return success;
}
}
struct TemporaryDownloads::Impl {std::map<QString,TemporaryEntry> accounts;};
TemporaryDownloads::TemporaryDownloads():impl_(std::make_unique<Impl>()){}
TemporaryDownloads::~TemporaryDownloads()=default;
QString TemporaryDownloads::directory(const QString& account,const QString& parent){
    if(!account_valid(account))return {};
    auto requested_parent=parent;
    const auto found=impl_->accounts.find(account);
    if(found!=impl_->accounts.end()){
        if(owned(found->second))return found->second.path;
        if(QFileInfo::exists(found->second.path)||QFileInfo(found->second.path).isSymLink()||QFileInfo(found->second.path).isJunction())return {};
        requested_parent=found->second.parent;impl_->accounts.erase(found);
    }
    const auto normalized=normalized_custom_directory(requested_parent);
    if(normalized.isEmpty()||!QDir().mkpath(normalized))return {};
    const auto canonical_parent=QDir(normalized).canonicalPath();if(canonical_parent.isEmpty())return {};
    const auto entry=temporary_entry(account,canonical_parent);
    if(!QFileInfo::exists(entry.path)&&!QFileInfo(entry.path).isSymLink()&&!QFileInfo(entry.path).isJunction()){
        QTemporaryDir staged(QDir(canonical_parent).filePath(".account-stage-XXXXXX"));
        if(!staged.isValid()||!same_path(QFileInfo(staged.path()).dir().canonicalPath(),canonical_parent)
            ||!write_owner(staged.path(),entry.hash))return {};
        // Publish only a complete marker. Never adopt an unowned destination,
        // including one that appeared concurrently while staging the marker.
        if(QDir(canonical_parent).rename(staged.path(),entry.path))staged.setAutoRemove(false);
    }
    if(!owned(entry))return {};
    impl_->accounts.emplace(account,entry);return entry.path;
}
bool TemporaryDownloads::retire(const QString& account,const QString& parent){
    if(!account_valid(account))return false;
    const auto found=impl_->accounts.find(account);
    TemporaryEntry entry;
    if(found!=impl_->accounts.end())entry=found->second;
    else {
        if(parent.isEmpty())return true;
        const auto normalized=normalized_custom_directory(parent);if(normalized.isEmpty())return false;
        if(!QFileInfo::exists(normalized))return true;
        const auto canonical=QDir(normalized).canonicalPath();if(canonical.isEmpty())return false;
        entry=temporary_entry(account,canonical);
    }
    if(!QFileInfo::exists(entry.path)&&!QFileInfo(entry.path).isSymLink()&&!QFileInfo(entry.path).isJunction()){
        if(found!=impl_->accounts.end())impl_->accounts.erase(found);return true;
    }
    if(!owned(entry)||!remove_children(entry.path,entry.path))return false;
    // Keep proof of ownership until every payload was removed. A locked file
    // must leave a retryable owned directory, not an unattributed leftover.
    if(!owned(entry)||!QFile::remove(QDir(entry.path).filePath(owner_file)))return false;
    if(!QDir().rmdir(entry.path)){
        if(valid_root(entry))(void)write_owner(entry.path,entry.hash);
        return false;
    }
    if(found!=impl_->accounts.end())impl_->accounts.erase(found);return true;
}
}
