#include "downloads/download_history.h"
#include "downloads/download_storage.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <cstdlib>
#include <iostream>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
using namespace telegram_like::client::downloads;
void check(bool value){if(!value)std::abort();}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);check(argc==2);QDir parent(QString::fromLocal8Bit(argv[1]));check(parent.exists());
    QTemporaryDir root(parent.filePath("history-XXXXXX"));check(root.isValid()&&QFileInfo(root.path()).dir().canonicalPath()==parent.canonicalPath());QDir dir(root.path());
    const auto metadata=dir.filePath("meta/index.json");LocalDownloadIndex index(metadata);
    const LocalDownloadKey key{"account-a","peer-a","file-a"},other{"account-b","peer-a","file-a"},generated{"account-a","self","file-a",LocalDownloadOrigin::GeneratedFile};
    const auto first=write_download(dir.path(),"report.txt","original");const auto second=write_download(dir.path(),"renamed.txt","another original");const auto external=write_download(dir.path(),"photo.png","local pixels");const auto foreign=write_download(dir.path(),"foreign.txt","other actor");check(first.ok()&&second.ok()&&external.ok()&&foreign.ok());
    check(index.record(key,first.path,{"message-a",QStringLiteral("r\u00e9sum\u00e9 report.txt"),"text/plain",1000}));
    check(index.record(key,second.path,{"message-a",QStringLiteral("r\u00e9sum\u00e9 report.txt"),"text/plain",2000}));
    check(index.record(generated,external.path,{{},"photo.png","image/png",3000})&&index.record(other,foreign.path,{"message-a","other.txt","text/plain",4000}));
    auto rows=history_rows(index,key.account);check(rows.size()==2&&rows[0].latest.key.origin==LocalDownloadOrigin::GeneratedFile&&rows[1].copies.size()==2&&rows[1].latest.path==second.path&&rows[1].usable->path==second.path);
    const auto messageRow=rows[1].id;check(history_rows(index,key.account,"resume re").size()==1&&history_rows(index,key.account,"rename").size()==1&&history_rows(index,key.account,"port").isEmpty());
    check(history_row_id(index.find(other).value())!=messageRow);
    check(QFile::remove(second.path));rows=history_rows(index,key.account);check(rows[1].latest.path==second.path&&rows[1].latest.details.started_ms==2000&&rows[1].usable->path==first.path);
    check(!index.record(key,second.path)); // Missing paths are never newly indexed.
    check(write_selected(second.path,"another original").ok()&&index.record(key,second.path,{"message-a","report.txt","text/plain",2000}));
    const auto snapshot=index.records();
    const auto backup=dir.filePath("index-backup.json");check(QFile::rename(metadata,backup)&&QDir().rmdir(dir.filePath("meta")));
    {QFile blocker(dir.filePath("meta"));check(blocker.open(QIODevice::WriteOnly));blocker.write("owned blocker");}
    const auto failed=prepare_history_delete(index,key.account,{messageRow});check(!failed.ok()&&failed.files.isEmpty()&&index.records()==snapshot&&QFileInfo::exists(first.path)&&QFileInfo::exists(second.path));
    check(QFile::remove(dir.filePath("meta"))&&QDir().mkpath(dir.filePath("meta"))&&QFile::rename(backup,metadata));
    const auto noForeign=prepare_history_delete(index,key.account,{history_row_id(index.find(other).value())});check(noForeign.ok()&&noForeign.files.isEmpty()&&QFileInfo::exists(foreign.path));
    const auto plan=prepare_history_delete(index,key.account,{messageRow});check(plan.ok()&&plan.files.size()==2&&!index.find(key)&&QFileInfo::exists(first.path));
    for(const auto& value:plan.files)check(remove_recorded_file(value)==DownloadFileRemoval::Removed);
    check(!QFileInfo::exists(first.path)&&!QFileInfo::exists(second.path)&&QFileInfo::exists(external.path)&&QFileInfo::exists(foreign.path));
    check(index.restore_entries(plan.files)&&!index.find(key));
    const auto before_prompt = write_download(dir.path(), "before-prompt.txt", "original");
    const auto replaced = write_download(dir.path(), "replaced-after-prompt.txt", "first version");
    check(before_prompt.ok() && replaced.ok());
    check(index.record(key, before_prompt.path, {"message-a", "before-prompt.txt", "text/plain", 3000}));
    check(index.record(key, replaced.path, {"message-a", "replaced-after-prompt.txt", "text/plain", 3100}));
    const auto confirmed = snapshot_history_delete(index, key.account, {messageRow});
    check(confirmed.size() == 2);
    const auto after_prompt = write_download(dir.path(), "after-prompt.txt", "late copy");
    check(after_prompt.ok()
          && index.record(key, after_prompt.path, {"message-a", "after-prompt.txt", "text/plain", 3200}));
    check(write_selected(replaced.path, "second version written while the confirmation was open").ok()
          && index.record(key, replaced.path, {"message-a", "replaced-after-prompt.txt", "text/plain", 3300}));
    const auto confirmed_plan = commit_history_delete(index, key.account, confirmed);
    check(confirmed_plan.ok() && confirmed_plan.files.size() == 1
          && confirmed_plan.files.front().path == before_prompt.path);
    check(remove_recorded_file(confirmed_plan.files.front(), &index) == DownloadFileRemoval::Removed);
    check(QFileInfo::exists(replaced.path) && QFileInfo::exists(after_prompt.path));
    check(index.forget_entries(snapshot_history_delete(index, key.account, {messageRow})));
    const auto changed=write_download(dir.path(),"changed.txt","old");check(changed.ok()&&index.record(key,changed.path,{"message-a","changed.txt","text/plain",5000}));
    const auto changePlan=prepare_history_delete(index,key.account,{messageRow});check(changePlan.ok()&&changePlan.files.size()==1&&write_selected(changed.path,"new user bytes").ok());
    check(remove_recorded_file(changePlan.files[0])==DownloadFileRemoval::Changed&&index.restore_entries(changePlan.files)&&!index.find(key)&&QFileInfo::exists(changed.path));
    const auto missing=write_download(dir.path(),"missing.txt","old");check(missing.ok()&&index.record(key,missing.path));const auto missingRow=history_rows(index,key.account).back().id;
    const auto missingPlan=prepare_history_delete(index,key.account,{missingRow});check(missingPlan.ok()&&missingPlan.files.size()==1&&QFile::remove(missing.path)&&remove_recorded_file(missingPlan.files[0])==DownloadFileRemoval::AlreadyMissing);
