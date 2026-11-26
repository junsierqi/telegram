#include "app_desktop/desktop_story_media_controls.h"
#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_widgets.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QEnterEvent>
#include <QFont>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace telegram_like::client::app_desktop {
namespace {
qreal boundedVolume(qreal value){return std::clamp(std::isfinite(value)?value:1.,0.,1.);}
QColor mediaInk(){return native_theme_color("mediaviewPlaybackIconFgOver",Qt::white);}

class StoryMediaButton final : public QAbstractButton {
public:
    explicit StoryMediaButton(QWidget* parent):QAbstractButton(parent),hover_(this){
        setFixedSize(40,40);setFocusPolicy(Qt::NoFocus);setMouseTracking(true);setCursor(Qt::PointingHandCursor);
        hover_.setDuration(150);hover_.setObjectName("storyMediaButtonHover");
        connect(&hover_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){over_=value.toReal();update();});
    }
    void configure(QString key,qreal opacity=.65,bool hover=true){key_=std::move(key);opacity_=opacity;hoverEnabled_=hover;update();}
    void leaveControl(){QEvent leave(QEvent::Leave);QCoreApplication::sendEvent(this,&leave);}
protected:
    void enterEvent(QEnterEvent* event)override{animate(true);QAbstractButton::enterEvent(event);}
    void leaveEvent(QEvent* event)override{animate(false);QAbstractButton::leaveEvent(event);}
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setOpacity(opacity_+(hoverEnabled_?(1.-opacity_)*over_:0.));
        const int scale=std::clamp(int(std::ceil(devicePixelRatioF())),1,3);
        auto image=desktop_assets::native_mask_image(key_,scale,mediaInk());image.setDevicePixelRatio(scale);painter.drawImage(QPoint(8,8),image);
    }
private:
    void animate(bool over){if(target_==over)return;target_=over;hover_.stop();hover_.setStartValue(over?0.:1.);hover_.setEndValue(over?1.:0.);hover_.start();}
    QString key_;NativeVariantAnimation hover_;qreal over_=0.,opacity_=.65;bool target_=false,hoverEnabled_=true;
};

class StoryVolumeSlider final : public QSlider {
public:
    explicit StoryVolumeSlider(QWidget* parent):QSlider(Qt::Vertical,parent),wheelFinished_(this){
        setObjectName("storyVideoVolumeSlider");setRange(0,100);setSingleStep(1);setPageStep(10);setFixedSize(12,75);setCursor(Qt::PointingHandCursor);setFocusPolicy(Qt::StrongFocus);setAccessibleName("Volume");
        wheelFinished_.setSingleShot(true);wheelFinished_.setInterval(1000);
        connect(&wheelFinished_,&QTimer::timeout,this,[this]{const auto callback=finished;const auto value=value_;if(callback)callback(value);});
        connect(this,&QSlider::valueChanged,this,[this](int value){setVolume(value/100.);emitChanged(true);});
    }
    void setVolume(qreal value){value_=boundedVolume(value);const QSignalBlocker blocker(this);QSlider::setValue(qRound(value_*100));setAccessibleDescription(QString::number(qRound(value_*100))+"%");update();}
    std::function<void(qreal)> changed,finished;
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);
        const int mid=qRound(6+(1.-value_)*63),x=(width()-3)/2;
        p.save();p.setClipRect(0,0,width(),mid);p.setBrush(native_theme_color("mediaviewPlaybackActive",QColor(255,255,255,120)));p.drawRoundedRect(QRect(x,0,3,std::min(mid+1,75)),1,1);p.restore();
        p.save();p.setClipRect(0,mid,width(),75-mid);p.setBrush(native_theme_color("mediaviewPlaybackActiveOver",Qt::white));p.drawRoundedRect(QRect(x,std::max(0,mid-1),3,75-std::max(0,mid-1)),1,1);p.restore();
        p.setBrush(native_theme_color("mediaviewPlaybackActiveOver",Qt::white));p.drawEllipse(QRect(0,mid-6,12,12));
    }
    void mousePressEvent(QMouseEvent* event)override{if(event->button()!=Qt::LeftButton){event->ignore();return;}down_=true;wheelFinished_.stop();setFrom(event->position().y());event->accept();}
    void mouseMoveEvent(QMouseEvent* event)override{if(down_){setFrom(event->position().y());event->accept();}else QSlider::mouseMoveEvent(event);}
    void mouseReleaseEvent(QMouseEvent* event)override{if(down_&&event->button()==Qt::LeftButton){down_=false;const auto callback=finished;const auto value=value_;if(callback)callback(value);event->accept();}else QSlider::mouseReleaseEvent(event);}
    void wheelEvent(QWheelEvent* event)override{
        if(down_){event->ignore();return;}
#ifdef Q_OS_MACOS
        const int x=event->angleDelta().x(),y=-event->angleDelta().y();
#else
        const int x=-event->angleDelta().x(),y=event->angleDelta().y();
#endif
        const int delta=std::abs(x)>std::abs(y)?x:y;
        setVolume(value_+delta/1200.);if(!emitChanged(false))return;wheelFinished_.start();event->accept();
    }
    void keyPressEvent(QKeyEvent* event)override{
        qreal next=value_;switch(event->key()){
        case Qt::Key_Up:case Qt::Key_Right:next+=.01;break;
        case Qt::Key_Down:case Qt::Key_Left:next-=.01;break;
        case Qt::Key_PageUp:next+=.1;break;case Qt::Key_PageDown:next-=.1;break;
        case Qt::Key_Home:next=0.;break;case Qt::Key_End:next=1.;break;
        default:event->ignore();return;}
        next=boundedVolume(next);if(next!=value_){setVolume(next);emitChanged(true);}event->accept();
    }
