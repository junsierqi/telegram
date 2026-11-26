#include "app_desktop/desktop_auto_download.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <algorithm>
#include <cmath>

namespace telegram_like::client::app_desktop {
namespace {
using Source=NativeAutoDownloadSource;
using Type=NativeAutoDownloadType;
using Override=NativeAutoDownloadOverride;
constexpr int sourceIndex(Source source){return static_cast<int>(source);}
constexpr int typeIndex(Type type){return static_cast<int>(type);}
bool autoplay(Type type){return type==Type::Video||type==Type::RoundVideo||type==Type::Gif;}
bool streamed(Type type){return type==Type::Voice||type==Type::Music;}
NativeAutoDownloadRule defaults(Source source){
    NativeAutoDownloadRule result;
    for(int i=0;i<7;++i){
        const auto type=static_cast<Type>(i);
        result.setLimit(type,autoplay(type)?50*NativeAutoDownloadSettings::Megabyte:
            source==Source::Channel&&(type==Type::File||type==Type::Music)?0:8*NativeAutoDownloadSettings::Megabyte);
    }
    return result;
}
}

qint64 NativeAutoDownloadRule::limit(Type type)const{return limits[typeIndex(type)];}
void NativeAutoDownloadRule::setLimit(Type type,qint64 bytes){limits[typeIndex(type)]=std::clamp(bytes,qint64(0),NativeAutoDownloadSettings::MaxLimit);}
bool NativeAutoDownloadRule::enabled()const{
    for(int i=0;i<7;++i)if(!streamed(static_cast<Type>(i))&&limits[i]>0)return true;
    return false;
}
qint64 NativeAutoDownloadRule::downloadLimit()const{return std::max(limit(Type::Photo),limit(Type::File));}
qint64 NativeAutoDownloadRule::autoplayLimit()const{return std::max({limit(Type::Video),limit(Type::RoundVideo),limit(Type::Gif)});}

NativeAutoDownloadSettings::NativeAutoDownloadSettings(){
    for(int i=0;i<3;++i)rules_[i]=defaults(static_cast<Source>(i));
}
NativeAutoDownloadRule& NativeAutoDownloadSettings::rule(Source source){return rules_[sourceIndex(source)];}
const NativeAutoDownloadRule& NativeAutoDownloadSettings::rule(Source source)const{return rules_[sourceIndex(source)];}
void NativeAutoDownloadSettings::setEnabled(Source source,bool enabled){rule(source)=enabled?defaults(source):NativeAutoDownloadRule();}
Override NativeAutoDownloadSettings::peerOverride(const QString& peer)const{return overrides_.value(peer,Override::Default);}
void NativeAutoDownloadSettings::setPeerOverride(const QString& peer,Override value){
    if(peer.isEmpty())return;
    if(value==Override::Default)overrides_.remove(peer);else overrides_.insert(peer,value);
}
bool NativeAutoDownloadSettings::allows(Source source,Type type,qint64 size,const QString& peer)const{
    if(size<0)return false;
    const auto override=peerOverride(peer);
    if(override==Override::Never)return false;
    auto limit=rule(source).limit(type);
    if(override==Override::Always){
        // Original ForceAllowed excludes streaming-only voice/music. A zero
        // user limit falls back to the default for this exact source/type.
        if(streamed(type))return false;
        if(limit<=0)limit=defaults(source).limit(type);
    }
    return limit>0&&size<=limit;
}
QJsonObject NativeAutoDownloadSettings::toJson()const{
    QJsonArray rules;
    for(const auto& rule:rules_){QJsonArray values;for(auto limit:rule.limits)values.append(limit);rules.append(values);}
    QJsonObject exceptions;
    for(auto it=overrides_.cbegin();it!=overrides_.cend();++it)exceptions.insert(it.key(),static_cast<int>(it.value()));
    return {{"version",1},{"rules",rules},{"exceptions",exceptions}};
}
NativeAutoDownloadSettings NativeAutoDownloadSettings::fromJson(const QJsonObject& object,bool* valid){
    if(valid)*valid=false;
    NativeAutoDownloadSettings result;
    const auto rules=object.value("rules").toArray();
    if(object.value("version").toInt()!=1||rules.size()!=3)return result;
    for(int source=0;source<3;++source){
        const auto values=rules[source].toArray();if(values.size()!=7)return NativeAutoDownloadSettings();
        for(int type=0;type<7;++type){
            const auto value=values[type].toDouble(-1);
            if(!values[type].isDouble()||!std::isfinite(value)||value<0||value>MaxLimit||std::floor(value)!=value)return NativeAutoDownloadSettings();
            result.rules_[source].limits[type]=qint64(value);
        }
    }
    const auto exceptions=object.value("exceptions").toObject();
    for(auto it=exceptions.begin();it!=exceptions.end();++it){
        const auto value=it.value().toInt();
        if(value==int(Override::Always)||value==int(Override::Never))result.setPeerOverride(it.key(),static_cast<Override>(value));
    }
    if(valid)*valid=true;
    return result;
}
QString NativeAutoDownloadSettings::settingsKey(const QString& scope){
    return "media/auto_download/"+QString::fromLatin1(QCryptographicHash::hash(scope.toUtf8(),QCryptographicHash::Sha256).toHex())+"/settings";
}
NativeAutoDownloadSettings NativeAutoDownloadSettings::load(QSettings& settings,const QString& scope){
    bool valid=false;
    auto result=fromJson(QJsonDocument::fromJson(settings.value(settingsKey(scope)).toByteArray()).object(),&valid);
    if(!valid&&!settings.value("media/auto_download_photos",true).toBool())
        for(int i=0;i<3;++i)result.rule(static_cast<Source>(i)).setLimit(Type::Photo,0);
    return result;
}
void NativeAutoDownloadSettings::save(QSettings& settings,const QString& scope)const{
    settings.setValue(settingsKey(scope),QJsonDocument(toJson()).toJson(QJsonDocument::Compact));
}

qint64 native_auto_download_size_limit(int index){
    const int step=std::clamp(index,0,99)+1;
    const int mb=step<=10?step:step<=30?10+(step-10)*2:step<=40?50+(step-30)*5:
        step<=60?100+(step-40)*10:step<=70?300+(step-60)*20:step<=80?500+(step-70)*50:
        step<=90?1000+(step-80)*100:2000+(step-90)*200;
    return qint64(mb)*NativeAutoDownloadSettings::Megabyte;
}
int native_auto_download_limit_index(qint64 bytes){
    int result=0;
    for(int i=1;i<100;++i)if(std::abs(native_auto_download_size_limit(i)-bytes)<std::abs(native_auto_download_size_limit(result)-bytes))result=i;
    return result;
}
NativeAutoDownloadSource native_auto_download_source(const QString& kind){
    return kind=="group"||kind=="supergroup"||kind=="megagroup"?Source::Group:kind=="channel"?Source::Channel:Source::User;
}
} // namespace telegram_like::client::app_desktop
