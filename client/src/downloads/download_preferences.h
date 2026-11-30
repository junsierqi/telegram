#pragma once
#include <QString>

class QSettings;
namespace telegram_like::client::downloads {
inline constexpr auto ask_path_key="downloads/ask_path";
inline constexpr auto directory_mode_key="downloads/directory_mode";
inline constexpr auto custom_directory_key="downloads/custom_directory";
enum class DirectoryMode {System,Temporary,Custom};
struct DownloadPreferences {
    bool ask_path=false;
    DirectoryMode directory=DirectoryMode::System;
    QString custom_directory;
    bool operator==(const DownloadPreferences&)const=default;
};
struct DownloadLocations {QString system,temporary;};
// Device-local values, never account/server-synced filesystem paths. The caller
// supplies platform locations; no dialogs, global QSettings, file writes or
// temporary-file lifetime are hidden in the resolver.
QString normalized_custom_directory(QString);
DownloadPreferences read_preferences(QSettings&);
bool set_ask_path(QSettings&,bool);
bool set_directory(QSettings&,DirectoryMode,QString custom={});
QString directory_label(const DownloadPreferences&,bool system_available=true);
QString resolve_directory(const DownloadPreferences&,const DownloadLocations&);
}