private:
    bool emitChanged(bool finish){
        const QPointer<StoryVolumeSlider> guard(this);const auto callback=changed;const auto value=value_;if(callback)callback(value);if(!guard)return false;
        const auto done=finished;if(finish&&done)done(value_);return bool(guard);
    }
    void setFrom(qreal y){setVolume(1.-(y-6)/63.);emitChanged(false);}
    qreal value_=1.;bool down_=false;QTimer wheelFinished_;
};

class StoryVolumeBody final : public QWidget {
public:explicit StoryVolumeBody(QWidget* parent):QWidget(parent){setAutoFillBackground(false);setAttribute(Qt::WA_TranslucentBackground);setStyleSheet("background:transparent;");}
protected:void paintEvent(QPaintEvent*)override{QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);p.setBrush(native_theme_color("mediaviewSaveMsgBg",QColor(0,0,0,192)));p.drawRoundedRect(rect(),20,20);}
};

// Ui::FadeWrap hides the real controls while drawing its animation cache.
class StoryVolumePopup final : public QWidget {
public:
    explicit StoryVolumePopup(QWidget* parent):QWidget(parent),fade_(this){
        setAutoFillBackground(false);setAttribute(Qt::WA_TranslucentBackground);setStyleSheet("background:transparent;");setObjectName("storyVideoVolumePopup");setFixedSize(40,135);body=new StoryVolumeBody(this);body->setGeometry(rect());body->show();hide();
        fade_.setObjectName("storyVolumeFade");fade_.setDuration(200);
        connect(&fade_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){opacity_=value.toReal();update();});
        connect(&fade_,&QVariantAnimation::finished,this,[this]{cache_={};body->show();setVisible(shown_);update();});
    }
    void toggle(bool shown,bool animated=true){
        if(animated&&shown_==shown&&(!shown||isVisible()))return;shown_=shown;fade_.stop();
        if(!animated){opacity_=shown?1.:0.;cache_={};body->show();setVisible(shown);return;}
        if(cache_.isNull()){body->show();cache_=body->grab();}
        body->hide();if(shown)show();fade_.setStartValue(opacity_);fade_.setEndValue(shown?1.:0.);fade_.start();update();
    }
    StoryVolumeBody* body=nullptr;
protected:void paintEvent(QPaintEvent*)override{if(!cache_.isNull()){QPainter p(this);p.setOpacity(opacity_);p.drawPixmap(0,0,cache_);}}
private:NativeVariantAnimation fade_;QPixmap cache_;qreal opacity_=0.;bool shown_=false;
};

