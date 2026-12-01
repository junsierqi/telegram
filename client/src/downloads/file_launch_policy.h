#pragma once
#include <QString>
#include <QStringList>
class QSettings;
namespace telegram_like::client::downloads {
enum class FileNameType {Unknown,Executable,Image,Video,Audio,Document,Archive,ThemeFile,OtherBenign};
struct FileLaunchType {
    QString extension;
    FileNameType name_type=FileNameType::Unknown;
    bool ip_revealing=false,by_content=false;
};
struct FileOpenPreferences {
    QStringList trusted_extensions;
    bool ip_reveal_warning=true;
    bool operator==(const FileOpenPreferences&)const=default;
};
enum class FileOpenAction {Open,ChooseApplication,Confirm};
enum class FileWarning {None,Executable,Unknown,IpReveal};
struct FileOpenDecision {
    FileOpenAction action=FileOpenAction::Open;
    FileWarning warning=FileWarning::None;
    bool can_remember=false;
};
inline constexpr auto trusted_extensions_key="file_open/trusted_extensions";
inline constexpr auto ip_reveal_warning_key="file_open/ip_reveal_warning";
QString file_extension(const QString&);
FileNameType file_name_type(const QString&);
FileLaunchType detect_file_launch_type(const QString&);
FileOpenDecision decide_file_open(const FileLaunchType&,const FileOpenPreferences&,bool verified_peer=false);
bool remember_file_confirmation(FileOpenPreferences&,const FileLaunchType&,const FileOpenDecision& shown);
QStringList parse_trusted_extensions(QString);
bool has_file_open_overrides(const FileOpenPreferences&);
FileOpenPreferences read_file_open_preferences(QSettings&);
bool set_file_open_preferences(QSettings&,FileOpenPreferences);
}
