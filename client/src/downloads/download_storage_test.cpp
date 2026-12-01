#include "downloads/download_storage.h"
#include "backend/backend_models.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QProcess>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <cstdlib>
#include <iostream>
using namespace telegram_like::client;
void check(bool value){if(!value)std::abort();}
QByteArray read(const QString& path){QFile file(path);check(file.open(QIODevice::ReadOnly));return file.readAll();}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    if(argc==3&&QString::fromLocal8Bit(argv[1])=="--crash-helper"){
        downloads::TemporaryDownloads temporary;
        const auto path=temporary.directory("crash-owner",QString::fromLocal8Bit(argv[2]));
        check(!path.isEmpty()&&downloads::write_download(path,"crash.bin","persist after crash").ok());
        std::_Exit(0); // Deliberately skip all destructors; own test binary only.
    }
    check(argc==2);const QDir root(QString::fromLocal8Bit(argv[1]));check(root.exists());QTemporaryDir fixture(root.filePath("download-storage-XXXXXX"));check(fixture.isValid()&&QFileInfo(fixture.path()).dir().canonicalPath()==root.canonicalPath());const QDir dir(fixture.path());
    using namespace downloads;
    check(safe_filename("../a\\b?.txt")==".._a_b_.txt");check(safe_filename("")=="_"&&safe_filename("last.")=="last._");check(safe_filename(QString("a")+QChar(0x202e)+"b.txt")=="a_b.txt");
#ifdef Q_OS_WIN
    check(safe_filename("CON.txt")=="_CON.txt"&&safe_filename("lpt9")=="_lpt9"&&safe_filename("CONtent.txt")=="CONtent.txt");check(safe_filename("a.LNK")=="a.LNK.download"&&safe_filename("a.scf")=="a.scf.download");
    const auto serial = QStringLiteral("com\u00b9.txt");
    const auto printer = QStringLiteral("LPT\u00b2.tar.gz");
    check(safe_filename(serial) == '_' + serial && safe_filename(printer) == '_' + printer);
    check(safe_filename("AUX .txt") == "_AUX .txt" && safe_filename("conout$") == "_conout$");
    check(safe_filename("com10.txt") == "com10.txt");
    const auto normalized = write_download(dir.filePath("device-names"), serial, "ordinary file");
    check(normalized.ok() && QFileInfo(normalized.path).fileName() == '_' + serial
        && read(normalized.path) == "ordinary file");
#endif
    const QByteArray bytes("original\0bytes",14);const auto first=write_download(dir.filePath("default"),"report.txt",bytes);check(first.ok()&&read(first.path)==bytes);
    const auto second=write_download(dir.filePath("default"),"report.txt","second");const auto third=write_download(dir.filePath("default"),"report.txt","third");check(second.ok()&&third.ok()&&QFileInfo(second.path).fileName()=="report (2).txt"&&QFileInfo(third.path).fileName()=="report (3).txt"&&read(first.path)==bytes);
    check(write_selected(second.path,"chosen replacement").ok()&&read(second.path)=="chosen replacement");check(!write_download("relative","x","x").ok()&&!write_download(first.path,"x","x").ok()&&read(first.path)==bytes);
#ifdef Q_OS_WIN
    const auto shortcut=write_selected(dir.filePath("chosen.LNK"),bytes);check(shortcut.ok()&&shortcut.path.endsWith(".LNK.download")&&!QFileInfo::exists(dir.filePath("chosen.LNK"))&&read(shortcut.path)==bytes);