class StorySilentTooltip final : public QWidget {
public:
    explicit StorySilentTooltip(QWidget* parent):QWidget(parent),fade_(this){
        setAutoFillBackground(false);setAttribute(Qt::WA_TranslucentBackground);setStyleSheet("background:transparent;");setObjectName("storyVideoSilentTooltip");setAttribute(Qt::WA_TransparentForMouseEvents);setAccessibleName("This video has no sound.");
        font_.setFamily("Open Sans");font_.setPixelSize(11);const QFontMetricsF metrics(font_);textHeight_=qRound(metrics.height());
        setFixedSize(std::max(56,int(std::ceil(metrics.horizontalAdvance(text_)))+20),textHeight_+12);hide();
        fade_.setObjectName("storySilentTooltipFade");fade_.setDuration(200);fade_.setEasingCurve(QEasingCurve::OutCirc);
        connect(&fade_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){opacity_=value.toReal();locate();update();});
        connect(&fade_,&QVariantAnimation::finished,this,[this]{setVisible(shown_);});
    }
    void pointAt(QRect area,QRect content){area_=area;content_=content;locate();}
    void toggle(bool shown,bool animated=true){
        if(animated&&shown_==shown&&(!shown||isVisible()))return;shown_=shown;fade_.stop();
        if(!animated){opacity_=shown?1.:0.;locate();setVisible(shown);return;}
        opacity_=shown?0.:1.;locate();if(shown)show();fade_.setStartValue(opacity_);fade_.setEndValue(shown?1.:0.);fade_.start();
    }
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setOpacity(opacity_);p.setPen(Qt::NoPen);p.setBrush(native_theme_color("importantTooltipBg",native_theme_color("toastBg",QColor(69,69,69,229))));
        p.drawRoundedRect(QRect(0,4,width(),height()-4),4,4);const int middle=area_.x()+area_.width()/2-x();QPainterPath arrow;arrow.moveTo(middle-4,4);arrow.lineTo(middle+4,4);arrow.lineTo(middle,0);arrow.closeSubpath();p.drawPath(arrow);
        p.setFont(font_);p.setPen(native_theme_color("importantTooltipFg",native_theme_color("toastFg",Qt::white)));p.drawText(QPointF(10,7+QFontMetricsF(font_).ascent()),text_);
    }
private:
    void locate(){auto inner=content_.marginsRemoved(QMargins(10,3,10,5));int x=area_.left()-width()/2;if(width()>inner.width())x=inner.x()+(inner.width()-width())/2;else if(x<inner.x())x=inner.x();move(x,area_.bottom()+qRound((1.-opacity_)*12));}
    QString text_="This video has no sound.";QFont font_;QRect area_,content_;NativeVariantAnimation fade_;int textHeight_=0;qreal opacity_=0.;bool shown_=false;
};
} // namespace

struct NativeStoryMediaControls::Impl {
    Impl(NativeStoryMediaControls* owner,QWidget* viewer):q(owner),viewer(viewer),hideTimer(owner),saveTimer(owner){
        bool ok=false;const auto saved=QSettings().value("media/video_volume",1.).toDouble(&ok);volume=boundedVolume(ok?saved:1.);
        play=new StoryMediaButton(viewer);play->setObjectName("storyVideoPlayPause");
        volumeButton=new StoryMediaButton(viewer);volumeButton->setObjectName("storyVideoVolume");volumeButton->setAccessibleName("Volume");
        popup=new StoryVolumePopup(viewer);popupButton=new StoryMediaButton(popup->body);popupButton->setObjectName("storyVideoVolumePopupToggle");popupButton->setAccessibleName("Mute");
        slider=new StoryVolumeSlider(popup->body);slider->move(14,40);slider->setVolume(volume);slider->show();popupButton->move(0,0);popupButton->show();
        tooltip=new StorySilentTooltip(viewer);play->hide();volumeButton->hide();

        hideTimer.setSingleShot(true);saveTimer.setSingleShot(true);saveTimer.setInterval(1000);
        QObject::connect(&hideTimer,&QTimer::timeout,q,[this]{popup->toggle(false);});
        QObject::connect(&saveTimer,&QTimer::timeout,q,[this]{save();});
        QObject::connect(play,&QAbstractButton::clicked,q,[this]{const auto callback=q->toggleRequested;if(callback)callback();});
        QObject::connect(popupButton,&QAbstractButton::clicked,q,[this]{const QPointer<NativeStoryMediaControls> guard(q);const auto value=volume>0.?0.:lastPositive;setVolume(value);if(guard)finishVolume(value);});
        slider->changed=[this](qreal value){setVolume(value);};slider->finished=[this](qreal value){finishVolume(value);};
        updateIcons();
    }
    ~Impl(){dying=true;hideTimer.stop();saveTimer.stop();save();delete play;delete volumeButton;delete popup;delete tooltip;}
    void save(){if(dirty){QSettings().setValue("media/video_volume",volume);dirty=false;}}
    void setVolume(qreal value){value=boundedVolume(value);if(volume==value)return;volume=value;slider->setVolume(value);dirty=true;saveTimer.start();updateIcons();const auto callback=q->volumeChanged;if(callback)callback(value);}
    void finishVolume(qreal value){if(value>0.)lastPositive=value;saveTimer.start();}
    void updateIcons(){
        const auto key=state.silent||volume<=0.?QStringLiteral("story_volume_off"):volume<.5?QStringLiteral("story_volume_small"):QStringLiteral("story_volume_on");
        play->configure(state.paused?QStringLiteral("video_editor_play"):QStringLiteral("story_video_pause"));play->setAccessibleName(state.retry?"Retry video":state.paused?"Play":"Pause");
        volumeButton->configure(key,state.silent?.45:.65,false);popupButton->configure(key);popupButton->setAccessibleName(volume>0.?"Mute":"Unmute");
        volumeButton->setCursor(state.silent?Qt::ArrowCursor:Qt::PointingHandCursor);volumeButton->setAccessibleDescription(state.silent?QStringLiteral("This video has no sound."):QString());
    }
    void setTooltip(bool shown){if(tooltipShown==shown)return;tooltipShown=shown;tooltip->toggle(shown);if(shown)tooltip->raise();const auto callback=q->tooltipShownChanged;if(callback)callback(shown);}
    void hidePopups(){hideTimer.stop();popup->toggle(false,false);overPopup=false;overButton=false;tooltip->toggle(false,false);if(tooltipShown){tooltipShown=false;const auto callback=q->tooltipShownChanged;if(callback)callback(false);}}
    NativeStoryMediaControls* q;QWidget* viewer;State state;QRect header,content;
    StoryMediaButton *play=nullptr,*volumeButton=nullptr,*popupButton=nullptr;StoryVolumePopup* popup=nullptr;StoryVolumeSlider* slider=nullptr;StorySilentTooltip* tooltip=nullptr;
    QTimer hideTimer,saveTimer;qreal volume=1.,lastPositive=1.;bool dirty=false,dying=false,overPopup=false,overButton=false,tooltipShown=false;
};

