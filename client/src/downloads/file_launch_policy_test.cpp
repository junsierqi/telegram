#include "downloads/file_launch_policy.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdlib>
#include <iostream>
using namespace telegram_like::client::downloads;
void check(bool ok){if(!ok)std::abort();}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);check(argc==2);QDir root(QString::fromLocal8Bit(argv[1]));check(root.exists());QTemporaryDir temporary(root.filePath("file-policy-XXXXXX"));check(temporary.isValid()&&QFileInfo(temporary.path()).dir().canonicalPath()==root.canonicalPath());const QDir dir(temporary.path());
    QSettings settings(dir.filePath("settings.ini"),QSettings::IniFormat);auto prefs=read_file_open_preferences(settings);check(prefs.ip_reveal_warning&&prefs.trusted_extensions.isEmpty()&&!has_file_open_overrides(prefs));
    check(file_extension("C:/folder.name/file.TXT")=="TXT"&&file_extension("C:\\folder.name\\file").isEmpty()&&file_extension("noext").isEmpty()&&file_extension("last.").isEmpty());
    check(file_name_type("a.png")==FileNameType::Image&&file_name_type("a.mp4")==FileNameType::Video&&file_name_type("a.opus")==FileNameType::Audio&&file_name_type("a.pdf")==FileNameType::Document&&file_name_type("a.zip")==FileNameType::Archive&&file_name_type("a.tdesktop-theme")==FileNameType::ThemeFile&&file_name_type("a.json")==FileNameType::OtherBenign&&file_name_type("a.unlisted-type")==FileNameType::Unknown);
#ifdef Q_OS_WIN
    check(file_name_type("a.ExE")==FileNameType::Executable&&file_name_type("a.key")==FileNameType::Executable&&file_name_type("a.fon")==FileNameType::Executable&&file_name_type("a.py")==FileNameType::Executable);
#endif
    const FileLaunchType executable{"exe",FileNameType::Executable},unknown{"odd",FileNameType::Unknown},known{"txt",FileNameType::Document},ip{"svg",FileNameType::Image,true},content{"txt",FileNameType::Executable,false,true},spaced{"odd type",FileNameType::Unknown};
    check(decide_file_open(known,prefs).action==FileOpenAction::Open&&decide_file_open({},prefs,true).action==FileOpenAction::ChooseApplication);
    const auto exeDecision=decide_file_open(executable,prefs);check(exeDecision.warning==FileWarning::Executable&&exeDecision.can_remember);check(decide_file_open(unknown,prefs).warning==FileWarning::Unknown&&decide_file_open(ip,prefs).warning==FileWarning::IpReveal);check(decide_file_open(executable,prefs,true).action==FileOpenAction::Open&&decide_file_open(ip,prefs,true).action==FileOpenAction::Open);
    check(!decide_file_open(content,prefs).can_remember&&!decide_file_open(spaced,prefs).can_remember);
    check(remember_file_confirmation(prefs,executable,exeDecision)&&prefs.trusted_extensions==QStringList{"exe"}&&prefs.ip_reveal_warning);check(decide_file_open(executable,prefs).action==FileOpenAction::Open&&decide_file_open(content,prefs).action==FileOpenAction::Confirm);
    const auto ipDecision=decide_file_open(ip,prefs);prefs.ip_reveal_warning=false;check(remember_file_confirmation(prefs,ip,ipDecision)&&prefs.trusted_extensions==QStringList{"exe"}&&!prefs.ip_reveal_warning);check(decide_file_open(ip,prefs).action==FileOpenAction::Open);check(!remember_file_confirmation(prefs,content,decide_file_open(content,prefs)));
    check(parse_trusted_extensions("  exe  txt exe .PNG ")==QStringList({".PNG","exe","txt"}));check(parse_trusted_extensions(QString(11000,'x')).front().size()==10240);QStringList many;for(int i=0;i<1100;++i)many<<QString::number(i);check(parse_trusted_extensions(many.join(' ')).size()==1024);
    settings.setValue("downloads/ask_path",true);check(set_file_open_preferences(settings,prefs)&&settings.value("downloads/ask_path").toBool());{QSettings reopened(settings.fileName(),QSettings::IniFormat);check(read_file_open_preferences(reopened)==prefs);}auto bad=prefs;bad.trusted_extensions<<QString("bad")+QChar(u'\0');check(!set_file_open_preferences(settings,bad)&&read_file_open_preferences(settings)==prefs);
    QFile block(dir.filePath("not-a-folder"));check(block.open(QIODevice::WriteOnly));block.write("owned");block.close();QSettings denied(block.fileName()+"/settings.ini",QSettings::IniFormat);check(!set_file_open_preferences(denied,prefs)&&read_file_open_preferences(denied)==FileOpenPreferences{});
    const auto path=dir.filePath("reveal.svg");QFile svg(path);check(svg.open(QIODevice::WriteOnly));svg.write("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2\" height=\"2\"></svg>");svg.close();const auto detected=detect_file_launch_type(path);check(detected.ip_revealing&&detected.name_type==FileNameType::Image&&!detected.by_content);
    std::cout<<"[ok] shared QtCore source file launch names/platform priorities/IP flags/verified-extensionless decisions/remember branches/parser limits/local persistence/independent settings/failed-sync rollback; host fixture only\n";
}
