#include "downloads/download_preferences.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdlib>
#include <iostream>
using namespace telegram_like::client::downloads;
void check(bool value){if(!value)std::abort();}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);check(argc==2);const QDir root(QString::fromLocal8Bit(argv[1]));check(root.exists()&&!root.canonicalPath().isEmpty());QTemporaryDir temporary(root.filePath("preferences-XXXXXX"));check(temporary.isValid()&&QFileInfo(temporary.path()).dir().canonicalPath()==root.canonicalPath());
    const auto file=QDir(temporary.path()).filePath("settings.ini");QSettings settings(file,QSettings::IniFormat);
    auto p=read_preferences(settings);check(!p.ask_path&&p.directory==DirectoryMode::System&&p.custom_directory.isEmpty());
    const DownloadLocations locations{root.filePath("system"),root.filePath("temporary")};check(resolve_directory(p,locations)==normalized_custom_directory(locations.system));check(directory_label(p)=="Default folder"&&directory_label(p,false)=="Temp folder");
    check(set_ask_path(settings,true));const auto custom=root.filePath("custom/../chosen");check(set_directory(settings,DirectoryMode::Custom,custom));p=read_preferences(settings);check(p.ask_path&&p.directory==DirectoryMode::Custom&&p.custom_directory==normalized_custom_directory(root.filePath("chosen")));
    check(resolve_directory(p,locations)==p.custom_directory);check(set_ask_path(settings,false));check(read_preferences(settings).custom_directory==p.custom_directory);
    const auto before=read_preferences(settings);check(!set_directory(settings,DirectoryMode::Custom,"relative")&&!set_directory(settings,static_cast<DirectoryMode>(99))&&!set_directory(settings,DirectoryMode::Custom,QString("bad")+QChar(u'\0')+"path")&&read_preferences(settings)==before);
    {QSettings reopened(file,QSettings::IniFormat);check(read_preferences(reopened)==before);}
    check(set_directory(settings,DirectoryMode::Temporary));p=read_preferences(settings);check(!p.ask_path&&p.custom_directory.isEmpty()&&resolve_directory(p,locations)==normalized_custom_directory(locations.temporary));
    check(set_directory(settings,DirectoryMode::System));p=read_preferences(settings);check(resolve_directory(p,{{},locations.temporary})==normalized_custom_directory(locations.temporary));
    settings.setValue(directory_mode_key,99);check(read_preferences(settings).directory==DirectoryMode::System);settings.setValue(directory_mode_key,int(DirectoryMode::Custom));settings.setValue(custom_directory_key,"relative");check(read_preferences(settings).directory==DirectoryMode::System);
    QFile blocker(QDir(temporary.path()).filePath("not-a-directory"));check(blocker.open(QIODevice::WriteOnly));blocker.write("owned fixture");blocker.close();QSettings denied(blocker.fileName()+"/settings.ini",QSettings::IniFormat);check(!set_ask_path(denied,true)&&!read_preferences(denied).ask_path);
    std::cout<<"[ok] QtCore download preferences source default/three modes/independent writes/invalid-before-write/persistence/fallback/pure resolver/failed-sync rollback\n";
}
