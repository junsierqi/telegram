#include "app_desktop/desktop_media_playback.h"
#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_widgets.h"

#include <QAbstractButton>
#include <QApplication>
#include <QEnterEvent>
#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QGraphicsOpacityEffect>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QPointer>
#include <QRegion>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace telegram_like::client::app_desktop {
namespace {
qreal unit(qreal value){return std::clamp(std::isfinite(value)?value:0.,0.,1.);}
QColor ink(const char* name,QColor fallback){return native_theme_color(name,fallback);}
QColor mix(QColor a,QColor b,qreal t){return QColor::fromRgbF(a.redF()+(b.redF()-a.redF())*t,a.greenF()+(b.greenF()-a.greenF())*t,a.blueF()+(b.blueF()-a.blueF())*t,a.alphaF()+(b.alphaF()-a.alphaF())*t);}
class MediaButton final : public QAbstractButton {
public:
    MediaButton(QWidget* parent,int side):QAbstractButton(parent),hover_(this),activeAnimation_(this),ripple_(this){
        setFixedSize(side,side);setFocusPolicy(Qt::StrongFocus);setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_TranslucentBackground);setStyleSheet("background:transparent;");
        activeAnimation_.setDuration(150);connect(&activeAnimation_,&QVariantAnimation::valueChanged,this,[this](const QVariant& v){active_=v.toReal();update();});
        hover_.setDuration(150);connect(&hover_,&QVariantAnimation::valueChanged,this,[this](const QVariant& v){over_=v.toReal();update();});
    }
    void configure(QString key,QString label){key_=std::move(key);setAccessibleName(label);setToolTip(label);update();}
    void configureSettings(qreal speed){settings_=true;speed_=speed;configure(":/controls/media_video_settings","Playback speed");}
    void setActive(bool value){if(activeTarget_==value)return;activeTarget_=value;activeAnimation_.stop();activeAnimation_.setStartValue(active_);activeAnimation_.setEndValue(value?1.:0.);activeAnimation_.start();}
protected:
    void enterEvent(QEnterEvent* e)override{animate(1.);QAbstractButton::enterEvent(e);}
    void leaveEvent(QEvent* e)override{animate(hasFocus()?1.:0.);QAbstractButton::leaveEvent(e);}
    void focusInEvent(QFocusEvent* e)override{animate(1.);QAbstractButton::focusInEvent(e);}
    void focusOutEvent(QFocusEvent* e)override{animate(underMouse()?1.:0.);QAbstractButton::focusOutEvent(e);}
    void mousePressEvent(QMouseEvent* e)override{if(e->button()==Qt::LeftButton)ripple_.start(e->position(),rect());QAbstractButton::mousePressEvent(e);}
    void mouseReleaseEvent(QMouseEvent* e)override{ripple_.stop();QAbstractButton::mouseReleaseEvent(e);}
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.save();QPainterPath mask;mask.addEllipse(QRectF(rect()));p.setClipPath(mask);ripple_.paint(p,ink("mediaviewPlaybackIconRipple",QColor(255,255,255,20)));p.restore();
        const auto normal=ink("mediaviewPlaybackIconFg",QColor(199,199,199)),over=ink("mediaviewPlaybackIconFgOver",Qt::white);
        const auto color=mix(normal,over,over_);
        const int scale=std::clamp(int(std::ceil(devicePixelRatioF())),1,3);const auto suffix=scale==1?QString():QString("@%1x").arg(scale);auto image=desktop_assets::native_grayscale_mask(QImage(key_+suffix+".png"),color);image.setDevicePixelRatio(scale);
        p.setOpacity(isEnabled()?1.:.5);
        p.save();if(settings_&&active_>0){p.translate(rect().center()+QPointF(.5,.5));p.rotate(active_*60);p.translate(-(rect().center()+QPointF(.5,.5)));}
        p.drawImage(QPoint((width()-24)/2,(height()-24)/2),image);p.restore();
        if(settings_&&qRound(speed_*10)!=10){
            const int rounded=qRound(speed_*10);const auto text=rounded%10?QString::number(rounded/10.):QString("%1X").arg(rounded/10);
            QFont font("Open Sans");font.setPixelSize(8);font.setBold(true);p.setFont(font);const QFontMetricsF metrics(font);
            const qreal w=metrics.horizontalAdvance(text),h=metrics.height();p.setCompositionMode(QPainter::CompositionMode_Source);p.setPen(QPen(Qt::transparent,1));p.setBrush(color);p.drawRoundedRect(QRectF(-.5,1.5,w+5,h+1),h/3,h/3);p.setPen(Qt::transparent);p.drawText(QPointF(2,2+metrics.ascent()),text);
        }
    }
