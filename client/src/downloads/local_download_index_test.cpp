#include "downloads/local_download_index.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <cstdlib>
#include <iostream>
using namespace telegram_like::client::downloads;
void check(bool value) { if (!value) std::abort(); }
void write(const QString& path, QByteArray value) { QFile file(path); check(file.open(QIODevice::WriteOnly)); check(file.write(value) == value.size()); }
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    check(argc == 2);
    QDir parent(QString::fromLocal8Bit(argv[1])); check(parent.exists());
    QTemporaryDir root(parent.filePath("local-index-XXXXXX"));
    check(root.isValid() && QFileInfo(root.path()).dir().canonicalPath() == parent.canonicalPath());
    QDir dir(root.path()); const auto metadata = dir.filePath("meta/index.json");
    const LocalDownloadKey key{"account-a", "peer-a", "attachment-a"}, other{"account-b", "peer-a", "attachment-a"};
    LocalDownloadIndex index(metadata); check(index.records().isEmpty() && !index.find(key));
    const auto first = dir.filePath("first.txt"), second = dir.filePath("second.txt");
    write(first, "first"); write(second, "second");
    check(index.record(key, first) && index.record(key, second) && index.records().size() == 2);
    check(index.find(key)->path == second && !index.find(other));
    check(!index.find({"account-a", "peer-b", "attachment-a"}) && !index.find({"account-a", "peer-a", "attachment-b"}));
    { LocalDownloadIndex reopened(metadata); check(reopened.records() == index.records() && reopened.find(key)->path == second); }
    check(QFile::remove(second)); check(index.find(key)->path == first);
    auto original = *index.find(key);
    { QFile file(first); check(file.open(QIODevice::ReadWrite)); check(file.setFileTime(QFileInfo(first).lastModified().addSecs(3), QFileDevice::FileModificationTime)); }
    check(!LocalDownloadIndex::valid(original) && !index.find(key));
    check(index.record(key, first)); original = *index.find(key);
    write(first, "larger original"); check(!LocalDownloadIndex::valid(original) && !index.find(key));
    check(index.record(key, first));
    const auto records = index.records();
    check(!index.record(key, "relative.txt") && !index.record(key, ":/resource") && !index.record(key, root.path())
        && !index.record({{}, "p", "a"}, first) && !index.record({"a", QString("p") + QChar(u'\0'), "a"}, first));
    check(index.records() == records);
    auto oversized = *index.find(key); oversized.size = 4000LL * 1024 * 1024 + 1; check(!LocalDownloadIndex::valid(oversized));
    // A different downloaded object saved over the same pathname must not
    // inherit an obsolete association, even if bytes/mtime happen to match.
    check(index.record(other, first) && !index.find(key) && index.find(other));
    check(index.forget_account("account-a") && index.find(other) && QFileInfo::exists(first));
    check(index.forget_account("account-b") && !index.find(other) && QFileInfo::exists(first));
    check(index.record(key, first)); const auto before = index.records();
    QFile saved(metadata); check(saved.open(QIODevice::ReadOnly)); const auto validBytes = saved.readAll(); saved.close();
    for (const auto& malformed : {QByteArray("broken"), QByteArray("{\"version\":99,\"files\":[]}"), QByteArray("{\"version\":1,\"files\":[{}]}")}) {
        write(metadata, malformed); check(!index.reload() && index.records() == before && index.find(key));
        check(!index.record(key,first)&&!index.forget_account(key.account)&&!index.writable());
    }
    auto document = QJsonDocument::fromJson(validBytes).object(); auto files = document["files"].toArray(); auto entry = files[0].toObject();
    entry["size"] = 12; files[0] = entry; document["files"] = files;
    write(metadata, QJsonDocument(document).toJson()); check(!index.reload() && index.records() == before);
    LocalDownloadIndex corrupt(metadata); check(!corrupt.record(key, first)); // Never silently overwrite corrupt metadata.
    write(metadata, validBytes); check(index.reload() && index.records() == before);
    // Failed atomic commit keeps both the in-memory snapshot and downloaded
    // files intact. The blocker is an artifact-owned ordinary file.
    const auto block = dir.filePath("block"); write(block, "not a directory");
    LocalDownloadIndex denied(block + "/index.json"); check(!denied.record(key, first) && denied.records().isEmpty() && QFileInfo::exists(first));
    check(index.record(key, first) && index.records().size() == before.size());
    auto oldDocument=QJsonDocument::fromJson(validBytes).object();oldDocument["version"]=1;
    auto oldFiles=oldDocument["files"].toArray();
    for(int i=0;i<oldFiles.size();++i){auto value=oldFiles[i].toObject();for(auto field:{"origin","message_id","display_name","mime_type","started_ms"})value.remove(field);oldFiles[i]=value;}
    oldDocument["files"]=oldFiles;write(metadata,QJsonDocument(oldDocument).toJson());
    {LocalDownloadIndex migrated(metadata);check(migrated.find(key)&&migrated.find(key)->details.started_ms==0&&migrated.find(key)->details.message_id.isEmpty());check(migrated.record(key,first,{"real-message","Original name.txt","text/plain",123456}));}
    {LocalDownloadIndex reopened(metadata);check(reopened.find(key)->details.message_id=="real-message"&&reopened.find(key)->details.started_ms==123456);}
    check(index.reload()&&index.find(key)->details.message_id=="real-message");
    const LocalDownloadKey generated{key.account,key.peer,key.attachment,LocalDownloadOrigin::GeneratedFile};
    write(second,"generated data");check(index.record(generated,second,{{},"photo.png","image/png",2000}));
    check(index.find(generated)&&index.find(key)&&!index.record(generated,second,{"fake message","name","image/png",2000}));
    check(!index.record({key.account,key.peer,key.attachment,static_cast<LocalDownloadOrigin>(99)},second));
    const LocalDownloadKey private_file{key.account, "u_alice", "quick_reply_media_file", LocalDownloadOrigin::PrivateTemplate};
    check(index.record(private_file, second, {{}, "original.bin", "application/octet-stream", 3000}));
    check(!index.record(private_file, second, {"fake chat message", "original.bin", "application/octet-stream", 3000}));
    {
        LocalDownloadIndex reopened(metadata);
        check(reopened.find(private_file) && reopened.find(private_file)->key.peer == "u_alice"
            && reopened.find(private_file)->details.message_id.isEmpty());
        check(download_origin_name(private_file.origin) == "private-template");
    }

    std::cout << "[ok] shared QtCore local index multiple paths/newest valid/fingerprint/owner-peer-attachment/reopen/corrupt atomic reload/failed commit/metadata-only retirement; artifact files only\n";
}
