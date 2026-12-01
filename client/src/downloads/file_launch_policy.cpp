#include "downloads/file_launch_policy.h"
#include <QFileInfo>
#include <QMimeDatabase>
#include <QMimeType>
#include <QSettings>
#include <QVariant>
#include <QHash>
#include <algorithm>
#include <array>

namespace telegram_like::client::downloads {
namespace {
// Extension vocabulary and decision branches checked against pinned 7.4.4
// core/mime_type.cpp and data_document_resolver.cpp. Local policy has no UI,
// network, process launcher or account state. Platform adapters own execution.
QStringList words(const QString& text){return text.split(' ',Qt::SkipEmptyParts);}
void canonicalize(QStringList& values){values.removeDuplicates();std::sort(values.begin(),values.end());}
const QHash<QString,FileNameType>& types(){
    static const auto result=[] {
        QHash<QString,FileNameType> map;
        const auto add=[&](FileNameType type,const QString& values){for(const auto& value:words(values))map.insert(value,type);};
        add(FileNameType::Image,QStringLiteral("afdesign ai avif bmp dng gif heic icns ico jfif jpeg jpg jpg-large jxl nef png png-large psd qoi raw sketch svg tga tif tiff webp"));
        add(FileNameType::Video,QStringLiteral("3g2 3gp 3gpp aep avi flv h264 m4s m4v mkv mov mp4 mpeg mpg ogv srt tgs tgv vob webm wmv"));
        add(FileNameType::Audio,QStringLiteral("aac ac3 aif amr caf cda cue flac m4a m4b mid midi mp3 ogg opus wav wma"));
        add(FileNameType::Document,QStringLiteral("pdf doc docx ppt pptx pps ppsx xls xlsx txt rtf odt ods odp csv text log tl tex xspf xml djvu diag ps ost kml pub epub mobi cbr cbz fb2 prc ris pem p7b m3u m3u8 wpd wpl htm html xhtml key"));
        add(FileNameType::Archive,QStringLiteral("7z arj bz2 gz rar tar xz z zip zst"));
        add(FileNameType::ThemeFile,QStringLiteral("tdesktop-theme tdesktop-palette tgios-theme attheme"));
        add(FileNameType::OtherBenign,QStringLiteral("c cc cpp cxx h m mm swift cs ts class java css ninja cmake patch diff plist gyp gitignore strings asoundrc torrent csr json xaml md keylayout sql sln xib mk dmg img iso vcd pdb eot ics ips ipa core mem pcap ovpn part pcapng dmp pkpass dat zxp crash file bak gbr plain dlc fon fnt otf ttc ttf gpx db rss cur tdesktop-endpoints"));
#ifdef Q_OS_WIN
        add(FileNameType::Executable,QStringLiteral("ad ade adp ahk app application appref-ms asp aspx asx bas bat bin cab cdxml cer cfg cgi chi chm cmd cnt com conf cpl crt csh der diagcab dll drv eml exe fon fxp gadget grp hlp hpj hta htt inf ini ins inx isp isu its jar jnlp job js jse jsp key ksh lexe library-ms lnk local lua mad maf mag mam manifest maq mar mas mat mau mav maw mcf mda mdb mde mdt mdw mdz mht mhtml mjs mmc mof msc msg msh msh1 msh2 msh1xml msh2xml mshxml msi msp mst ops osd paf pcd phar php php3 php4 php5 php7 phps php-s pht phtml pif pl plg pm pod prf prg ps1 ps2 ps1xml ps2xml psc1 psc2 psd1 psm1 pssc pst py py3 pyc pyd pyi pyo pyw pyzw pyz rb reg rgs scf scr sct search-ms settingcontent-ms sh shb shs slk sys swf t tmp u3p url vb vbe vbp vbs vbscript vdx vsmacros vsd vsdm vsdx vss vssm vssx vst vstm vstx vsw vsx vtx website wlua ws wsc wsf wsh xbap xll xlsb xlsm xnk xs"));
#elif defined(Q_OS_MACOS)
        add(FileNameType::Executable,QStringLiteral("applescript action app bin command csh osx workflow terminal url caction mpkg pkg scpt scptd xhtm xhtml webarchive"));
#else
        add(FileNameType::Executable,QStringLiteral("bin csh deb desktop ksh out pet pkg pup rpm run sh shar slp zsh"));
#endif
        return map;
    }();return result;
}
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
bool inherits_any(const QMimeType& type,const QStringList& parents){return std::any_of(parents.begin(),parents.end(),[&](const auto& parent){return type.inherits(parent);});}
#endif
}
QString file_extension(const QString& path){const auto dot=path.lastIndexOf('.'),slash=std::max(path.lastIndexOf('/'),path.lastIndexOf('\\'));return dot>slash?path.mid(dot+1):QString();}
FileNameType file_name_type(const QString& path){return types().value(file_extension(path).toLower(),FileNameType::Unknown);}
FileLaunchType detect_file_launch_type(const QString& path){
    FileLaunchType result{file_extension(path).toLower(),file_name_type(path)};
    if(result.name_type==FileNameType::Executable)return result;
    static const auto ipExtensions=[] {
        auto extensions=QStringLiteral("htm html svg m4v m3u m3u8 xhtml xml kml kmz xspf wpl");
#ifdef Q_OS_MACOS
        extensions+=QStringLiteral(" docx dotx docm dotm xlsx xltx xlsm xltm xlsb pptx ppsx potx pptm ppsm potm");
#endif
        return words(extensions);
    }();
    if(ipExtensions.contains(result.extension)){result.ip_revealing=true;return result;}
    const auto type=QMimeDatabase().mimeTypeForFile(QFileInfo(path));
    result.ip_revealing=words(QStringLiteral("text/html image/svg+xml application/vnd.google-earth.kml+xml application/vnd.google-earth.kmz")).contains(type.name());
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if(!QMimeDatabase().mimeTypesForFileName(path).isEmpty())return result;
    if(inherits_any(type,words(QStringLiteral("text/html image/svg+xml application/vnd.google-earth.kml+xml application/vnd.google-earth.kmz application/xml application/xhtml+xml application/xspf+xml audio/x-mpegurl application/vnd.apple.mpegurl application/vnd.ms-wpl"))))result.ip_revealing=true;
    else if(words(QStringLiteral("application/x-executable application/x-pie-executable application/x-desktop")).contains(type.name())||inherits_any(type,words(QStringLiteral("application/x-shellscript application/vnd.debian.binary-package application/x-rpm")))){result.name_type=FileNameType::Executable;result.by_content=true;}
    else if(inherits_any(type,words(QStringLiteral("audio/x-scpls audio/x-ms-asx application/x-executable application/x-sharedlib application/x-ms-dos-executable application/x-msdownload application/vnd.flatpak application/vnd.flatpak.ref application/vnd.flatpak.repo")))){result.name_type=FileNameType::Unknown;result.by_content=true;}
#endif
    return result;
}
FileOpenDecision decide_file_open(const FileLaunchType& type,const FileOpenPreferences& prefs,bool verified){
    if(type.extension.isEmpty())return {FileOpenAction::ChooseApplication,FileWarning::None,false};
    if(verified)return {};
    const bool ip=type.ip_revealing&&prefs.ip_reveal_warning;
    const bool unknown=type.name_type==FileNameType::Unknown,executable=type.name_type==FileNameType::Executable;
    if(!ip&&!((unknown||executable)&&(type.by_content||!prefs.trusted_extensions.contains(type.extension))))return {};
    return {FileOpenAction::Confirm,ip?FileWarning::IpReveal:executable?FileWarning::Executable:FileWarning::Unknown,ip||(!type.by_content&&!type.extension.contains(' '))};
}
bool remember_file_confirmation(FileOpenPreferences& prefs,const FileLaunchType& type,const FileOpenDecision& shown){
    if(shown.action!=FileOpenAction::Confirm||!shown.can_remember||type.extension.isEmpty())return false;
    // The displayed warning kind is captured before the native dialog. Merge
    // into live settings without changing a different field concurrently.
    if(shown.warning==FileWarning::IpReveal)prefs.ip_reveal_warning=false;
    else if(shown.warning==FileWarning::Executable||shown.warning==FileWarning::Unknown){prefs.trusted_extensions.push_back(type.extension);canonicalize(prefs.trusted_extensions);}
    else return false;
    return true;
}
QStringList parse_trusted_extensions(QString text){auto values=text.left(10240).split(' ',Qt::SkipEmptyParts).mid(0,1024);canonicalize(values);return values;}
bool has_file_open_overrides(const FileOpenPreferences& prefs){return !prefs.trusted_extensions.isEmpty()||!prefs.ip_reveal_warning;}
FileOpenPreferences read_file_open_preferences(QSettings& settings){FileOpenPreferences result;result.trusted_extensions=settings.value(trusted_extensions_key).toStringList();canonicalize(result.trusted_extensions);result.ip_reveal_warning=settings.value(ip_reveal_warning_key,true).toBool();return result;}
bool set_file_open_preferences(QSettings& settings,FileOpenPreferences prefs){
    for(const auto& value:prefs.trusted_extensions)if(value.isEmpty()||value.contains(QChar(u'\0')))return false;
    canonicalize(prefs.trusted_extensions);
    const std::array<QString,2> keys={trusted_extensions_key,ip_reveal_warning_key};std::array<bool,2> present;std::array<QVariant,2> before;
    for(int i=0;i<2;++i){present[i]=settings.contains(keys[i]);before[i]=settings.value(keys[i]);}
    settings.setValue(trusted_extensions_key,prefs.trusted_extensions);settings.setValue(ip_reveal_warning_key,prefs.ip_reveal_warning);settings.sync();if(settings.status()==QSettings::NoError)return true;
    for(int i=0;i<2;++i)if(present[i])settings.setValue(keys[i],before[i]);else settings.remove(keys[i]);settings.sync();return false;
}
}