private:
    void animate(qreal target){hover_.stop();hover_.setStartValue(over_);hover_.setEndValue(target);hover_.start();}
    QString key_;NativeVariantAnimation hover_,activeAnimation_;NativeRippleAnimation ripple_;qreal over_=0.,active_=0.,speed_=1.;bool settings_=false,activeTarget_=false;
};
class MediaSlider final : public QSlider {
public:
    MediaSlider(QWidget* parent,bool volume):QSlider(Qt::Horizontal,parent),volume_(volume),hover_(this),wheelFinished_(this){
        setRange(0,10000);setFixedHeight(12);setFocusPolicy(Qt::StrongFocus);setCursor(Qt::PointingHandCursor);setAttribute(Qt::WA_TranslucentBackground);setStyleSheet("background:transparent;");
        hover_.setDuration(150);connect(&hover_,&QVariantAnimation::valueChanged,this,[this](const QVariant& v){over_=v.toReal();update();});
        wheelFinished_.setSingleShot(true);wheelFinished_.setInterval(1000);connect(&wheelFinished_,&QTimer::timeout,this,[this]{emitValue(true);});
        connect(this,&QSlider::valueChanged,this,[this](int v){value_=v/10000.;emitValue(true);update();});
    }
    std::function<void(qreal,bool)> changed;
    std::function<qreal(qreal)> adjust;
    void assign(qreal value,qreal received=0.){if(!down_&&!wheelFinished_.isActive()){value_=unit(value);const QSignalBlocker b(this);QSlider::setValue(qRound(value_*10000));}received_=unit(received);update();}
    bool changing()const{return down_||wheelFinished_.isActive();}
    void setSpeedStyle(){speedStyle_=true;setMinimumHeight(0);setMaximumHeight(QWIDGETSIZE_MAX);update();}
    void setDividers(std::vector<qreal> positions){dividers_=std::move(positions);update();}
    void cancel(){down_=false;wheelFinished_.stop();if(mouseGrabber()==this)releaseMouse();animate(hasFocus()||underMouse()?1.:0.);}
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);
        if(speedStyle_){const auto active=ink("mediaviewTextLinkFg",QColor("#52b2f2")),inactive=ink("mediaviewMenuBgOver",QColor("#3a4047"));p.setBrush(inactive);p.drawRoundedRect(QRectF(0,height()/2.-3,width(),6),3,3);p.setBrush(active);p.drawRoundedRect(QRectF(0,height()/2.-3,width()*value_,6),3,3);p.drawEllipse(QPointF(value_*std::max(0,width()-6)+3,height()/2.),3,3);return;}
        const auto active=mix(ink("mediaviewPlaybackActive",QColor(199,199,199)),ink("mediaviewPlaybackActiveOver",Qt::white),over_);
        p.save();QRegion gaps;for(const auto position:dividers_)gaps+=QRect(qRound(position*width())-1,(height()-10)/2,2,10);if(!gaps.isEmpty())p.setClipRegion(QRegion(rect())-gaps);
        p.setBrush(ink("mediaviewPlaybackInactive",QColor(37,37,37)));p.drawRoundedRect(QRectF(0,4.5,width(),3),1.5,1.5);
        p.setBrush(ink("mediaviewPlaybackInactiveOver",QColor(71,71,71)));p.drawRoundedRect(QRectF(0,4.5,width()*std::max(value_,received_),3),1.5,1.5);
        p.setBrush(active);p.drawRoundedRect(QRectF(0,4.5,width()*value_,3),1.5,1.5);
        p.restore();
        const auto marker=isEnabled()?over_:0.;if(marker>0){const auto x=value_*std::max(0,width()-12)+6;p.drawEllipse(QPointF(x,6),6*marker,6*marker);}
    }
    void enterEvent(QEnterEvent* e)override{animate(1.);QSlider::enterEvent(e);}
    void leaveEvent(QEvent* e)override{if(!down_)animate(hasFocus()?1.:0.);QSlider::leaveEvent(e);}
    void focusInEvent(QFocusEvent* e)override{animate(1.);QSlider::focusInEvent(e);}
    void focusOutEvent(QFocusEvent* e)override{if(!down_)animate(underMouse()?1.:0.);QSlider::focusOutEvent(e);}
    void mousePressEvent(QMouseEvent* e)override{if(e->button()!=Qt::LeftButton){e->ignore();return;}down_=true;wheelFinished_.stop();animate(1.);from(e->position().x());e->accept();}
    void mouseMoveEvent(QMouseEvent* e)override{if(down_){from(e->position().x());e->accept();}else QSlider::mouseMoveEvent(e);}
    void mouseReleaseEvent(QMouseEvent* e)override{if(e->button()!=Qt::LeftButton||!down_){QSlider::mouseReleaseEvent(e);return;}down_=false;if(!underMouse())animate(0.);e->accept();emitValue(true);}
    void wheelEvent(QWheelEvent* e)override{if(!volume_||down_){e->ignore();return;}const auto d=e->angleDelta();const int delta=std::abs(d.x())>std::abs(d.y())?-d.x():d.y();value_=unit(value_+delta/1200.);update();wheelFinished_.start();e->accept();emitValue(false);}
    void keyPressEvent(QKeyEvent* e)override{
        auto value=value_;switch(e->key()){case Qt::Key_Left:case Qt::Key_Down:value-=.01;break;case Qt::Key_Right:case Qt::Key_Up:value+=.01;break;case Qt::Key_PageDown:value-=.1;break;case Qt::Key_PageUp:value+=.1;break;case Qt::Key_Home:value=0.;break;case Qt::Key_End:value=1.;break;default:QSlider::keyPressEvent(e);return;}value_=unit(value);update();e->accept();emitValue(true);
    }
