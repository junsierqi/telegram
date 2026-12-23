#include "prepared_archive.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <filesystem>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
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
        auto captured=::telegram_like::client::files::prepare_file_content(sourcePath,4*1024*1024); require(bool(captured.content) && captured.content->memoryUsage()==0,"large input not disk cached"); require(QFile::remove(sourcePath),"source deletion failed");
        const qint64 modified=1700000000000LL;
        std::vector<PreparedArchiveEntry> entries={{"same.txt",::telegram_like::client::files::PreparedFileContent::fromBytes(text),modified},{"SAME.TXT",::telegram_like::client::files::PreparedFileContent::fromBytes(unicode),modified},{"same (2).txt",::telegram_like::client::files::PreparedFileContent::fromBytes("collision"),modified},{"照片.PNG",*captured.content,modified},{"empty.txt",::telegram_like::client::files::PreparedFileContent::fromBytes(QByteArray()),modified}};
        qint64 previous=0;int callbacks=0;const auto packed=prepare_archive_content(entries,8*1024*1024,[&](qint64 done,qint64 total) { require(done>=previous && done<=total && total==text.size()+unicode.size()+9+random.size(),"progress not monotonic/source sized"); previous=done;++callbacks;return true; });
        require(bool(packed.content) && packed.content->memoryUsage()==0 && packed.content->size()>random.size() && packed.content->size()<random.size()+20000 && callbacks>4,"archive cache/compression/store/progress incorrect");
        const auto exportContent=[&](const QString& name,const ::telegram_like::client::files::PreparedFileContent& content) { auto input=content.open(); require(bool(input),"archive export input failed"); QFile file(output.filePath(name)); require(file.open(QIODevice::WriteOnly),"archive export output failed"); QByteArray buffer(65536,Qt::Uninitialized); for(;;) { const auto count=input->read(buffer.data(),buffer.size()); require(count>=0,"archive export read failed"); if(!count) break; require(file.write(buffer.constData(),count)==count,"archive export write failed"); } };
        exportContent("core-archive.zip",*packed.content); QJsonArray expected; const QStringList names={"same.txt","SAME (2).TXT","same (2) (2).txt","照片.PNG","empty.txt"}; const QList<QByteArray> payloads={text,unicode,QByteArray("collision"),random,QByteArray()};
        for(int i=0;i<names.size();++i) expected.append(QJsonObject{{"name",names[i]},{"size",payloads[i].size()},{"sha256",QString::fromLatin1(QCryptographicHash::hash(payloads[i],QCryptographicHash::Sha256).toHex())},{"method",i==3?0:8}});
        QJsonArray archives{QJsonObject{{"file","core-archive.zip"},{"entries",expected}}};
        require(prepare_archive_content(entries,100).error==PreparedArchiveError::TooLarge,"size cap ignored");
        int chunks=0; require(prepare_archive_content(entries,8*1024*1024,[&](qint64 done,qint64) { ++chunks;return done<1024*1024; }).error==PreparedArchiveError::Cancelled && chunks>1,"stream cancellation ignored");
        require(prepare_archive_content(entries,8*1024*1024,[](qint64,qint64) { return false; }).error==PreparedArchiveError::Cancelled,"early cancellation ignored");
        for(const QString& name:QStringList{"","../bad","a/b","a\\b",".",".."}) { auto bad=entries;bad[0].name=name;require(prepare_archive_content(bad,8*1024*1024).error==PreparedArchiveError::InvalidEntry,"invalid member accepted"); }
        require(prepare_archive_content({},100).error==PreparedArchiveError::InvalidEntry,"empty archive accepted");
        const auto folder=source.filePath("Native folder");
        require(QDir().mkpath(folder+"/sub/deep") && QDir().mkpath(folder+"/empty"),"folder fixture unavailable");
        const QList<QPair<QString,QByteArray>> folderFiles={{"root.txt","root"},{"empty.txt",{}},{"sub/one.txt","one"},{"sub/deep/two.txt",unicode},{".hidden","hidden"}};
        for(const auto& entry:folderFiles) { QFile file(folder+'/'+entry.first); require(file.open(QIODevice::WriteOnly) && file.write(entry.second)==entry.second.size(),"folder file creation failed"); }
#ifdef Q_OS_WIN
        const auto hiddenPath=QDir::toNativeSeparators(folder+"/.hidden");
        require(SetFileAttributesW(reinterpret_cast<const wchar_t*>(hiddenPath.utf16()),FILE_ATTRIBUTE_HIDDEN),"Windows hidden fixture attribute failed");