NativeStoryMediaControls::NativeStoryMediaControls(QWidget* viewer):QObject(viewer),impl_(std::make_unique<Impl>(this,viewer)){
    // Filter callbacks can run immediately. Publish the complete state first.
    impl_->volumeButton->installEventFilter(this);impl_->popup->installEventFilter(this);
}
NativeStoryMediaControls::~NativeStoryMediaControls()=default;
qreal NativeStoryMediaControls::volume()const{return impl_->volume;}
void NativeStoryMediaControls::setState(State state){
    const auto old=impl_->state;const QPointer<NativeStoryMediaControls> guard(this);
    if(old!=state){
        impl_->state=state;
        if(!state.video||state.silent!=old.silent){impl_->hidePopups();if(!guard)return;}
        impl_->play->setVisible(state.video);impl_->volumeButton->setVisible(state.video);impl_->play->setAttribute(Qt::WA_TransparentForMouseEvents,state.inactive);
        if(state.inactive&&!old.inactive)impl_->play->leaveControl();impl_->updateIcons();
    }
    if(state.video){impl_->play->raise();impl_->volumeButton->raise();if(impl_->popup->isVisible())impl_->popup->raise();if(impl_->tooltip->isVisible())impl_->tooltip->raise();}
}
void NativeStoryMediaControls::place(QRect header,QRect content){
    impl_->header=header;impl_->content=content;impl_->play->move(header.right()+1-94,header.y());impl_->volumeButton->move(header.right()+1-50,header.y());
    impl_->popup->move(impl_->volumeButton->pos());impl_->tooltip->pointAt(impl_->volumeButton->geometry(),content);
}
void NativeStoryMediaControls::hidePopups(){impl_->hidePopups();}
bool NativeStoryMediaControls::eventFilter(QObject* object,QEvent* event){
    if(!impl_||impl_->dying||!impl_->state.video)return QObject::eventFilter(object,event);
    const QPointer<NativeStoryMediaControls> guard(this);
    const bool enter=event->type()==QEvent::Enter,leave=event->type()==QEvent::Leave;
    if(object==impl_->volumeButton&&(enter||leave)){
        impl_->overButton=enter;
        if(impl_->state.silent)impl_->setTooltip(enter);
        else if(enter){impl_->hideTimer.stop();impl_->popup->toggle(true);impl_->popup->raise();}
        else if(!impl_->overPopup)impl_->hideTimer.start(20);
    }else if(object==impl_->popup&&(enter||leave)){
        impl_->overPopup=enter;if(enter){impl_->hideTimer.stop();impl_->popup->toggle(true);}else if(!impl_->overButton&&impl_->popup->isVisible())impl_->hideTimer.start(200);
    }
    return guard?QObject::eventFilter(object,event):true;
}

} // namespace telegram_like::client::app_desktop
