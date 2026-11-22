#include "prepared_archive.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>

using namespace telegram_like::client::app_desktop;
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    const auto require=[](bool ok,const char* message) { if(!ok) throw std::runtime_error(message); };
    try {
        require(app.arguments().size()==2,"output directory required"); const QDir output(app.arguments()[1]); require(QDir().mkpath(output.path()),"output directory unavailable"); QTemporaryDir source; require(source.isValid(),"source directory unavailable");
        QByteArray random(2*1024*1024,Qt::Uninitialized); quint32 state=744; for(auto& value:random) { state^=state<<13; state^=state>>17; state^=state<<5; value=char(state); }
        const QByteArray text(2*1024*1024,'x'),unicode=QString::fromUtf8("本地归档内容").toUtf8();
        const auto sourcePath=source.filePath("original.bin"); { QFile file(sourcePath); require(file.open(QIODevice::WriteOnly) && file.write(random)==random.size(),"source creation failed"); }
        auto captured=prepare_file_content(sourcePath,4*1024*1024); require(bool(captured.content) && captured.content->memoryUsage()==0,"large input not disk cached"); require(QFile::remove(sourcePath),"source deletion failed");
        const qint64 modified=1700000000000LL;
        std::vector<PreparedArchiveEntry> entries={{"same.txt",PreparedFileContent::fromBytes(text),modified},{"SAME.TXT",PreparedFileContent::fromBytes(unicode),modified},{"same (2).txt",PreparedFileContent::fromBytes("collision"),modified},{"照片.PNG",*captured.content,modified},{"empty.txt",PreparedFileContent::fromBytes(QByteArray()),modified}};
        qint64 previous=0;int callbacks=0;const auto packed=prepare_archive_content(entries,8*1024*1024,[&](qint64 done,qint64 total) { require(done>=previous && done<=total && total==text.size()+unicode.size()+9+random.size(),"progress not monotonic/source sized"); previous=done;++callbacks;return true; });
        require(bool(packed.content) && packed.content->memoryUsage()==0 && packed.content->size()>random.size() && packed.content->size()<random.size()+20000 && callbacks>4,"archive cache/compression/store/progress incorrect");
        const auto exportContent=[&](const QString& name,const PreparedFileContent& content) { auto input=content.open(); require(bool(input),"archive export input failed"); QFile file(output.filePath(name)); require(file.open(QIODevice::WriteOnly),"archive export output failed"); QByteArray buffer(65536,Qt::Uninitialized); for(;;) { const auto count=input->read(buffer.data(),buffer.size()); require(count>=0,"archive export read failed"); if(!count) break; require(file.write(buffer.constData(),count)==count,"archive export write failed"); } };
        exportContent("core-archive.zip",*packed.content); QJsonArray expected; const QStringList names={"same.txt","SAME (2).TXT","same (2) (2).txt","照片.PNG","empty.txt"}; const QList<QByteArray> payloads={text,unicode,QByteArray("collision"),random,QByteArray()};
        for(int i=0;i<names.size();++i) expected.append(QJsonObject{{"name",names[i]},{"size",payloads[i].size()},{"sha256",QString::fromLatin1(QCryptographicHash::hash(payloads[i],QCryptographicHash::Sha256).toHex())},{"method",i==3?0:8}});
        QFile manifest(output.filePath("archive-fixtures.json")); require(manifest.open(QIODevice::WriteOnly),"fixture manifest failed"); manifest.write(QJsonDocument(QJsonObject{{"archives",QJsonArray{QJsonObject{{"file","core-archive.zip"},{"entries",expected}}}}}).toJson()); manifest.close();
        require(prepare_archive_content(entries,100).error==PreparedArchiveError::TooLarge,"size cap ignored");
        int chunks=0; require(prepare_archive_content(entries,8*1024*1024,[&](qint64 done,qint64) { ++chunks;return done<1024*1024; }).error==PreparedArchiveError::Cancelled && chunks>1,"stream cancellation ignored");
        require(prepare_archive_content(entries,8*1024*1024,[](qint64,qint64) { return false; }).error==PreparedArchiveError::Cancelled,"early cancellation ignored");
        for(const QString& name:QStringList{"","../bad","a/b","a\\b",".",".."}) { auto bad=entries;bad[0].name=name;require(prepare_archive_content(bad,8*1024*1024).error==PreparedArchiveError::InvalidEntry,"invalid member accepted"); }
        require(prepare_archive_content({},100).error==PreparedArchiveError::InvalidEntry,"empty archive accepted");
        QMap<QString,int> counts; require(prepared_archive_deduplicated_name(counts,"Name.txt")=="Name.txt" && prepared_archive_deduplicated_name(counts,"name.TXT")=="name (2).TXT" && prepared_archive_deduplicated_name(counts,"NAME.txt")=="NAME (3).txt","native case-insensitive naming differs");
        std::cout<<"prepared archive streaming/CRC metadata/deflate/store/cache/source deletion/limits/cancel/names fixtures ready"<<std::endl;return 0;
    } catch(const std::exception& error) { std::cerr<<error.what()<<std::endl;return 1; }
}