#endif
    backend::AttachmentFetchResult payload;payload.ok=true;payload.attachment_id="a";payload.content=std::string(bytes.constData(),bytes.size());payload.size_bytes=bytes.size();check(valid_attachment_payload("a",payload));check(!valid_attachment_payload("b",payload));++payload.size_bytes;check(!valid_attachment_payload("a",payload));payload.size_bytes=-1;check(!valid_attachment_payload("a",payload));payload.size_bytes=0;payload.content.clear();check(valid_attachment_payload("a",payload));payload.ok=false;check(!valid_attachment_payload("a",payload));
    QString surviving;
    {TemporaryDownloads temporary;check(temporary.directory({},dir.path()).isEmpty());const auto one=temporary.directory("actor-one",dir.path()),two=temporary.directory("actor-two",dir.path());check(!one.isEmpty()&&!two.isEmpty()&&one!=two&&temporary.directory("actor-one",dir.filePath("other"))==one);const auto marker=write_download(one,"temp.bin",bytes);const auto other=write_download(two,"other.bin",bytes);check(marker.ok()&&other.ok());check(temporary.retire("actor-one")&&!QFileInfo::exists(one)&&QFileInfo::exists(other.path)&&QFileInfo::exists(first.path)&&read(second.path)=="chosen replacement");check(temporary.retire("actor-one"));surviving=two;}
    check(QFileInfo::exists(surviving)&&QFileInfo::exists(first.path));
    {TemporaryDownloads reopened;check(reopened.directory("actor-two",dir.path())==surviving&&read(QDir(surviving).filePath("other.bin"))==bytes);}
    check(QFileInfo::exists(surviving));
    {TemporaryDownloads fresh;check(fresh.retire("actor-two",dir.path())&&!QFileInfo::exists(surviving)&&QFileInfo::exists(first.path));}
    QProcess child;child.start(QCoreApplication::applicationFilePath(),{"--crash-helper",dir.path()});
    check(child.waitForStarted(5000)&&child.waitForFinished(10000)&&child.exitStatus()==QProcess::NormalExit&&child.exitCode()==0);
    {TemporaryDownloads recovered;const auto path=recovered.directory("crash-owner",dir.path());check(!path.isEmpty()&&read(QDir(path).filePath("crash.bin"))=="persist after crash");}
    {TemporaryDownloads fresh;check(fresh.retire("crash-owner",dir.path()));}
    TemporaryDownloads owned;
    const auto tampered=owned.directory("tampered-owner",dir.path());check(!tampered.isEmpty());
    const auto owned_payload=write_download(tampered,"keep.bin",bytes);check(owned_payload.ok());
    const auto marker=QDir(tampered).filePath(".download-owner.json");const auto proof=read(marker);
    check(write_selected(marker,"invalid ownership").ok());
    {TemporaryDownloads fresh;check(fresh.directory("tampered-owner",dir.path()).isEmpty()&&!fresh.retire("tampered-owner",dir.path()));}
    check(!owned.retire("tampered-owner")&&read(owned_payload.path)==bytes&&read(first.path)==bytes);
    check(write_selected(marker,proof).ok()&&owned.retire("tampered-owner"));
    // A preexisting directory with the expected name but no ownership proof
    // must never be adopted or removed, even though its parent is valid.
    check(QDir().mkdir(tampered));const auto foreign=write_download(tampered,"foreign.bin","foreign sentinel");check(foreign.ok());
    {TemporaryDownloads fresh;check(fresh.directory("tampered-owner",dir.path()).isEmpty()&&!fresh.retire("tampered-owner",dir.path())&&read(foreign.path)=="foreign sentinel");}
    const auto disappeared=owned.directory("removed-owner",dir.path());check(!disappeared.isEmpty());
    check(QFile::remove(QDir(disappeared).filePath(".download-owner.json"))&&QDir().rmdir(disappeared));
    check(owned.directory("removed-owner",dir.filePath("ignored-new-parent"))==disappeared&&owned.retire("removed-owner"));
    check(owned.directory(QString("bad")+QChar(u'\0'),dir.path()).isEmpty()&&!owned.retire({}));
#ifdef Q_OS_WIN
    const auto locked=owned.directory("locked-owner",dir.path());const auto lockedFile=write_download(locked,"locked.bin",bytes);check(lockedFile.ok());
    const auto native=QDir::toNativeSeparators(lockedFile.path).toStdWString();
    const auto handle=CreateFileW(native.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);check(handle!=INVALID_HANDLE_VALUE);
    check(!owned.retire("locked-owner")&&QFileInfo::exists(QDir(locked).filePath(".download-owner.json"))&&read(lockedFile.path)==bytes);CloseHandle(handle);
    check(owned.retire("locked-owner")&&!QFileInfo::exists(locked));
#endif
    check(read(first.path)==bytes&&read(foreign.path)=="foreign sentinel");std::cout<<"[ok] shared QtCore download storage source filename/bidi/Windows safeguards/unique exclusive writes/exact bytes/selected atomic replacement/payload identity-size/owned persistent account temp/destructor and abrupt own-process survival/fresh reopen-retirement/unowned-corrupt rejection/partial cleanup retry\n";
}
