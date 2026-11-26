// Geometry, shadow layout and controls adapted from pinned Telegram Desktop
// media_view_pip.cpp and lib_ui ShadowPaint; GPL-3.0-or-later.
#include "app_desktop/desktop_media_pip.h"
#include "app_desktop/desktop_media_playback.h"
#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/desktop_story_loading.h"

#include <QApplication>
#include <QCloseEvent>
#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QSettings>
#include <QTimer>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>

namespace telegram_like::client::app_desktop {
namespace {
QColor ink(const char* key,QColor fallback){return native_theme_color(key,fallback);}
qreal unit(qreal value){return std::clamp(std::isfinite(value)?value:0.,0.,1.);}
Qt::Edges resizeEdgesAt(QPoint point,QSize size,QMargins padding,Qt::Edges ignored){
    const auto edge=[&](Qt::Edge side,int margin){return ignored&side?0:margin?margin:10;};Qt::Edges result;
    if(point.x()<edge(Qt::LeftEdge,padding.left()))result|=Qt::LeftEdge;else if(point.x()>=size.width()-edge(Qt::RightEdge,padding.right()))result|=Qt::RightEdge;
    if(point.y()<edge(Qt::TopEdge,padding.top()))result|=Qt::TopEdge;else if(point.y()>=size.height()-edge(Qt::BottomEdge,padding.bottom()))result|=Qt::BottomEdge;return result;
}
Qt::CursorShape resizeCursor(Qt::Edges edges){
    if((edges&Qt::LeftEdge&&edges&Qt::TopEdge)||(edges&Qt::RightEdge&&edges&Qt::BottomEdge))return Qt::SizeFDiagCursor;
    if((edges&Qt::RightEdge&&edges&Qt::TopEdge)||(edges&Qt::LeftEdge&&edges&Qt::BottomEdge))return Qt::SizeBDiagCursor;
    if(edges&(Qt::LeftEdge|Qt::RightEdge))return Qt::SizeHorCursor;if(edges&(Qt::TopEdge|Qt::BottomEdge))return Qt::SizeVerCursor;return Qt::PointingHandCursor;
}
QColor blend(QColor a,QColor b,qreal value){return QColor::fromRgbF(a.redF()+(b.redF()-a.redF())*value,a.greenF()+(b.greenF()-a.greenF())*value,a.blueF()+(b.blueF()-a.blueF())*value,a.alphaF()+(b.alphaF()-a.alphaF())*value);}
QImage pipMask(const QString& name,int scale,QColor color){auto image=desktop_assets::native_grayscale_mask(QImage(":/controls/"+name+(scale==1?QString():QString("@%1x").arg(scale))+".png"),color);image.setDevicePixelRatio(scale);return image;}
QPainterPath rounded(QRectF rect,Qt::Edges attached){
    const qreal radius=6;const auto l=rect.left(),t=rect.top(),r=rect.right(),b=rect.bottom();
    const bool tl=!(attached&(Qt::TopEdge|Qt::LeftEdge)),tr=!(attached&(Qt::TopEdge|Qt::RightEdge));
    const bool br=!(attached&(Qt::BottomEdge|Qt::RightEdge)),bl=!(attached&(Qt::BottomEdge|Qt::LeftEdge));
    QPainterPath path;path.moveTo(l+(tl?radius:0),t);path.lineTo(r-(tr?radius:0),t);if(tr)path.arcTo(QRectF(r-12,t,12,12),90,-90);
    path.lineTo(r,b-(br?radius:0));if(br)path.arcTo(QRectF(r-12,b-12,12,12),0,-90);path.lineTo(l+(bl?radius:0),b);if(bl)path.arcTo(QRectF(l,b-12,12,12),270,-90);
    path.lineTo(l,t+(tl?radius:0));if(tl)path.arcTo(QRectF(l,t,12,12),180,-90);path.closeSubpath();return path;
}
// Original24px corner/edge masks overlap the content; content paints last.
void shadow(QPainter& p,QRect box,int scale){
    const auto color=ink("windowShadowFg",Qt::black);const auto left=pipMask("media_pip_shadow_left",scale,color),top=pipMask("media_pip_shadow_top",scale,color),corner=pipMask("media_pip_shadow_top_left",scale,color);
    // RendererSW uses Shadow::paint's AllSides default, even when attached.
    // The window padding and subsequent opaque content perform the clipping.
    constexpr bool l=true,t=true,r=true,b=true;
    const int x=box.x(),y=box.y(),w=box.width(),h=box.height();
    if(l&&t)p.drawImage(QRect(x-9,y-8,24,24),corner);
    if(r&&t)p.drawImage(QRect(x+w+9-24,y-8,24,24),corner.flipped(Qt::Horizontal));
    if(l&&b)p.drawImage(QRect(x-9,y+h+10-24,24,24),corner.flipped(Qt::Vertical));
    if(r&&b)p.drawImage(QRect(x+w+9-24,y+h+10-24,24,24),corner.flipped(Qt::Horizontal|Qt::Vertical));
    const int fromY=y+(t?16:0),toY=y+h-(b?14:0),fromX=x+(l?15:0),toX=x+w-(r?15:0);
    if(l&&toY>fromY)p.drawImage(QRect(x-9,fromY,24,toY-fromY),left);
    if(r&&toY>fromY)p.drawImage(QRect(x+w+9-24,fromY,24,toY-fromY),left.flipped(Qt::Horizontal));
    if(t&&toX>fromX)p.drawImage(QRect(fromX,y-8,toX-fromX,24),top);
    if(b&&toX>fromX)p.drawImage(QRect(fromX,y+h+10-24,toX-fromX,24),top.flipped(Qt::Vertical));
}
}

struct NativeMediaPip::Impl {
    explicit Impl(QObject* owner):fade(owner),position(owner){fade.setObjectName("nativePipControlsFade");fade.setDuration(200);position.setObjectName("nativePipPosition");position.setDuration(150);position.setEasingCurve(QEasingCurve::OutCirc);}
    State state;QPointer<QWidget> screenOwner;QSize ratio{16,9};QRect available;QMargins padding{9,8,9,10};Qt::Edges attached,snapped;
    NativeVariantAnimation fade;std::array<std::unique_ptr<NativeVariantAnimation>,7> active;std::array<qreal,7> levels{};
    QElapsedTimer clock;QTimer waitingTimer;NativeStoryVideoWaitingAnimation waiting;qint64 waitingClockOffset=0;
    qreal shown=0.,lastVolume=1.;Hit over=Hit::None,pressed=Hit::None;
    QPoint pressGlobal;QRect pressGeometry;Qt::Edges resizeEdges;
    NativeVariantAnimation position;QPoint positionFrom,positionTo;QSize positionSize;QRect positionScreen;
    bool pointerPressed=false,dragging=false,closing=false,retired=false,lastBodyClick=false;
    qint64 seekPreview=-1;
};

NativeMediaPip::NativeMediaPip(QWidget* screenOwner):QWidget(nullptr,Qt::Tool|Qt::WindowStaysOnTopHint|Qt::FramelessWindowHint|Qt::NoDropShadowWindowHint|Qt::WindowDoesNotAcceptFocus),impl_(std::make_unique<Impl>(this)){
    setObjectName("nativeMediaPip");setAccessibleName("Picture in picture");setAttribute(Qt::WA_ShowWithoutActivating);setAttribute(Qt::WA_NoSystemBackground);setAttribute(Qt::WA_TranslucentBackground);setAttribute(Qt::WA_DeleteOnClose);setFocusPolicy(Qt::NoFocus);setMouseTracking(true);setStyleSheet("background:transparent;");setCursor(Qt::PointingHandCursor);
    auto& s=*impl_;s.screenOwner=screenOwner;connect(&s.fade,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){impl_->shown=value.toReal();update();});
    connect(&s.position,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){auto& s=*impl_;if(s.retired)return;const auto point=(QPointF(s.positionFrom)+QPointF(s.positionTo-s.positionFrom)*value.toReal()).toPoint();setContentGeometry(QRect(point,s.positionSize),s.positionScreen);});
    connect(&s.position,&QVariantAnimation::finished,this,[this]{if(!impl_->retired&&!impl_->pointerPressed)savePosition();});
    for(int i=0;i<int(s.active.size());++i){s.active[i]=std::make_unique<NativeVariantAnimation>(this);s.active[i]->setDuration(200);connect(s.active[i].get(),&QVariantAnimation::valueChanged,this,[this,i](const QVariant& value){impl_->levels[i]=value.toReal();update();});}
    s.clock.start();s.waitingTimer.setInterval(16);native_animation_bind_timer(&s.waitingTimer,this,[this]{return isVisible()&&!impl_->retired&&impl_->waiting.needsTicks(native_animation_allowed(NativeAnimationCategory::Interface));},NativeAnimationCategory::Interface,[this]{update();});
    connect(&s.waitingTimer,&QTimer::timeout,this,[this]{auto& s=*impl_;static_cast<void>(s.waiting.state(s.clock.elapsed()+s.waitingClockOffset,native_animation_allowed(NativeAnimationCategory::Interface)));update();if(!s.waiting.needsTicks(native_animation_allowed(NativeAnimationCategory::Interface)))s.waitingTimer.stop();});
    hide();
}
NativeMediaPip::~NativeMediaPip()=default;
QRect NativeMediaPip::contentRect()const{return rect().marginsRemoved(impl_->padding);}
QRect NativeMediaPip::contentGeometry()const{return geometry().marginsRemoved(impl_->padding);}
QRect NativeMediaPip::availableAt(QPoint point)const{auto* screen=QGuiApplication::screenAt(point);if(!screen&&impl_->screenOwner)screen=impl_->screenOwner->screen();if(!screen)screen=QGuiApplication::primaryScreen();return screen?screen->availableGeometry():QRect(0,0,800,600);}
QRect NativeMediaPip::normalizedGeometry(QRect requested,QSize ratio,QRect available){
    if(ratio.isEmpty())ratio={1,1};if(available.width()<=60||available.height()<=60)return {};
    const int longSide=std::max(1,std::max(requested.width(),requested.height()));
    auto size=ratio.scaled(longSide,longSide,Qt::KeepAspectRatio);const auto minimum=ratio.scaled(120,120,Qt::KeepAspectRatioByExpanding),maximum=ratio.scaled(available.size()-QSize(60,60),Qt::KeepAspectRatio);
    if(size.width()<minimum.width())size=minimum;if(size.width()>maximum.width()||size.height()>maximum.height())size=maximum;
    return QRect(QPoint(std::clamp(requested.x(),available.left(),available.x()+available.width()-size.width()),std::clamp(requested.y(),available.top(),available.y()+available.height()-size.height())),size);
}
QRect NativeMediaPip::snappedGeometry(QRect geometry,QRect available){
    int dx=0,dy=0;const int l=available.x()+20,t=available.y()+20,r=available.x()+available.width()-20,b=available.y()+available.height()-20;
    const int x=geometry.x(),y=geometry.y(),right=x+geometry.width(),bottom=y+geometry.height();
    if(right>=r-16&&right<r+16)dx+=r-right;if(x+dx>=l-16&&x+dx<l+16)dx+=l-x-dx;
    if(bottom>=b-16&&bottom<b+16)dy+=b-bottom;if(y+dy>=t-16&&y+dy<t+16)dy+=t-y-dy;
    geometry.translate(dx,dy);geometry.moveLeft(std::clamp(geometry.x(),available.left(),available.x()+available.width()-geometry.width()));geometry.moveTop(std::clamp(geometry.y(),available.top(),available.y()+available.height()-geometry.height()));return geometry;
}
void NativeMediaPip::setContentGeometry(QRect geometry,QRect available){
    auto& s=*impl_;const auto inner=normalizedGeometry(geometry,s.ratio,available);if(inner.isEmpty())return;s.available=available;s.attached={};s.snapped={};
    if(!s.dragging||s.resizeEdges){
        if(inner.left()==available.left())s.attached|=Qt::LeftEdge;else if(inner.x()+inner.width()==available.x()+available.width())s.attached|=Qt::RightEdge;else if(inner.left()==available.left()+20)s.snapped|=Qt::LeftEdge;else if(inner.x()+inner.width()==available.x()+available.width()-20)s.snapped|=Qt::RightEdge;
        if(inner.top()==available.top())s.attached|=Qt::TopEdge;else if(inner.y()+inner.height()==available.y()+available.height())s.attached|=Qt::BottomEdge;else if(inner.top()==available.top()+20)s.snapped|=Qt::TopEdge;else if(inner.y()+inner.height()==available.y()+available.height()-20)s.snapped|=Qt::BottomEdge;
    }
    s.padding=QMargins(s.attached&Qt::LeftEdge?0:9,s.attached&Qt::TopEdge?0:8,s.attached&Qt::RightEdge?0:9,s.attached&Qt::BottomEdge?0:10);const QPointer<NativeMediaPip> guard(this);setGeometry(inner.marginsAdded(s.padding));if(guard)update();
}
void NativeMediaPip::setState(State state){
    auto& s=*impl_;state.duration=std::max<qint64>(0,state.duration);state.position=std::clamp<qint64>(state.position,0,state.duration);state.volume=unit(state.volume);if(state.volume>0)s.lastVolume=state.volume;
    const auto oldRatio=s.ratio;if(!state.frame.isNull())s.ratio=state.frame.size();s.state=std::move(state);
    const bool animate=native_animation_allowed(NativeAnimationCategory::Interface);s.waiting.setWaiting(s.state.waiting,s.clock.elapsed()+s.waitingClockOffset,animate);if(s.waiting.needsTicks(animate)&&animate)s.waitingTimer.start();
    const QPointer<NativeMediaPip> guard(this);if(isVisible()&&oldRatio.width()*s.ratio.height()!=s.ratio.width()*oldRatio.height())setContentGeometry(contentGeometry(),s.available);if(!guard)return;
    setAccessibleDescription((s.state.paused?QString("Paused "):QString("Playing "))+NativeMediaPlaybackControls::durationText(s.state.position));update();
}
void NativeMediaPip::inheritWaiting(const NativeStoryVideoWaitingAnimation& animation,qint64 now){impl_->waiting=animation;impl_->waitingClockOffset=now;impl_->clock.restart();}
void NativeMediaPip::present(){
    auto& s=*impl_;const auto available=availableAt(s.screenOwner?s.screenOwner->frameGeometry().center():QPoint());QSettings settings;
    const auto saved=settings.value("media/pip/content_geometry").toRect(),screen=settings.value("media/pip/screen_geometry").toRect();
    setContentGeometry(!saved.isEmpty()&&screen==available?saved:QRect(available.topLeft()+QPoint(20,20),QSize(320,320)),available);show();
}
void NativeMediaPip::savePosition(){if(impl_->retired||contentGeometry().isEmpty())return;QSettings settings;settings.setValue("media/pip/content_geometry",contentGeometry());settings.setValue("media/pip/screen_geometry",impl_->available);}
void NativeMediaPip::cancelInteraction(){auto& s=*impl_;s.position.stop();s.pressed=Hit::None;s.pointerPressed=false;s.dragging=false;s.resizeEdges={};s.seekPreview=-1;setCursor(Qt::PointingHandCursor);update();}
void NativeMediaPip::retire(){auto& s=*impl_;savePosition();s.retired=true;s.waitingTimer.stop();s.waiting.reset();toggleRequested={};restoreRequested={};closeRequested={};seekRequested={};volumeChanged={};cancelInteraction();if(!s.closing)close();}
NativeMediaPip::Areas NativeMediaPip::areas()const{
    const auto r=contentRect();Areas a;a.close={r.right()+1-36,r.y(),36,36};a.enlarge={r.right()+1-72,r.y(),36,36};a.volume={r.x(),r.y(),36,36};
    const int volumeWidth=(75+12+36+36+36<r.width())?75:0;a.volumeSlider={r.x()+36,r.y()+12,volumeWidth,12};a.play={r.center().x()-14,r.center().y()-14,30,30};a.seek={r.x(),r.bottom()+1-12,r.width(),12};return a;
}
NativeMediaPip::Hit NativeMediaPip::hit(QPoint point)const{const auto a=areas();if(!contentRect().contains(point))return Hit::None;if(a.close.contains(point))return Hit::Close;if(a.enlarge.contains(point))return Hit::Enlarge;if(a.seek.contains(point))return Hit::Seek;if(a.volume.contains(point))return Hit::Volume;if(a.volumeSlider.contains(point))return Hit::VolumeSlider;return Hit::Body;}
void NativeMediaPip::hover(Hit value){
    auto& s=*impl_;if(s.over==value)return;s.over=value;s.fade.stop();s.fade.setStartValue(s.shown);s.fade.setEndValue(value==Hit::None?0.:1.);s.fade.start();
    auto active=s.pressed!=Hit::None?s.pressed:value;if(active==Hit::VolumeSlider)active=Hit::Volume;for(int i=0;i<int(s.active.size());++i){auto& motion=*s.active[i];motion.stop();motion.setStartValue(s.levels[i]);motion.setEndValue(i==int(active)?1.:0.);motion.start();}update();
}
void NativeMediaPip::paintEvent(QPaintEvent*){
    auto& s=*impl_;QPainter p(this);const int scale=std::clamp(qCeil(devicePixelRatioF()),1,3);const auto inner=contentRect();shadow(p,inner,scale);p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::SmoothPixmapTransform);p.setClipPath(rounded(inner,s.attached));p.fillRect(inner,Qt::black);if(!s.state.frame.isNull())p.drawImage(inner,s.state.frame);
    const qreal shown=s.shown;if(shown>0){auto fade=ink("radialBg",QColor(0,0,0,140));fade.setAlphaF(fade.alphaF()*shown);p.fillRect(inner,fade);}
    const bool animate=native_animation_allowed(NativeAnimationCategory::Interface);native_paint_story_video_waiting(p,QRect(inner.center()-QPoint(24,24),QSize(50,50)),width(),s.waiting.state(s.clock.elapsed()+s.waitingClockOffset,animate),false,animate,ink("radialBg",QColor(0,0,0,140)),ink("radialFg",Qt::white));
    if(shown<=0)return;const auto a=areas();
    const auto icon=[&](QRect area,const QString& name,Hit hit,int size){const auto normal=ink("mediaviewPipControlsFg",QColor(255,255,255,179)),over=ink("mediaviewPipControlsFgOver",Qt::white);p.setOpacity(shown);p.drawImage(QRect(QPoint(area.x()+(area.width()-size)/2,area.y()+(area.height()-size)/2),QSize(size,size)),pipMask(name,scale,blend(normal,over,s.levels[int(hit)])));};
    icon(a.play,s.state.paused||s.state.ended?"media_pip_play":"media_pip_pause",Hit::Body,30);icon(a.close,"media_pip_close",Hit::Close,24);icon(a.enlarge,"media_pip_enlarge",Hit::Enlarge,24);icon(a.volume,s.state.volume<=0?"story_volume_off":s.state.volume<.5?"story_volume_small":"story_volume_on",Hit::Volume,24);
    const auto bar=[&](QRect rect,qreal value,qreal active){const qreal height=2+2*active;QRectF line(rect.x(),rect.bottom()+1-height,rect.width(),height);p.setPen(Qt::NoPen);p.setBrush(ink("mediaviewPipPlaybackInactive",QColor(255,255,255,77)));p.drawRoundedRect(line,2,2);p.setBrush(blend(ink("mediaviewPipControlsFg",QColor(255,255,255,179)),ink("mediaviewPipPlaybackActive",Qt::white),active));line.setWidth(line.width()*value);p.drawRoundedRect(line,2,2);};
    p.setOpacity(shown);const auto position=s.seekPreview>=0?s.seekPreview:s.state.position;bar(a.seek.marginsRemoved({4,4,4,4}),s.state.duration?unit(qreal(position)/s.state.duration):0.,s.levels[int(Hit::Seek)]);
    QFont font("Open Sans");font.setPixelSize(11);p.setFont(font);p.setPen(ink("mediaviewPipControlsFgOver",Qt::white));const QFontMetricsF metrics(font);const auto left=NativeMediaPlaybackControls::durationText(position),right=QString(QChar(8722))+NativeMediaPlaybackControls::durationText(s.state.duration-position);const auto top=a.seek.y()-metrics.height()+4+metrics.ascent();p.drawText(QPointF(inner.x()+6,top),left);p.drawText(QPointF(inner.right()+1-6-metrics.horizontalAdvance(right),top),right);
    if(a.volumeSlider.width()>8){p.setOpacity(shown*s.levels[int(Hit::Volume)]);bar(a.volumeSlider.marginsRemoved({4,4,4,4}),s.state.volume,1.);}
}
void NativeMediaPip::resizeEvent(QResizeEvent* e){QWidget::resizeEvent(e);update();}
void NativeMediaPip::updateSeek(QPoint point,bool finished){auto& s=*impl_;if(!s.state.duration)return;const auto line=areas().seek.marginsRemoved({4,4,4,4});const auto position=qRound64(unit(qreal(point.x()-line.x())/std::max(1,line.width()))*s.state.duration);s.seekPreview=finished?-1:position;update();const auto f=seekRequested;if(f)f(position,finished);}
void NativeMediaPip::updateVolume(QPoint point){const auto line=areas().volumeSlider.marginsRemoved({4,4,4,4});if(line.width()<=0)return;const auto value=unit(qreal(point.x()-line.x())/line.width());impl_->state.volume=value;if(value>0)impl_->lastVolume=value;update();const auto f=volumeChanged;if(f)f(value);}
void NativeMediaPip::mousePressEvent(QMouseEvent* e){
    if(e->button()!=Qt::LeftButton){e->ignore();return;}auto& s=*impl_;s.position.stop();s.pointerPressed=true;s.pressed=hit(e->position().toPoint());s.pressGlobal=e->globalPosition().toPoint();s.pressGeometry=contentGeometry();s.dragging=false;const auto point=e->position().toPoint();s.resizeEdges=resizeEdgesAt(point,size(),s.padding,s.attached|s.snapped);
    if(s.pressed==Hit::Seek||s.pressed==Hit::VolumeSlider)s.resizeEdges={};setCursor(resizeCursor(s.resizeEdges));e->accept();hover(s.pressed);if(s.pressed==Hit::Seek){updateSeek(point,false);return;}if(s.pressed==Hit::VolumeSlider){updateVolume(point);return;}
}
void NativeMediaPip::mouseMoveEvent(QMouseEvent* e){
    auto& s=*impl_;const auto point=e->position().toPoint();setCursor(resizeCursor(s.pointerPressed?s.resizeEdges:resizeEdgesAt(point,size(),s.padding,s.attached|s.snapped)));hover(hit(point));if(s.pressed==Hit::Seek){updateSeek(point,false);return;}if(s.pressed==Hit::VolumeSlider){updateVolume(point);return;}
    if(!s.pointerPressed||!(e->buttons()&Qt::LeftButton))return;const auto delta=e->globalPosition().toPoint()-s.pressGlobal;if(!s.dragging&&delta.manhattanLength()<=QApplication::startDragDistance())return;s.dragging=true;
    const auto available=availableAt(e->globalPosition().toPoint());auto geometry=s.pressGeometry;
    if(!s.resizeEdges){
        geometry.translate(delta);geometry.setSize(normalizedGeometry(geometry,s.ratio,available).size());const auto target=snappedGeometry(geometry,available);
        if(target.topLeft()!=geometry.topLeft()){
            if(s.position.state()!=QAbstractAnimation::Running||s.positionTo!=target.topLeft()||s.positionSize!=target.size()||s.positionScreen!=available){
                s.position.stop();s.positionFrom=contentGeometry().topLeft();s.positionTo=target.topLeft();s.positionSize=target.size();s.positionScreen=available;s.position.setStartValue(0.);s.position.setEndValue(1.);s.position.start();
            }
        }else{s.position.stop();setContentGeometry(geometry,available);}return;
    }
    const bool left=s.resizeEdges&Qt::LeftEdge,top=s.resizeEdges&Qt::TopEdge;const qreal ratio=qreal(s.ratio.width())/s.ratio.height();
    int width=geometry.width()+(left?-delta.x():delta.x());if(!(s.resizeEdges&(Qt::LeftEdge|Qt::RightEdge)))width=qRound((geometry.height()+(top?-delta.y():delta.y()))*ratio);
    const auto minimum=s.ratio.scaled(120,120,Qt::KeepAspectRatioByExpanding),maximum=s.ratio.scaled(available.size()-QSize(60,60),Qt::KeepAspectRatio);width=std::clamp(width,std::min(minimum.width(),maximum.width()),maximum.width());
    const int height=qRound(width/ratio);const QPoint anchor(left?geometry.right()+1:geometry.left(),top?geometry.bottom()+1:geometry.top());
    geometry=QRect(QPoint(left?anchor.x()-width:anchor.x(),top?anchor.y()-height:anchor.y()),QSize(std::max(1,width),std::max(1,height)));setContentGeometry(geometry,available);
}
void NativeMediaPip::mouseReleaseEvent(QMouseEvent* e){
    if(e->button()!=Qt::LeftButton)return;auto& s=*impl_;const auto pressed=s.pressed;const bool dragged=s.dragging;const auto over=hit(e->position().toPoint());s.pressed=Hit::None;s.pointerPressed=false;s.dragging=false;s.resizeEdges={};s.lastBodyClick=false;hover(over);e->accept();
    if(pressed==Hit::Seek){updateSeek(e->position().toPoint(),true);return;}if(pressed==Hit::VolumeSlider){updateVolume(e->position().toPoint());return;}
    if(dragged){const QPointer<NativeMediaPip> guard(this);if(s.position.state()!=QAbstractAnimation::Running){setContentGeometry(contentGeometry(),s.available);if(!guard)return;savePosition();}setCursor(resizeCursor(resizeEdgesAt(e->position().toPoint(),size(),s.padding,s.attached|s.snapped)));return;}if(pressed!=over)return;
    if(over==Hit::Close){close();return;}if(over==Hit::Enlarge){const auto f=restoreRequested;if(f)f();return;}
    if(over==Hit::Volume){const auto value=s.state.volume>0?0.:s.lastVolume;s.state.volume=value;update();const auto f=volumeChanged;if(f)f(value);return;}
    if(over==Hit::Body){s.lastBodyClick=true;const auto f=toggleRequested;if(f)f();return;}
}
void NativeMediaPip::mouseDoubleClickEvent(QMouseEvent* e){if(e->button()!=Qt::LeftButton||hit(e->position().toPoint())!=Hit::Body||!impl_->lastBodyClick)return;const QPointer<NativeMediaPip> guard(this);const auto undo=toggleRequested,restore=restoreRequested;if(undo)undo();if(guard&&restore)restore();}
void NativeMediaPip::leaveEvent(QEvent* e){QWidget::leaveEvent(e);if(!impl_->pointerPressed)setCursor(Qt::PointingHandCursor);hover(Hit::None);}
void NativeMediaPip::closeEvent(QCloseEvent* e){auto& s=*impl_;s.closing=true;savePosition();cancelInteraction();const auto f=std::move(closeRequested);QWidget::closeEvent(e);if(f)f();}

} // namespace telegram_like::client::app_desktop