#ifdef Q_OS_WIN
    const auto locked=write_download(dir.path(),"locked.txt","locked data");check(locked.ok()&&index.record(key,locked.path,{"message-a","locked.txt","text/plain",6000}));
    const auto lockedPlan=prepare_history_delete(index,key.account,{messageRow});check(lockedPlan.files.size()==1);
    const auto native=QDir::toNativeSeparators(locked.path).toStdWString();const auto handle=CreateFileW(native.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);check(handle!=INVALID_HANDLE_VALUE);
    check(remove_recorded_file(lockedPlan.files[0])==DownloadFileRemoval::Failed);CloseHandle(handle);
    check(index.restore_entries(lockedPlan.files)&&index.find(key));
    const auto displaced=*index.find(key);check(index.forget_entries({displaced}));const LocalDownloadKey replacement{key.account,key.peer,"new-reference"};check(index.record(replacement,locked.path));
    check(remove_recorded_file(displaced,&index)==DownloadFileRemoval::Changed&&index.restore_entries({displaced})&&!index.find(key)&&index.find(replacement));
#endif
    {LocalDownloadIndex reopened(metadata);check(reopened.find(generated)&&reopened.find(other));}
    std::cout<<"[ok] shared QtCore download history scoped provenance/multiple copies/newest date-valid fallback/source prefix search/metadata-before-file deletion/failed commit/changed-missing-locked files/no recursive or foreign deletion/restore without clobber/reopen\n";
}
