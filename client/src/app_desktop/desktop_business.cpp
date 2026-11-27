#include "app_desktop/desktop_business.h"
#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/design_tokens.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QtMath>
#include <algorithm>

namespace telegram_like::client::app_desktop {
namespace {
constexpr int Day=1440,Week=7*Day,NextDay=360;
const QJsonObject& businessCatalog(){static const auto c=[] {QFile f(":/business/catalog.json");if(!f.open(QIODevice::ReadOnly))return QJsonObject();return QJsonDocument::fromJson(f.readAll()).object();}();return c;}
NativeBusinessIntervals merge(NativeBusinessIntervals values){
    std::sort(values.begin(),values.end(),[](auto a,auto b){return a.start<b.start;});NativeBusinessIntervals result;
    for(const auto value:values){if(value.start>=value.end)continue;if(!result.empty()&&value.start<=result.back().end)result.back().end=std::max(result.back().end,value.end);else result.push_back(value);}return result;
}
QColor businessColor(const char* key,bool muted=false){return native_theme_color(key,QColor(muted?design::active_theme().text_secondary:design::active_theme().text_primary));}
}
NativeBusinessIntervals nativeBusinessNormalize(NativeBusinessIntervals values,bool weekly){
    if(!weekly)return merge(std::move(values));
    NativeBusinessIntervals result;
    for(auto v:values){v.start=std::clamp(v.start,0,Week);v.end=std::clamp(v.end,0,Week+NextDay);if(v.start>=v.end)continue;if(v.end>Week){result.push_back({0,v.end-Week});v.end=Week;}if(v.start<v.end)result.push_back(v);}
    return merge(std::move(result));
}
NativeBusinessIntervals nativeBusinessDay(const NativeBusinessIntervals& week,int day){
    if(day<0||day>=7)return{};NativeBusinessIntervals values;
    for(const auto v:week)for(int shift:{-Week,0,Week}){
        const int start=std::max(v.start+shift,(day-1)*Day)-day*Day,end=std::min(v.end+shift,(day+2)*Day)-day*Day;
        if(start<end)values.push_back({start,end});
    }
    values=merge(std::move(values));values.erase(std::remove_if(values.begin(),values.end(),[](auto v){return v.end<=0||v.start>=Day;}),values.end());
    if(!values.empty()&&values.back().start<=0&&values.back().end>=Day)values.back()={0,Day};
    else if(!values.empty()&&values.back().end>Day+NextDay)values.back().end=Day;
    if(!values.empty()&&values.front().start<=0){if(values.front().start<0&&values.front().end<=NextDay&&values.front().start>-Day)values.removeFirst();else{values.front().start=0;values.front().end=std::min(Day,values.front().end);if(values.front().start>=values.front().end)values.removeFirst();}}
    return values;
}
NativeBusinessIntervals nativeBusinessReplaceDay(const NativeBusinessIntervals& week,int day,NativeBusinessIntervals replacement){
    if(day<0||day>=7)return week;const int start=day*Day,end=start+Day;NativeBusinessIntervals result;
    const auto normalized=nativeBusinessNormalize(week,true);
    for(const auto v:normalized){
        // A normalized Sunday overnight tail is stored at the week's front.
        if(day==6&&normalized.size()>1&&normalized.back().start>=start
            &&normalized.back().end==Week&&v.start==0&&v.end<=NextDay)continue;
        if(v.end<=start||v.start>=end){result.push_back(v);continue;}
        // The <=06:00 continuation belongs to the preceding business day.
        if(v.end<=start+NextDay&&(v.start<start||(!day&&v.start==0&&!normalized.empty()&&normalized.back().end>=Week))){result.push_back(v);continue;}
        if(v.start>=start&&v.start<end&&v.end<=end+NextDay)continue;
        // Retain both sides of a merged multi-day interval.
        if(v.start<start)result.push_back({v.start,start});if(v.end>end)result.push_back({end,v.end});
    }
    for(auto v:replacement){v.start=std::clamp(v.start,0,Day-1);v.end=std::clamp(v.end,0,Day+NextDay);if(v.start<v.end)result.push_back({start+v.start,start+v.end});}
    return nativeBusinessNormalize(std::move(result),true);
}
bool nativeBusinessFullDay(const NativeBusinessIntervals& values){return !values.empty()&&values.front().start==0&&(values.front().end==Day||values.front().end==Day-1);}
bool nativeBusinessCanAdd(const NativeBusinessIntervals& values){return values.empty()||values.back().end+1<Day;}
NativeBusinessIntervals nativeBusinessAddInterval(NativeBusinessIntervals values){
    if(values.empty())values.push_back({480,1200});else if(nativeBusinessCanAdd(values)){const int last=values.back().end,from=std::max(std::min(last+30,Day-30),last+1);values.push_back({from,from+240});}return values;
}
QString nativeBusinessLabel(const char* key){return businessCatalog()["labels"].toObject()[key].toString();}
QString nativeBusinessTime(int minute,bool explicitNextDay){
    const bool next=minute>Day||(explicitNextDay&&minute==Day);const int value=minute>=Day?minute-Day:minute;const auto time=QString("%1:%2").arg(value/60,2,10,QChar('0')).arg(value%60,2,10,QChar('0'));return next?nativeBusinessLabel("lng_hours_next_day").replace("{time}",time):time;
}
QString nativeBusinessDayStatus(const NativeBusinessIntervals& values){
    if(values.empty())return nativeBusinessLabel("lng_hours_closed");if(nativeBusinessFullDay(values))return nativeBusinessLabel("lng_hours_open_full");QStringList lines;for(auto v:values)lines.push_back(nativeBusinessTime(v.start)+" - "+nativeBusinessTime(v.end));return lines.join(", ");
}
QString nativeBusinessTimezoneName(const NativeBusinessTimezone& zone){const qint64 offset=zone.utcOffset;const auto absolute=qAbs(offset);return QString("(UTC%1%2:%3) %4").arg(offset<0?"-":"+").arg(absolute/3600).arg((absolute%3600)/60,2,10,QChar('0')).arg(zone.name);}

NativeBusinessWeekRow::NativeBusinessWeekRow(QString day,QAbstractButton* toggle,QWidget* parent):QPushButton(std::move(day),parent),toggle_(toggle),toggleArea_(new QPushButton(this)),ripple_(this){
    setFixedHeight(48);setFlat(true);setAutoDefault(false);setFocusPolicy(Qt::StrongFocus);setCursor(Qt::PointingHandCursor);setMouseTracking(true);
    toggle_->setParent(toggleArea_);toggle_->setAttribute(Qt::WA_TransparentForMouseEvents);toggle_->setFocusPolicy(Qt::NoFocus);toggle_->setAccessibleName(text());
    auto* area=static_cast<QPushButton*>(toggleArea_);area->setFlat(true);area->setAutoDefault(false);area->setStyleSheet("background:transparent;border:none;");area->setAccessibleName(text()+" enabled");connect(area,&QPushButton::clicked,toggle_,&QAbstractButton::click);setIntervals({});
}
void NativeBusinessWeekRow::setIntervals(const NativeBusinessIntervals& values){status_=nativeBusinessDayStatus(values);const QSignalBlocker blocked(toggle_);toggle_->setChecked(!values.empty());setAccessibleDescription(status_);update();}
void NativeBusinessWeekRow::resizeEvent(QResizeEvent* e){QPushButton::resizeEvent(e);toggleArea_->setGeometry(width()-70,0,70,height());toggle_->move(70-20-toggle_->width(),(height()-toggle_->height())/2);}
void NativeBusinessWeekRow::paintEvent(QPaintEvent*){
    QPainter p(this);p.fillRect(rect(),native_theme_color("boxBg",QColor(design::active_theme().surface)));if(underMouse()||hasFocus())p.fillRect(rect(),native_theme_color("windowBgOver",QColor(0,0,0,12)));ripple_.paint(p,native_theme_color("windowBgRipple",QColor(0,0,0,28)));
    p.fillRect(width()-71,6,1,36,native_theme_color("windowBgOver",QColor(0,0,0,12)));QFont f("Open Sans");f.setPixelSize(14);p.setFont(f);p.setPen(businessColor("windowFg"));p.drawText(QPointF(22,4+qRound(QFontMetricsF(f).ascent())),QFontMetrics(f).elidedText(text(),Qt::ElideRight,std::max(0,width()-103)));f.setPixelSize(13);p.setFont(f);p.setPen(businessColor("windowSubTextFg",true));const int top=44-QFontMetrics(f).height();p.drawText(QPointF(22,top+qRound(QFontMetricsF(f).ascent())),QFontMetrics(f).elidedText(status_,Qt::ElideRight,std::max(0,width()-103)));
}
void NativeBusinessWeekRow::mousePressEvent(QMouseEvent* e){if(e->button()==Qt::LeftButton)ripple_.start(e->position(),rect());QPushButton::mousePressEvent(e);}
void NativeBusinessWeekRow::mouseReleaseEvent(QMouseEvent* e){ripple_.stop();QPushButton::mouseReleaseEvent(e);}
void NativeBusinessWeekRow::hideEvent(QHideEvent* e){ripple_.clear();QPushButton::hideEvent(e);}

NativeBusinessHoursIllustration::NativeBusinessHoursIllustration(QWidget* parent):QWidget(parent){
    setFixedSize(100,100);setObjectName("businessHoursIllustration");frames_=std::max(1,businessCatalog()["animation"].toObject()["frames"].toInt());timer_.setInterval(16);connect(&timer_,&QTimer::timeout,this,[this]{frame_=std::min(frames_-1,int(elapsed_.elapsed()*60/1000));update();if(frame_==frames_-1)timer_.stop();});native_animation_watch(this,[this]{if(!native_animation_allowed(NativeAnimationCategory::Interface))finish();});
}
void NativeBusinessHoursIllustration::finish(){timer_.stop();frame_=frames_-1;update();}
void NativeBusinessHoursIllustration::showEvent(QShowEvent* e){QWidget::showEvent(e);frame_=0;elapsed_.restart();if(native_animation_allowed(NativeAnimationCategory::Interface))timer_.start();else finish();}
void NativeBusinessHoursIllustration::hideEvent(QHideEvent* e){timer_.stop();atlas_=QImage();scale_=0;QWidget::hideEvent(e);}
void NativeBusinessHoursIllustration::paintEvent(QPaintEvent*){const int scale=std::clamp(qCeil(devicePixelRatioF()),1,3);if(scale!=scale_){scale_=scale;atlas_=QImage(QString(":/business/hours@%1x.png").arg(scale));}const int f=std::clamp(property("nativeBusinessFrameOverride").isValid()?property("nativeBusinessFrameOverride").toInt():frame_,0,frames_-1),side=100*scale;QPainter p(this);p.setRenderHint(QPainter::SmoothPixmapTransform);p.drawImage(rect(),atlas_,QRect((f%20)*side,(f/20)*side,side,side));}
void NativeBusinessTimeFrame::paintEvent(QPaintEvent*){QPainter p(this);p.fillRect(0,80,width(),2,native_theme_color("activeLineFg",QColor(design::active_theme().primary)));p.fillRect(0,120,width(),2,native_theme_color("activeLineFg",QColor(design::active_theme().primary)));QFont f("Open Sans");f.setPixelSize(14);p.setFont(f);p.setPen(businessColor("boxTextFg"));p.drawText(rect(),Qt::AlignCenter,":");}
} // namespace telegram_like::client::app_desktop