#endif
        std::error_code symlinkError;
        std::filesystem::create_symlink(std::filesystem::path((folder+"/root.txt").toStdString()),std::filesystem::path((folder+"/skipped-link").toStdString()),symlinkError);
        if(symlinkError) std::cout<<"[unverified] host does not permit fixture symlink creation\n";
        auto media=prepared_folder_media_paths(folder); require(media.contains(folder+"/root.txt") && media.contains(folder+"/sub/one.txt") && !media.contains(folder+"/sub/deep/two.txt") && !media.contains(folder+"/.hidden"),"native one-sublevel media folder route differs");
        auto nested=prepare_folder_archive(folder,8*1024*1024);
        require(nested.archive.content && nested.name=="Native folder.zip" && nested.files.size()==size_t(folderFiles.size()),"folder preparation failed or symlink included");
        require(prepare_folder_archive(folder,100).archive.error==PreparedArchiveError::TooLarge,"folder archive size cap ignored");
        require(prepare_folder_archive(folder,8*1024*1024,[](qint64,qint64) { return false; }).archive.error==PreparedArchiveError::Cancelled,"folder cancellation ignored");
        for (const auto& file : nested.files) {
            const bool expected_unpackable = file.name == "root.txt" || file.name == "empty.txt" || file.name == "one.txt";
            if (file.unpackable != expected_unpackable) {
                const QFileInfo info(file.path);
                const QJsonObject diagnostic{
                    {"name", file.name},
                    {"path", file.path},
                    {"relative_path", QDir(folder).relativeFilePath(file.path)},
                    {"unpackable", file.unpackable},
                    {"expected_unpackable", expected_unpackable},
                    {"media_member", media.contains(file.path)},
                    {"hidden", info.isHidden()},
                    {"parent_hidden", QFileInfo(info.absolutePath()).isHidden()}
                };
                std::cerr << QJsonDocument(diagnostic).toJson(QJsonDocument::Compact).constData() << std::endl;
            }
            require(file.unpackable == expected_unpackable, "cached folder unpack eligibility differs from native media paths");
        }
        require(QDir(folder).removeRecursively(),"fixture folder deletion failed");
        exportContent("folder-archive.zip",*nested.archive.content);
        QJsonArray folderExpected;
        for(const auto& entry:folderFiles) folderExpected.append(QJsonObject{{"name","Native folder/"+entry.first},{"size",entry.second.size()},{"method",8},{"directory",false},{"sha256",QString::fromLatin1(QCryptographicHash::hash(entry.second,QCryptographicHash::Sha256).toHex())}});
        for(const auto& name:QStringList{"sub/","sub/deep/","empty/"}) folderExpected.append(QJsonObject{{"name","Native folder/"+name},{"size",0},{"method",0},{"directory",true},{"sha256",QString::fromLatin1(QCryptographicHash::hash(QByteArray(),QCryptographicHash::Sha256).toHex())}});
        archives.append(QJsonObject{{"file","folder-archive.zip"},{"entries",folderExpected},{"unordered",true}});
        for(const auto& file:nested.files) {
            const auto relative=QDir(folder).relativeFilePath(file.path); bool found=false;
            for(const auto& original:folderFiles) if(original.first==relative) { found=true; require(file.content.read()==original.second,"folder snapshot reopened deleted source"); }
            require(found,"unexpected cached folder member");
        }
        const auto emptyFolder=source.filePath("Empty folder"); require(QDir().mkpath(emptyFolder),"empty folder fixture failed"); auto emptyArchive=prepare_folder_archive(emptyFolder,100);
        require(emptyArchive.archive.content && emptyArchive.archive.content->size()==22,"native empty folder ZIP missing"); exportContent("empty-folder.zip",*emptyArchive.archive.content); archives.append(QJsonObject{{"file","empty-folder.zip"},{"entries",QJsonArray{}}});
        for(const auto& name:QStringList{"../bad","/absolute","root/../bad","root//bad","root/./bad","root/bad\\name","C:/bad"}) {
            const std::vector<PreparedArchiveEntry> bad{{name,::telegram_like::client::files::PreparedFileContent::fromBytes("x"),modified}};
            require(prepare_archive_content(bad,1000,{},PreparedArchiveMode::Folder).error==PreparedArchiveError::InvalidEntry,"unsafe folder member accepted");
        }
        require(prepare_archive_content({{"root/not-a-dir",::telegram_like::client::files::PreparedFileContent::fromBytes({}),modified,true}},1000,{},PreparedArchiveMode::Folder).error==PreparedArchiveError::InvalidEntry,"directory without slash accepted");
        QFile manifest(output.filePath("archive-fixtures.json")); require(manifest.open(QIODevice::WriteOnly),"fixture manifest failed"); manifest.write(QJsonDocument(QJsonObject{{"archives",archives}}).toJson()); manifest.close();
        QMap<QString,int> counts; require(prepared_archive_deduplicated_name(counts,"Name.txt")=="Name.txt" && prepared_archive_deduplicated_name(counts,"name.TXT")=="name (2).TXT" && prepared_archive_deduplicated_name(counts,"NAME.txt")=="NAME (3).txt","native case-insensitive naming differs");
        std::cout<<"prepared archive streaming/CRC metadata/deflate/store/cache/source deletion/limits/cancel/names fixtures ready"<<std::endl;return 0;
    } catch(const std::exception& error) { std::cerr<<error.what()<<std::endl;return 1; }
}
