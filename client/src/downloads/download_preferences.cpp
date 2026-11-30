#include "downloads/download_preferences.h"
#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QVariant>
#include <array>
#include <vector>
#include <initializer_list>

namespace telegram_like::client::downloads {
namespace {
bool valid_mode(DirectoryMode value){return value==DirectoryMode::System||value==DirectoryMode::Temporary||value==DirectoryMode::Custom;}
struct SettingBefore {QString key;bool present;QVariant value;};
template<typename Write> bool persist(QSettings& settings,std::initializer_list<QString> keys,Write write){
    std::vector<SettingBefore> before;
    for(const auto& key:keys)before.push_back({key,settings.contains(key),settings.value(key)});
    write();settings.sync();if(settings.status()==QSettings::NoError)return true;
    // Atomic QSettings sync keeps the old file on failure; restore its in-memory
    // values too so a failed Save cannot appear successful to another view.
    for(const auto& old:before)if(old.present)settings.setValue(old.key,old.value);else settings.remove(old.key);
    settings.sync();return false;
}
}
QString normalized_custom_directory(QString path){
    path=QDir::fromNativeSeparators(path);
    if(path.isEmpty()||path.contains(QChar(u'\0'))||path.startsWith(":/")||!QDir::isAbsolutePath(path))return {};
    path=QDir::cleanPath(path);return path.endsWith('/')?path:path+'/';
}
DownloadPreferences read_preferences(QSettings& settings){
    DownloadPreferences result;result.ask_path=settings.value(ask_path_key,false).toBool();
    bool ok=false;const int raw=settings.value(directory_mode_key,0).toInt(&ok);
    if(ok&&raw>=int(DirectoryMode::System)&&raw<=int(DirectoryMode::Custom))result.directory=static_cast<DirectoryMode>(raw);
    if(result.directory==DirectoryMode::Custom){result.custom_directory=normalized_custom_directory(settings.value(custom_directory_key).toString());if(result.custom_directory.isEmpty())result.directory=DirectoryMode::System;}
    return result;
}
bool set_ask_path(QSettings& settings,bool enabled){return persist(settings,{ask_path_key},[&]{settings.setValue(ask_path_key,enabled);});}
bool set_directory(QSettings& settings,DirectoryMode mode,QString custom){
    if(!valid_mode(mode))return false;
    if(mode==DirectoryMode::Custom){custom=normalized_custom_directory(std::move(custom));if(custom.isEmpty())return false;}
    return persist(settings,{directory_mode_key,custom_directory_key},[&]{settings.setValue(directory_mode_key,int(mode));if(mode==DirectoryMode::Custom)settings.setValue(custom_directory_key,custom);else settings.remove(custom_directory_key);});
}
QString directory_label(const DownloadPreferences& value,bool system_available){
    if(value.directory==DirectoryMode::Custom&&!normalized_custom_directory(value.custom_directory).isEmpty())return QDir::toNativeSeparators(value.custom_directory);
    return QCoreApplication::translate("DownloadPreferences",value.directory==DirectoryMode::Temporary||!system_available?"Temp folder":"Default folder");
}
QString resolve_directory(const DownloadPreferences& value,const DownloadLocations& locations){
    if(value.directory==DirectoryMode::Custom)return normalized_custom_directory(value.custom_directory);
    if(value.directory==DirectoryMode::Temporary)return normalized_custom_directory(locations.temporary);
    if(value.directory!=DirectoryMode::System)return {};
    const auto system=normalized_custom_directory(locations.system);return system.isEmpty()?normalized_custom_directory(locations.temporary):system;
}
} // namespace telegram_like::client::downloads