private:
    void animate(qreal v){hover_.stop();hover_.setStartValue(over_);hover_.setEndValue(v);hover_.start();}
    void from(qreal x){value_=unit(x/std::max(1,width()));if(adjust)value_=unit(adjust(value_));update();emitValue(false);}
    void emitValue(bool finished){const auto callback=changed;if(callback)callback(value_,finished);}
    bool volume_=false,down_=false,speedStyle_=false;qreal value_=0.,received_=0.,over_=0.;NativeVariantAnimation hover_;QTimer wheelFinished_;std::vector<qreal> dividers_;
};
} // namespace
struct NativeMediaPlaybackControls::Impl {
    State state;
    MediaButton *play=nullptr,*volume=nullptr,*full=nullptr,*settings=nullptr,*pip=nullptr;
    MediaSlider *seek=nullptr,*volumeSlider=nullptr;
    QLabel *already=nullptr,*left=nullptr;
    QGraphicsOpacityEffect* opacity=nullptr;
    qint64 seeking=-1;
    qreal lastVolume=1.;
    QString caption;qint64 captionDuration=-1;std::vector<NativeMediaTimestamp> timestamps;bool labels=false;int chapterIndex=-1;NativeMediaTimestampLabel* chapter=nullptr;
};
NativeMediaPlaybackControls::NativeMediaPlaybackControls(QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>()){
    setObjectName("mediaPlaybackControls");resize(480,72);setAttribute(Qt::WA_TranslucentBackground);setStyleSheet("background:transparent;");
    auto& s=*impl_;s.opacity=new QGraphicsOpacityEffect(this);s.opacity->setOpacity(1.);setGraphicsEffect(s.opacity);
    s.play=new MediaButton(this,40);s.play->setObjectName("mediaVideoPlayPause");s.volume=new MediaButton(this,32);s.volume->setObjectName("mediaVideoVolume");s.full=new MediaButton(this,32);s.full->setObjectName("mediaVideoFullScreen");
    s.pip=new MediaButton(this,32);s.pip->setObjectName("mediaVideoPip");s.pip->configure(":/controls/media_video_pip","Picture in picture");connect(s.pip,&QAbstractButton::clicked,this,[this]{const auto f=pictureInPictureRequested;if(f)f();});
    s.settings=new MediaButton(this,32);s.settings->setObjectName("mediaVideoSettings");
    connect(s.settings,&QAbstractButton::clicked,this,[this]{const auto f=settingsRequested;if(f)f(impl_->settings->mapToGlobal(QPoint(impl_->settings->width()-2,impl_->settings->height()-1)));});
    s.seek=new MediaSlider(this,false);s.seek->setObjectName("mediaVideoSeek");s.seek->setAccessibleName("Playback position");s.volumeSlider=new MediaSlider(this,true);s.volumeSlider->setObjectName("mediaVideoVolumeSlider");s.volumeSlider->setAccessibleName("Volume");
    QFont font("Open Sans");font.setPixelSize(12);font.setWeight(QFont::DemiBold);
    for(auto** label:{&s.already,&s.left}){*label=new QLabel(this);(*label)->setFont(font);(*label)->setAttribute(Qt::WA_TranslucentBackground);(*label)->setStyleSheet("background:transparent;");(*label)->setAttribute(Qt::WA_TransparentForMouseEvents);}
    s.already->setObjectName("mediaVideoTimeAlready");s.left->setObjectName("mediaVideoTimeLeft");
    connect(s.play,&QAbstractButton::clicked,this,[this]{const auto f=toggleRequested;if(f)f();});connect(s.full,&QAbstractButton::clicked,this,[this]{const auto f=fullScreenRequested;if(f)f();});
    connect(s.volume,&QAbstractButton::clicked,this,[this]{auto& s=*impl_;const auto v=s.state.volume>0?0.:s.lastVolume;const auto f=volumeChanged;if(f)f(v);});
    s.seek->changed=[this](qreal value,bool finished){auto& s=*impl_;const auto p=qRound64(value*s.state.duration);s.seeking=finished?-1:p;setState(s.state);const auto f=seekRequested;if(f)f(p,finished);};
    s.volumeSlider->changed=[this](qreal value,bool){const auto f=volumeChanged;if(f)f(value);};setState({});
}
NativeMediaPlaybackControls::~NativeMediaPlaybackControls()=default;
QString NativeMediaPlaybackControls::durationText(qint64 milliseconds){const auto n=std::max<qint64>(0,milliseconds)/1000;return n>=3600?QString("%1:%2:%3").arg(n/3600).arg(n/60%60,2,10,QChar('0')).arg(n%60,2,10,QChar('0')):QString("%1:%2").arg(n/60).arg(n%60,2,10,QChar('0'));}
void NativeMediaPlaybackControls::setState(State state){auto& s=*impl_;state.duration=std::max<qint64>(0,state.duration);state.position=std::clamp<qint64>(state.position,0,state.duration);state.volume=unit(state.volume);s.state=state;if(state.volume>0)s.lastVolume=state.volume;
    const bool showPause=s.seeking>=0||(!state.paused&&!state.ended);
    s.play->configure(showPause?":/controls/media_video_pause":":/controls/media_video_play",state.retry?"Retry video":showPause?"Pause":state.ended?"Replay":"Play");s.play->setEnabled(state.ready);
    s.volume->configure(state.volume<=0?":/controls/story_volume_off":state.volume<.5?":/controls/story_volume_small":":/controls/story_volume_on",state.volume>0?"Mute":"Unmute");
    s.full->configure(state.fullScreen?":/controls/media_video_fullscreen_out":":/controls/media_video_fullscreen",state.fullScreen?"Exit full screen":"Full screen");
    s.settings->configureSettings(NativeMediaSpeedSlider::normalizedSpeed(state.speed));s.settings->setEnabled(state.ready&&!state.retry);s.pip->setEnabled(state.ready&&!state.retry);
    s.seek->setEnabled(state.ready&&state.duration>0);s.seek->assign(state.duration?double(state.position)/state.duration:0.,state.ready?1.:0.);s.volumeSlider->assign(state.volume);refreshTimes();update();
}
void NativeMediaPlaybackControls::refreshTimes(){auto& s=*impl_;const auto p=s.seeking>=0?s.seeking:s.state.position;s.already->setText(durationText(p));s.left->setText(QString(QChar(8722))+durationText(s.state.duration-p));const auto color=ink("mediaviewPlaybackProgressFg",QColor(255,255,255,199));const auto css=QString("background:transparent;color:rgba(%1,%2,%3,%4);font-family:\"Open Sans\";font-size:12px;font-weight:600;padding:0;margin:0;border:0;").arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());for(auto* label:{s.already,s.left}){if(label->styleSheet()!=css)label->setStyleSheet(css);label->adjustSize();}layoutControls();updateChapterLabel();}
void NativeMediaPlaybackControls::layoutControls(){auto& s=*impl_;if(!s.already)return;s.already->move(14,46);s.left->move(width()-14-s.left->width(),46);s.seek->setGeometry(24+s.already->width(),49,std::max(1,width()-48-s.already->width()-s.left->width()),12);s.play->move((width()-40)/2,2);s.volume->move(6,6);s.volumeSlider->setGeometry(41,16,75,12);s.full->move(width()-112,6);s.settings->move(width()-40,6);s.pip->move(width()-76,6);if(s.chapter)s.chapter->setGeometry(s.seek->x(),63,s.seek->width(),s.chapter->height());}
void NativeMediaPlaybackControls::resizeEvent(QResizeEvent* e){QWidget::resizeEvent(e);layoutControls();}
void NativeMediaPlaybackControls::paintEvent(QPaintEvent*){QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);p.setBrush(ink("mediaviewSaveMsgBg",QColor(44,48,51,229)));p.drawRoundedRect(rect(),9,9);}
void NativeMediaPlaybackControls::mousePressEvent(QMouseEvent* e){e->accept();}
void NativeMediaPlaybackControls::setFadeOpacity(qreal opacity){impl_->opacity->setOpacity(unit(opacity));setAttribute(Qt::WA_TransparentForMouseEvents,opacity<=0.);}
void NativeMediaPlaybackControls::setCaption(const QString& text,qint64 duration){
    auto& s=*impl_;if(s.caption==text&&s.captionDuration==duration)return;s.caption=text;s.captionDuration=duration;s.timestamps=native_media_timestamps(text,duration);s.labels=std::any_of(s.timestamps.begin(),s.timestamps.end(),[](const auto& value){return !value.label.isEmpty();});std::vector<qreal> dividers;
    if(duration>0)for(const auto& value:s.timestamps)if(value.position>0)dividers.push_back(value.progress);s.seek->setDividers(std::move(dividers));
    if(s.labels){if(!s.chapter)s.chapter=new NativeMediaTimestampLabel(this);s.chapter->show();}else if(s.chapter){s.chapter->setText({},1);s.chapter->hide();}s.chapterIndex=-1;updateChapterLabel();layoutControls();
}
bool NativeMediaPlaybackControls::hasTimestamps()const{return impl_->labels;}
std::optional<NativeMediaTimestamp> NativeMediaPlaybackControls::nextTimestamp(qreal progress)const{const auto& s=*impl_;if(s.captionDuration<=0)return {};for(const auto& value:s.timestamps)if(value.progress>progress+.005)return value;return {};}
std::optional<NativeMediaTimestamp> NativeMediaPlaybackControls::prevTimestamp(qreal progress)const{const auto& s=*impl_;if(s.captionDuration<=0)return {};for(auto i=s.timestamps.rbegin();i!=s.timestamps.rend();++i)if(i->progress<progress-.005)return *i;return {};}
void NativeMediaPlaybackControls::updateChapterLabel(){
    auto& s=*impl_;if(!s.labels||!s.chapter)return;const auto position=s.seeking>=0?s.seeking:s.state.position;int index=-1;for(int i=int(s.timestamps.size())-1;i>=0;--i)if(s.timestamps[i].progress<=(s.state.duration>0?qreal(position)/s.state.duration:0.)){index=i;break;}
    if(index!=s.chapterIndex){const int direction=index>s.chapterIndex?1:-1;s.chapterIndex=index;s.chapter->setText(index>=0?s.timestamps[index].label:QString(),direction);}s.chapter->setGeometry(s.seek->x(),63,s.seek->width(),s.chapter->height());
}
void NativeMediaPlaybackControls::setSettingsActive(bool active){impl_->settings->setActive(active);}
void NativeMediaPlaybackControls::cancelInteraction(){auto& s=*impl_;s.seek->cancel();s.volumeSlider->cancel();s.seeking=-1;setState(s.state);}
bool NativeMediaPlaybackControls::interacting()const{const auto& s=*impl_;return s.seek->changing()||s.volumeSlider->changing()||underMouse()||isAncestorOf(QApplication::focusWidget());}
struct NativeMediaSpeedSlider::Impl {
    MediaSlider* slider=nullptr;QTimer debounce;qreal speed=1.;
};
qreal NativeMediaSpeedSlider::normalizedSpeed(qreal speed){return std::clamp(std::isfinite(speed)?speed:1.,.5,2.5);}
qreal NativeMediaSpeedSlider::speedAt(qreal position){auto speed=qRound((unit(position)*2.+.5)*10.)/10.;for(const auto snap:{.8,1.,1.2,1.5,1.7,2.,2.2})if(speed>snap-.05&&speed<snap+.05)return snap;return speed;}
NativeMediaSpeedSlider::NativeMediaSpeedSlider(qreal speed,QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>()){
    setObjectName("mediaSpeedMenuSlider");setMinimumWidth(184);QFont font("Open Sans");font.setPixelSize(12);font.setWeight(QFont::DemiBold);setFont(font);setFixedHeight(QFontMetrics(font).height()+16);setStyleSheet("background:transparent;padding:0;margin:0;border:0;");
    auto& s=*impl_;s.slider=new MediaSlider(this,false);s.slider->setObjectName("mediaSpeedSlider");s.slider->setAccessibleName("Playback speed");s.slider->setSpeedStyle();s.slider->adjust=[](qreal value){return (NativeMediaSpeedSlider::speedAt(value)-.5)/2.;};s.debounce.setSingleShot(true);s.debounce.setInterval(1000);
    connect(&s.debounce,&QTimer::timeout,this,[this]{const auto f=changed;if(f)f(impl_->speed,true);});
    s.slider->changed=[this](qreal value,bool finished){auto& s=*impl_;s.speed=speedAt(value);if(finished)s.debounce.stop();else s.debounce.start();update();const auto f=changed;if(f)f(s.speed,finished);};setSpeed(speed);
}
NativeMediaSpeedSlider::~NativeMediaSpeedSlider()=default;
void NativeMediaSpeedSlider::setSpeed(qreal speed){auto& s=*impl_;if(s.slider->changing())return;s.speed=normalizedSpeed(speed);s.slider->assign((s.speed-.5)/2.);update();}
void NativeMediaSpeedSlider::cancelInteraction(){impl_->debounce.stop();impl_->slider->cancel();}
qreal NativeMediaSpeedSlider::speed()const{return impl_->speed;}
bool NativeMediaSpeedSlider::interacting()const{return impl_->slider->changing();}
void NativeMediaSpeedSlider::resizeEvent(QResizeEvent* e){QWidget::resizeEvent(e);impl_->slider->setGeometry(50,8,std::max(1,width()-62),height()-16);}
void NativeMediaSpeedSlider::paintEvent(QPaintEvent*){QPainter p(this);p.setPen(ink("mediaviewMenuFg",Qt::white));QFont font("Open Sans");font.setPixelSize(12);font.setWeight(QFont::DemiBold);p.setFont(font);const auto text=QString::number(impl_->speed,'f',1)+'x';const QFontMetricsF metrics(font);p.drawText(QPointF((50-metrics.horizontalAdvance(text))/2.,7+metrics.ascent()),text);}
struct NativeMediaSpeedBoost::Impl {
    explicit Impl(QObject* owner):fade(owner){}
    QTimer hold,tick;NativeVariantAnimation fade;QElapsedTimer clock;
    bool active=false,mouse=false;int x=0;qreal saved=1.,speed=2.,opacity=0.,phase=0.;qint64 last=0;
};
NativeMediaSpeedBoost::NativeMediaSpeedBoost(QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>(this)){
    setObjectName("mediaVideoSpeedBoost");setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_NoSystemBackground);setFocusPolicy(Qt::NoFocus);
    setStyleSheet("background:transparent;padding:0;margin:0;border:0;");QFont font("Open Sans");font.setPixelSize(16);font.setWeight(QFont::DemiBold);setFont(font);
    // Reserve the maximum text width so horizontal dragging never moves it.
    setFixedSize(qCeil(QFontMetricsF(font).horizontalAdvance(QStringLiteral("2.5\u00d7")))+24+7+7+8,QFontMetrics(font).height()+12);
    auto& s=*impl_;s.clock.start();s.hold.setSingleShot(true);s.hold.setInterval(200);s.tick.setInterval(16);
    connect(&s.fade,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){impl_->opacity=value.toReal();update();});
    connect(&s.fade,&QVariantAnimation::finished,this,[this]{if(!impl_->active){impl_->tick.stop();hide();}});
    native_animation_bind_timer(&s.tick,this,[this]{return isVisible()&&(impl_->active||impl_->fade.state()==QAbstractAnimation::Running);},NativeAnimationCategory::Interface,[this]{update();});
    connect(&s.tick,&QTimer::timeout,this,[this]{update();});
    connect(&s.hold,&QTimer::timeout,this,[this]{
        const QPointer<NativeMediaSpeedBoost> guard(this);const auto check=current;const bool allowed=!check||check();if(!guard)return;if(!allowed){stop(false);return;}
        auto& s=*impl_;s.active=true;s.speed=2.;s.phase=0.;s.last=s.clock.elapsed();s.fade.stop();s.fade.setDuration(150);s.fade.setStartValue(s.opacity);s.fade.setEndValue(1.);show();raise();s.fade.start();s.tick.start();const auto f=applySpeed;if(f)f(2.);
    });hide();
}
NativeMediaSpeedBoost::~NativeMediaSpeedBoost()=default;
void NativeMediaSpeedBoost::begin(qreal savedSpeed,bool mouse,int x){
    auto& s=*impl_;if(s.hold.isActive()||s.active)return;s.saved=NativeMediaSpeedSlider::normalizedSpeed(savedSpeed);s.mouse=mouse;s.x=x;s.hold.start();
}
void NativeMediaSpeedBoost::movePointer(int x){
    auto& s=*impl_;if(!s.mouse)return;const int delta=x-s.x;s.x=x;if(!s.active)return;
    s.speed=NativeMediaSpeedSlider::normalizedSpeed(s.speed+delta/300.);update();const auto f=applySpeed;if(f)f(s.speed);
}
NativeMediaSpeedBoost::Release NativeMediaSpeedBoost::finish(bool mouse){
    const auto& s=*impl_;if(s.mouse!=mouse||(!s.active&&!s.hold.isActive()))return Release::None;
    const auto result=s.active?Release::Held:Release::Tap;stop(true);return result;
}
void NativeMediaSpeedBoost::stop(bool animate){
    auto& s=*impl_;const bool restore=s.active;const auto saved=s.saved;s.hold.stop();s.active=false;s.mouse=false;s.fade.stop();
    if(animate&&s.opacity>0){s.fade.setDuration(200);s.fade.setStartValue(s.opacity);s.fade.setEndValue(0.);s.fade.start();}else{s.opacity=0;s.tick.stop();hide();}
    const auto f=applySpeed;if(restore&&f)f(saved);
}
void NativeMediaSpeedBoost::cancel(){stop(false);}
bool NativeMediaSpeedBoost::pending()const{return impl_->hold.isActive();}
bool NativeMediaSpeedBoost::active()const{return impl_->active;}
qreal NativeMediaSpeedBoost::speed()const{return impl_->speed;}
void NativeMediaSpeedBoost::paintEvent(QPaintEvent*){
    auto& s=*impl_;const qreal opacity=s.opacity;if(opacity<=0)return;QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.translate(rect().center());const auto scale=.6+.4*opacity;p.scale(scale,scale);p.translate(-rect().center());p.setOpacity(opacity);p.setPen(Qt::NoPen);p.setBrush(ink("mediaviewSaveMsgBg",QColor(0,0,0,180)));p.drawRoundedRect(rect(),9,9);
    p.setFont(font());const auto text=QString::number(s.speed,'f',1)+QChar(0x00d7);const QFontMetricsF metrics(font());const qreal textWidth=metrics.horizontalAdvance(text),x=(width()-textWidth-8-14)/2.,cy=height()/2.;const auto foreground=ink("mediaviewSaveMsgFg",Qt::white);p.setPen(foreground);p.drawText(QPointF(x,6+metrics.ascent()),text);
    const auto now=s.clock.elapsed();if(native_animation_allowed(NativeAnimationCategory::Interface))s.phase+=std::min(.016,(now-s.last)/1000.)*1.5*std::min(s.speed,4.);s.last=now;
    QPainterPathStroker stroker;stroker.setWidth(3.);stroker.setCapStyle(Qt::RoundCap);stroker.setJoinStyle(Qt::RoundJoin);p.setPen(Qt::NoPen);
    for(int i=0;i<2;++i){auto color=foreground;color.setAlphaF(opacity*(.2+.75*(std::sin((s.phase+i*.17)*3.141592653589793)/2.+.5)));p.setBrush(color);const auto ax=x+textWidth+8+i*7;QPainterPath path;path.moveTo(ax+1.5,cy-3);path.lineTo(ax+5.5,cy);path.lineTo(ax+1.5,cy+3);path.closeSubpath();p.drawPath(path.united(stroker.createStroke(path)));}
}
} // namespace telegram_like::client::app_desktop
