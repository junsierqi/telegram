#include "app_desktop/desktop_stories_viewer.h"
#include "app_desktop/desktop_story_media_controls.h"
#include "app_desktop/desktop_widgets.h"
#include <QScopeGuard>

#include <QCloseEvent>
#include <QApplication>
#include <QCursor>
#include <QPointer>
#include <QContextMenuEvent>
#include <QEnterEvent>
#include <QHideEvent>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSet>
#include <QResizeEvent>
#include <QWheelEvent>
#include <QWidgetAction>
#include <QScrollBar>
#include <QSignalBlocker>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
constexpr qint64 duration=5000;
qint64 monotonicNow(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}

bool validStoryViews(const std::optional<NativeStoryViewsSnapshot>& snapshot){
    if(!snapshot)return true;const auto& value=*snapshot;if(value.total<0||value.reactions<0||!value.revision||value.entries.size()>std::size_t(value.total))return false;QSet<QString> peers,entries;
    for(const auto& peer:value.recent){if(peer.id.isEmpty()||peer.name.isEmpty()||peers.contains(peer.id))return false;peers.insert(peer.id);}
    for(const auto& row:value.entries){if(row.id.isEmpty()||row.peer.id.isEmpty()||row.peer.name.isEmpty()||!row.date.isValid()||entries.contains(row.id))return false;entries.insert(row.id);if(row.kind!=NativeStoryViewKind::Viewed&&row.kind!=NativeStoryViewKind::Forwarded&&row.kind!=NativeStoryViewKind::Reposted)return false;}return true;
}
bool validStoryPhoto(const NativeStoryPhoto& photo){
    const bool phase=photo.load==NativeStoryLoadState::Ready||photo.load==NativeStoryLoadState::Loading||photo.load==NativeStoryLoadState::Stopped;
    return phase&&!photo.id.isEmpty()&&photo.posted.isValid()&&(!photo.views||*photo.views>=0)
        &&validStoryViews(photo.viewers)&&(!photo.video||native_valid_story_video(*photo.video))
        &&(photo.video?(photo.video->cached||photo.load!=NativeStoryLoadState::Ready):(!photo.image.isNull()||photo.load!=NativeStoryLoadState::Ready))
        &&(!photo.downloadProgress||(std::isfinite(*photo.downloadProgress)&&*photo.downloadProgress>=0&&*photo.downloadProgress<=1));
}
void checkProgress(double value){if(!std::isfinite(value)||value<0||value>1)throw std::invalid_argument("Invalid photo download progress");}
void checkScale(int value){if(value<=0)throw std::invalid_argument("Invalid caption interface scale");}
int boundedInt(double value){return int(std::clamp(value,double(std::numeric_limits<int>::min()),double(std::numeric_limits<int>::max())));}
bool opposite(int a,int b){return (a<0&&b>0)||(a>0&&b<0);}
}

NativeStoryRecentViewsGeometry native_story_recent_views_geometry(QRect outer,int count,int textWidth,int textHeight){
    count=std::clamp(count,0,4);const int avatars=count?count*15+9:0,full=avatars+8+textWidth,use=std::min(full,outer.width());
    const int ux=outer.x()+(outer.width()-use)/2,uy=outer.y()+(outer.height()-24)/2,ty=outer.y()+(outer.height()-textHeight)/2,top=std::min(uy,ty);
    return {{ux-8,top,use+16,std::max(24,textHeight)},{8,uy-top},{avatars+16,ty-top},avatars};
}
QImage native_story_recent_avatar(const QImage& image,bool topMost,qreal pixelRatio){
    if(image.isNull()||!std::isfinite(pixelRatio)||pixelRatio<=0)return {};
    const int side=std::max(1,qRound(120*pixelRatio));QImage result(side,side,QImage::Format_ARGB32_Premultiplied);result.setDevicePixelRatio(pixelRatio);result.fill(Qt::transparent);
    {QPainter painter(&result);painter.drawImage(QRect(48,48,24,24),image);if(!topMost){painter.setRenderHint(QPainter::Antialiasing);QPen pen(Qt::transparent);pen.setWidth(4);painter.setCompositionMode(QPainter::CompositionMode_Source);painter.setBrush(Qt::transparent);painter.setPen(pen);painter.drawEllipse(33,48,24,24);}}
    return result;
}
NativeStoryRecentViewsBar::NativeStoryRecentViewsBar(QWidget* parent):QWidget(parent){
    setObjectName("storyRecentViewsBar");setAccessibleName("Story views");setAttribute(Qt::WA_NoMousePropagation);setAttribute(Qt::WA_TranslucentBackground);setAutoFillBackground(false);setStyleSheet("background:transparent;");QFont body("Open Sans");body.setPixelSize(13);setFont(body);hide();
}
bool NativeStoryRecentViewsBar::canOpen()const{return views_.has_value()&&snapshot_&&!snapshot_->recent.empty()&&snapshot_->total>0&&(!contextValid||contextValid());}
void NativeStoryRecentViewsBar::setData(std::optional<int> views,std::optional<NativeStoryViewsSnapshot> snapshot){
    if(views_==views&&snapshot_==snapshot)return;views_=views;snapshot_=std::move(snapshot);
    text_=views_.value_or(0)?QString::number(*views_)+(*views_==1?" view":" views"):QStringLiteral("No views yet");
    if(views_.value_or(0)&&snapshot_&&snapshot_->reactions>0)text_+=QStringLiteral("  ")+QChar(0x2764)+QString::number(snapshot_->reactions);
    refresh();
}
void NativeStoryRecentViewsBar::setOuter(QRect outer){if(outer_==outer)return;outer_=outer;refresh();}
void NativeStoryRecentViewsBar::refresh(){
    const QFontMetrics metrics(font());const auto counter=measureCounter?measureCounter(text_):QSize(metrics.horizontalAdvance(text_),metrics.height());parts_=native_story_recent_views_geometry(outer_,snapshot_?int(snapshot_->recent.size()):0,counter.width(),counter.height());setGeometry(parts_.widget);setVisible(views_.has_value()&&!outer_.isEmpty());setCursor(canOpen()?Qt::PointingHandCursor:Qt::ArrowCursor);setAccessibleDescription(text_);update();
}
void NativeStoryRecentViewsBar::paintEvent(QPaintEvent*){
    QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);painter.setPen(textColor);painter.setFont(font());const QFontMetrics metrics(font());const auto textRect=QRect(parts_.text,QSize(std::max(0,width()-parts_.avatarsWidth-8),metrics.height()));if(paintCounter)paintCounter(painter,textRect,text_);else painter.drawText(textRect,Qt::AlignLeft|Qt::AlignTop,metrics.elidedText(text_,Qt::ElideRight,textRect.width()));
    if(!snapshot_)return;const int count=std::min(4,int(snapshot_->recent.size()));
    // RecentViews calls finishAnimating immediately after updating GroupCallUserpics.
    // Draw the source settled overlap order; no invented entry animation here.
    const auto ratio=devicePixelRatioF();
    for(int i=count-1;i>=0;--i){const QRect target(parts_.avatars+QPoint(i*15,0),QSize(24,24));const auto& avatar=snapshot_->recent[i].avatar;if(avatar.isNull())continue;
        if(avatarCache_[i].isNull()||avatarKeys_[i]!=avatar.cacheKey()||avatarCache_[i].devicePixelRatio()!=ratio){avatarCache_[i]=native_story_recent_avatar(avatar,i==0,ratio);avatarKeys_[i]=avatar.cacheKey();}
        painter.drawImage(target,avatarCache_[i],QRectF(48*ratio,48*ratio,24*ratio,24*ratio));
    }
}
void NativeStoryRecentViewsBar::mousePressEvent(QMouseEvent* event){if(event->button()==Qt::LeftButton&&canOpen()&&openRequested){const auto callback=openRequested;callback();}event->accept();}
void NativeStoryRecentViewsBar::mouseReleaseEvent(QMouseEvent* event){event->accept();}

NativeStoryViewRow::NativeStoryViewRow(QWidget* parent):QAbstractButton(parent){
    setObjectName("storyViewRow");setFixedHeight(40);setMinimumWidth(240);setMaximumWidth(240);setFocusPolicy(Qt::NoFocus);setMouseTracking(true);setAttribute(Qt::WA_NoMousePropagation);QFont body("Open Sans");body.setPixelSize(13);setFont(body);
    connect(this,&QAbstractButton::clicked,this,[this]{if(contextValid&&!contextValid())return;if(entry_&&activated){const auto callback=activated;const auto entry=*entry_;callback(entry);}else if(!entry_&&emptyActivated){const auto callback=emptyActivated;callback();}});
}
void NativeStoryViewRow::cancelPointer(bool invalidate){
    invalidated_=invalidate;pointerButton_=Qt::NoButton;setDown(false);if(clearEffect)clearEffect();if(pointerCancelled)pointerCancelled();
}
NativeStoryViewRow::~NativeStoryViewRow(){pointerCancelled={};if(clearEffect)clearEffect();}
void NativeStoryViewRow::setEntry(std::optional<NativeStoryViewEntry> entry){
    const bool changed=bool(entry_)!=bool(entry)||(entry_&&entry&&(entry_->id!=entry->id||entry_->peer.id!=entry->peer.id));
    if(changed&&(pointerButton_!=Qt::NoButton||isDown()))cancelPointer(true);
    entry_=std::move(entry);if(!entry_)for(auto* child:findChildren<QWidget*>(QString(),Qt::FindDirectChildrenOnly))child->hide();setAccessibleName(entry_?entry_->peer.name:QStringLiteral("Loading story viewer"));update();
}
void NativeStoryViewRow::setSelected(bool selected){if(selected_==selected)return;selected_=selected;update();}
void NativeStoryViewRow::enterEvent(QEnterEvent*){setSelected(true);if(hovered)hovered();}
void NativeStoryViewRow::leaveEvent(QEvent*){setSelected(false);}
void NativeStoryViewRow::hideEvent(QHideEvent* event){cancelPointer();QAbstractButton::hideEvent(event);}
void NativeStoryViewRow::mousePressEvent(QMouseEvent* event){
    const auto global=event->globalPosition().toPoint();if((contextValid&&!contextValid())||(pointerAllowed&&!pointerAllowed(global))||event->button()==Qt::NoButton){event->accept();return;}
    invalidated_=false;pointerButton_=event->button();if(pressEffect)pressEffect(event->position(),rect());
    if(event->button()==Qt::LeftButton)QAbstractButton::mousePressEvent(event);else{setDown(rect().contains(event->position().toPoint()));event->accept();Q_EMIT pressed();}
}
void NativeStoryViewRow::mouseMoveEvent(QMouseEvent* event){
    const auto global=event->globalPosition().toPoint();if(pointerMoved)pointerMoved(global);
    if((contextValid&&!contextValid())||(pointerAllowed&&!pointerAllowed(global))){event->accept();return;}
    const bool inside=rect().contains(event->position().toPoint());setSelected(inside);if(inside&&hovered)hovered();
    if(pointerButton_==Qt::LeftButton&&!inside&&draggedOutside)draggedOutside(global);
    if(pointerButton_!=Qt::NoButton&&pointerButton_!=Qt::LeftButton){setDown(inside);event->accept();return;}QAbstractButton::mouseMoveEvent(event);
}
void NativeStoryViewRow::mouseReleaseEvent(QMouseEvent* event){
    const auto global=event->globalPosition().toPoint();if(invalidated_||(contextValid&&!contextValid())||(pointerAllowed&&!pointerAllowed(global))){cancelPointer();event->accept();return;}
    const auto was=pointerButton_;pointerButton_=Qt::NoButton;const bool inside=rect().contains(event->position().toPoint());
    if(was==Qt::LeftButton&&!inside&&releasedOutside){setDown(false);if(releaseEffect)releaseEffect();const auto callback=releasedOutside;event->accept();callback(global);return;}
    if(was==Qt::LeftButton&&event->button()==Qt::LeftButton){if(releaseEffect)releaseEffect();QAbstractButton::mouseReleaseEvent(event);return;}
    bool activate=was!=Qt::NoButton&&inside&&isDown();if(was==Qt::NoButton&&inside&&event->button()==Qt::LeftButton)activate=true;
#ifdef Q_OS_UNIX
    if(inside&&event->button()==Qt::RightButton)activate=true;
#endif
    setDown(false);if(releaseEffect)releaseEffect();event->accept();const QPointer<NativeStoryViewRow> alive(this);if(was!=Qt::NoButton)Q_EMIT released();if(alive&&activate)Q_EMIT clicked(false);
}
void NativeStoryViewRow::paintEvent(QPaintEvent*){
    QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);if(auto* menu=qobject_cast<QMenu*>(window())){const auto origin=mapTo(menu,QPoint());QPainterPath path;path.addRoundedRect(QRectF(-origin.x(),-origin.y(),menu->width(),menu->height()),7,7);painter.setClipPath(path);}painter.fillRect(rect(),selected_&&isEnabled()?backgroundOver:background);if(paintEffect){painter.save();painter.setClipRect(rect(),Qt::IntersectClip);paintEffect(painter);painter.restore();}painter.setPen(Qt::NoPen);
    if(!entry_){auto ink=foreground;ink.setAlphaF(ink.alphaF()*.2);painter.setBrush(ink);painter.drawEllipse(QRect(13,5,30,30));const int h=QFontMetrics(font()).height()/2;painter.drawRoundedRect(QRect(57,(height()-h)/2,std::max(0,166-scrollBarSkip),h),h/2.,h/2.);return;}
    const auto& entry=*entry_;if(!entry.peer.avatar.isNull()){QPainterPath path;path.addEllipse(QRect(13,5,30,30));painter.save();painter.setClipPath(path);painter.drawImage(QRect(13,5,30,30),entry.peer.avatar,entry.peer.avatar.rect());painter.restore();}
    if(paintText)paintText(painter,entry,selected_);else{
        const QString date=entry.status.isEmpty()?entry.date.toString("hh:mm"):entry.status;const bool withDate=!date.isEmpty();const int reactionSkip=reactionImage.isNull()?0:34,textWidth=166-scrollBarSkip-reactionSkip;
        painter.setPen(foreground);painter.setFont(font());const QFontMetrics metrics(font());painter.drawText(QRect(57,withDate?3:(40-metrics.height())/2,textWidth,metrics.height()),Qt::AlignLeft|Qt::AlignTop,metrics.elidedText(entry.peer.name,Qt::ElideRight,textWidth));
        if(withDate){const auto& icon=selected_&&!dateIconOver.isNull()?dateIconOver:dateIcon;if(!icon.isNull())painter.drawImage(dateIconPosition,icon);QFont dateFont=font();dateFont.setPixelSize(12);painter.setFont(dateFont);painter.setPen(subtext);const QFontMetrics dateMetrics(dateFont);painter.drawText(QRect(72,20,std::max(0,textWidth-15),dateMetrics.height()),Qt::AlignLeft|Qt::AlignTop,dateMetrics.elidedText(date,Qt::ElideRight,std::max(0,textWidth-15)));}
    }
    if(!reactionImage.isNull())painter.drawImage(QRect(width()-17-18,(height()-18)/2,18,18),reactionImage,reactionImage.rect());
}

NativeCaptionBarGeometry native_caption_bar_geometry(NativeCaptionScrollState state,int width,int height){
    const int thickness=width-6,available=height-6;
    if(state.fullSize<=0||state.visibleFrom>=state.visibleTill||thickness<=0||height<6+2*thickness)return {};
    const int visible=state.visibleTill-state.visibleFrom,scrollable=state.fullSize-visible;
    const int wanted=int(qint64(available)*visible/state.fullSize);
    if(wanted>=available)return {};
    const int bar=std::max(std::min(40,available/2),wanted),outside=available-bar;
    const int from=int(qint64(outside)*state.visibleFrom/scrollable),till=from+bar;
    const int cutFrom=std::clamp(from,0,available-thickness),cutTill=std::clamp(till,thickness,available);
    return {{3,3,thickness,available},{3,3+cutFrom,thickness,cutTill-cutFrom}};
}
NativeCaptionScrollBar::NativeCaptionScrollBar(QWidget* parent):QWidget(parent),hideTimer_(this),animationTimer_(this){
    setAutoFillBackground(false);setAttribute(Qt::WA_TranslucentBackground);setStyleSheet("background:transparent;");
    setObjectName("storyCaptionOverlayScrollBar");setAccessibleName("Scroll story caption");setFocusPolicy(Qt::NoFocus);setAttribute(Qt::WA_NoMousePropagation);setMouseTracking(false);
    hideTimer_.setSingleShot(true);hideTimer_.setInterval(1000);hideTimer_.setObjectName("storyCaptionBarHideTimer");
    animationTimer_.setInterval(16);animationTimer_.setObjectName("storyCaptionBarAnimationTimer");
    connect(&hideTimer_,&QTimer::timeout,this,[this]{setShown(false);});
    connect(&animationTimer_,&QTimer::timeout,this,[this]{update();const auto now=monotonicNow();if((animationAllowed&&!animationAllowed())||(now-shownFade_.started>=150&&now-overFade_.started>=150&&now-highlightFade_.started>=150))animationTimer_.stop();});hide();
}

NativeCaptionBarGeometry native_scroll_area_bar_geometry(NativeCaptionScrollState state,int width,int height){
    const qint64 visible=qint64(state.visibleTill)-state.visibleFrom;
    if(state.fullSize<=0||visible<=0||visible>=state.fullSize||width<=6||height<20)return {};
    const int wanted=int(qint64(height)*visible/state.fullSize);
    if(wanted>=height)return {};
    const int bar=std::max(20,wanted),range=int(state.fullSize-visible);
    const int from=int(qint64(height-bar)*std::clamp(state.visibleFrom,0,range)/range);
    return {{3,0,width-6,height},{3,from,width-6,bar}};
}
void NativeCaptionScrollBar::setScrollAreaStyle(){
    if(scrollAreaStyle_)return;scrollAreaStyle_=true;refreshGeometry();
}
double NativeCaptionScrollBar::value(const Fade& fade)const{
    if(animationAllowed&&!animationAllowed())return fade.to;
    const double progress=std::clamp((monotonicNow()-fade.started)/150.,0.,1.);return fade.from+(fade.to-fade.from)*progress;
}
void NativeCaptionScrollBar::retarget(Fade& fade,double target){
    fade={value(fade),target,monotonicNow()};
    if(!animationAllowed||animationAllowed())animationTimer_.start();update();
}
void NativeCaptionScrollBar::refreshGeometry(){geometry_=scrollAreaStyle_?native_scroll_area_bar_geometry(state_,width(),height()):native_caption_bar_geometry(state_,width(),height());setVisible(!geometry_.thumb.isEmpty());update();}
void NativeCaptionScrollBar::setScrollState(NativeCaptionScrollState state){if(state_==state)return;state_=state;refreshGeometry();setShown(true);}
void NativeCaptionScrollBar::setShown(bool shown){const bool changed=shown_!=shown;shown_=shown;if(shown)hideTimer_.start();if(changed)retarget(shownFade_,shown?1.:0.);update();}
void NativeCaptionScrollBar::highlight(bool before){if(before!=(overBar_||dragging_))retarget(highlightFade_,(overBar_||dragging_)?1.:0.);}
void NativeCaptionScrollBar::stop(){hideTimer_.stop();animationTimer_.stop();shown_=over_=overBar_=dragging_=false;dragOverscroll_=0;shownFade_=overFade_=highlightFade_={};}
void NativeCaptionScrollBar::paintEvent(QPaintEvent*){
    if(geometry_.thumb.isEmpty())return;const double light=value(highlightFade_),over=std::max(value(overFade_),light),shown=std::max(value(shownFade_),over);if(shown<1./255)return;
    const auto mix=[](QColor a,QColor b,double ratio){return QColor(qRound(a.red()+(b.red()-a.red())*ratio),qRound(a.green()+(b.green()-a.green())*ratio),qRound(a.blue()+(b.blue()-a.blue())*ratio),qRound(a.alpha()+(b.alpha()-a.alpha())*ratio));};
    auto track=mix(trackColor,trackOverColor,over),thumb=mix(thumbColor,thumbOverColor,light);track.setAlpha(qRound(track.alpha()*shown));thumb.setAlpha(qRound(thumb.alpha()*shown));
    QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);painter.setPen(Qt::NoPen);painter.setBrush(track);painter.drawRoundedRect(geometry_.area,2,2);painter.setBrush(thumb);painter.drawRoundedRect(geometry_.thumb,2,2);
}
void NativeCaptionScrollBar::resizeEvent(QResizeEvent*){refreshGeometry();}
void NativeCaptionScrollBar::enterEvent(QEnterEvent*){hideTimer_.stop();setMouseTracking(true);if(!over_){over_=true;retarget(overFade_,1.);}}
void NativeCaptionScrollBar::leaveEvent(QEvent*){if(!dragging_)setMouseTracking(false);over_=false;retarget(overFade_,0.);const bool before=overBar_||dragging_;overBar_=false;highlight(before);if(shown_)hideTimer_.start();}
int NativeCaptionScrollBar::scaleToBar(int delta)const{const int scrollable=state_.fullSize-(state_.visibleTill-state_.visibleFrom),outside=geometry_.area.height()-geometry_.thumb.height();return outside<=0||scrollable<=outside?delta:int(qint64(delta)*scrollable/outside);}
void NativeCaptionScrollBar::mouseMoveEvent(QMouseEvent* event){
    const bool before=overBar_||dragging_;overBar_=geometry_.thumb.contains(event->position().toPoint());highlight(before);
    if(!dragging_||geometry_.thumb.isEmpty())return;
    const auto position=event->globalPosition().toPoint();int change=scaleToBar(position.y()-dragPosition_.y());dragPosition_=position;
    if(opposite(dragOverscroll_,change)){const int rest=change<0?std::max(dragOverscroll_+change,0):std::min(dragOverscroll_+change,0);change-=rest-dragOverscroll_;dragOverscroll_=rest;}
    if(change){const int next=std::clamp(state_.visibleFrom+change,std::min(state_.visibleFrom,0),std::max(state_.visibleFrom,state_.fullSize-(state_.visibleTill-state_.visibleFrom)));const int applied=next-state_.visibleFrom;if(change!=applied)dragOverscroll_=opposite(dragOverscroll_,change)?change:dragOverscroll_+change;if(scrollTo)scrollTo(next);}
    event->accept();
}
void NativeCaptionScrollBar::mousePressEvent(QMouseEvent* event){
    if(geometry_.thumb.isEmpty())return;const bool before=overBar_||dragging_;dragging_=true;highlight(before);dragPosition_=event->globalPosition().toPoint();dragOverscroll_=0;
    // The original hover hit state determines whether a press jumps the track.
    if(!overBar_){const int start=geometry_.area.y(),full=geometry_.area.height(),bar=geometry_.thumb.height(),half=bar/2;const int middle=std::clamp(event->position().toPoint().y(),start+half,start+full+half-bar);const int range=state_.fullSize-(state_.visibleTill-state_.visibleFrom);if(full>bar&&scrollTo)scrollTo(int(qint64(range)*(middle-half-start)/(full-bar)));}event->accept();
}
void NativeCaptionScrollBar::mouseReleaseEvent(QMouseEvent* event){const bool before=overBar_||dragging_;dragging_=false;highlight(before);if(!over_)setMouseTracking(false);event->accept();}
void NativeCaptionScrollBar::hideEvent(QHideEvent*){stop();}
bool NativeCaptionScrollBar::event(QEvent* event){setAttribute(Qt::WA_NoMousePropagation,event->type()!=QEvent::Wheel);return QWidget::event(event);}
void NativeCaptionScrollBar::wheelEvent(QWheelEvent* event){event->ignore();}

NativeStoryViewsMenu::NativeStoryViewsMenu(QWidget* parent):QMenu(parent){
    setObjectName("storyViewsMenu");setFixedWidth(240);setStyleSheet("QMenu {background:#292d33;border:none;border-radius:7px;padding:0;}");
    auto* action=new QWidgetAction(this);padded_=new QWidget(this);padded_->setObjectName("storyViewsMenuPadding");padded_->setFixedWidth(240);padded_->setStyleSheet("background:transparent;");scroll_=new QScrollArea(padded_);scroll_->setObjectName("storyViewsMenuScroll");scroll_->setFrameShape(QFrame::NoFrame);scroll_->setWidgetResizable(false);scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);scroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);scroll_->setFixedWidth(240);scroll_->setStyleSheet("QScrollArea {background:transparent;border:none;}");scroll_->viewport()->setAutoFillBackground(false);scroll_->viewport()->setStyleSheet("background:transparent;");
    body_=new QWidget;body_->setObjectName("storyViewsMenuRows");scroll_->setWidget(body_);body_->setAutoFillBackground(false);body_->setStyleSheet("background:transparent;");action->setDefaultWidget(padded_);addAction(action);
    bar_=new NativeCaptionScrollBar(scroll_);bar_->setObjectName("storyViewsOverlayScrollBar");bar_->animationAllowed=[this]{return !animationAllowed||animationAllowed();};bar_->scrollTo=[this](int y){scroll_->verticalScrollBar()->setValue(y);};
    connect(scroll_->verticalScrollBar(),&QScrollBar::valueChanged,this,[this]{
        updateScrollBar();if(rebuilding_||(contextValid&&!contextValid()))return;
        const int loaded=int(snapshot_.entries.size());
        if(snapshot_.total>loaded&&loaded*40<scroll_->verticalScrollBar()->value()+640&&requestMore&&requested_<=loaded){requested_=loaded+50;const auto callback=requestMore;callback(loaded+50);}
        else if(loaded>limit_&&scroll_->verticalScrollBar()->value()+scroll_->height()+640>=int(rows_.size())*40){limit_+=50;rebuild();}
    });
}
NativeStoryViewsMenu::~NativeStoryViewsMenu(){
    rebuilding_=true;QObject::disconnect(scroll_->verticalScrollBar(),nullptr,this,nullptr);
    bar_->stop();bar_->scrollTo={};bar_->animationAllowed={};
    for(auto* row:rows_){row->activated={};row->contextValid={};row->hovered={};row->emptyActivated={};row->pointerAllowed={};row->pointerMoved={};row->draggedOutside={};row->releasedOutside={};row->pointerCancelled={};row->cancelPointer();}
    clear();rows_.clear();body_=nullptr;scroll_=nullptr;bar_=nullptr;padded_=nullptr;
}
void NativeStoryViewsMenu::setSnapshot(NativeStoryViewsSnapshot snapshot){
    if(snapshot_==snapshot&&!rows_.empty())return;snapshot_=std::move(snapshot);if(requested_<=int(snapshot_.entries.size()))requested_=0;rebuild();
}
void NativeStoryViewsMenu::rebuild(){
    if(rebuilding_)return;rebuilding_=true;
    const int previousHeight=height(),previousScroll=scroll_->verticalScrollBar()->value();
    const int count=std::min(std::max(snapshot_.total,0),limit_);
    while(int(rows_.size())>count){delete rows_.back();rows_.pop_back();}
    while(int(rows_.size())<count){
        const int index=int(rows_.size());auto* row=new NativeStoryViewRow(body_);row->hovered=[this,index]{selectRow(index);};row->contextValid=[this]{return !contextValid||contextValid();};
        row->pointerAllowed=[this](QPoint global){return pointer_.permits(global,QApplication::startDragDistance());};row->pointerMoved=[this](QPoint){pointer_.moved();};row->draggedOutside=[this](QPoint global){dragTo(global);};row->releasedOutside=[this](QPoint global){releaseTo(global);};row->pointerCancelled=[this]{crossDrag_=false;dragRow_=-1;dragEntry_.clear();dragPeer_.clear();};
        row->emptyActivated=[this]{if(!contextValid||contextValid())hide();};row->activated=[this](const NativeStoryViewEntry& entry){if(contextValid&&!contextValid())return;const auto callback=chosen;if(callback&&activating)activating();if(contextValid&&!contextValid())return;hide();if(callback)callback(entry);};rows_.push_back(row);
    }
    for(int i=0;i<count;++i){auto* row=rows_[i];row->move(0,i*40);row->scrollBarSkip=count*40>310?10:0;if(configureSurface)configureSurface(row);
        if(i<int(snapshot_.entries.size())){row->setEntry(snapshot_.entries[i]);if(configureRow)configureRow(row,snapshot_.entries[i]);}else row->setEntry({});row->show();
    }
    body_->resize(240,count*40);scroll_->setFixedHeight(std::min(310,count*40));scroll_->move(0,6);padded_->setFixedHeight(scroll_->height()+10);scroll_->verticalScrollBar()->setValue(previousScroll);
    if(selected_>=count)selected_=-1;selectRow(selected_);updateScrollBar();if(!actions().isEmpty())actions().front()->setData(count);adjustSize();
    if(isVisible()&&height()!=previousHeight)move(x(),y()-(height()-previousHeight));
    rebuilding_=false;
}
void NativeStoryViewsMenu::updateScrollBar(){
    if(!bar_)return;bar_->setGeometry(layoutDirection()==Qt::RightToLeft?0:230,0,10,scroll_->height());const int from=scroll_->verticalScrollBar()->value();bar_->setScrollState({body_->height(),from,from+scroll_->height()});bar_->raise();
}
void NativeStoryViewsMenu::popupAbove(QRect anchor){
    if((contextValid&&!contextValid())||rows_.empty())return;pointer_.reset(QCursor::pos());crossDrag_=false;dragRow_=-1;dragEntry_.clear();dragPeer_.clear();adjustSize();popup(QPoint(anchor.x()+(anchor.width()-width())/2,anchor.y()-height()));
    if(snapshot_.total>int(snapshot_.entries.size())&&requestMore){requested_=std::max(100,int(snapshot_.entries.size())+50);const auto callback=requestMore;callback(requested_);}
}
int NativeStoryViewsMenu::rowAt(QPoint global)const{
    if(!scroll_->viewport()->rect().contains(scroll_->viewport()->mapFromGlobal(global)))return -1;const auto point=body_->mapFromGlobal(global);if(point.x()<0||point.x()>=240||point.y()<0)return -1;const int index=point.y()/40;return index<int(rows_.size())?index:-1;
}
void NativeStoryViewsMenu::dragTo(QPoint global){
    crossDrag_=true;dragRow_=rowAt(global);selectRow(dragRow_);dragEntry_.clear();dragPeer_.clear();if(dragRow_>=0&&dragRow_<int(snapshot_.entries.size())){dragEntry_=snapshot_.entries[dragRow_].id;dragPeer_=snapshot_.entries[dragRow_].peer.id;}
}
void NativeStoryViewsMenu::releaseTo(QPoint global){
    if(!crossDrag_)return;crossDrag_=false;const int index=rowAt(global);if(index<0||index!=dragRow_||(contextValid&&!contextValid())||!pointer_.permits(global,QApplication::startDragDistance()))return;
    if(index<int(snapshot_.entries.size())){const auto& target=snapshot_.entries[index];if(target.id!=dragEntry_||target.peer.id!=dragPeer_)return;}else if(!dragEntry_.isEmpty())return;
    auto* row=rows_[index];dragRow_=-1;dragEntry_.clear();dragPeer_.clear();row->click();
}
void NativeStoryViewsMenu::selectRow(int index){selected_=index;for(int i=0;i<int(rows_.size());++i)rows_[i]->setSelected(i==index);}
void NativeStoryViewsMenu::keyPressEvent(QKeyEvent* event){
    if(contextValid&&!contextValid()){hide();return;}const int key=event->key();
    if(key==Qt::Key_Escape){hide();event->accept();return;}
    if(key==Qt::Key_Up||key==Qt::Key_Down||key==Qt::Key_Home||key==Qt::Key_End){const int count=int(rows_.size());if(!count)return;const int next=key==Qt::Key_Home?0:key==Qt::Key_End?count-1:selected_<0?(key==Qt::Key_Up?count-1:0):(selected_+(key==Qt::Key_Up?-1:1)+count)%count;selectRow(next);scroll_->ensureWidgetVisible(rows_[next],0,0);event->accept();return;}
    if((key==Qt::Key_Return||key==Qt::Key_Enter||key==Qt::Key_Space)&&selected_>=0&&selected_<int(rows_.size())){rows_[selected_]->click();event->accept();return;}
    QMenu::keyPressEvent(event);
}
void NativeStoryViewsMenu::hideEvent(QHideEvent* event){crossDrag_=false;dragRow_=-1;dragEntry_.clear();dragPeer_.clear();for(auto* row:rows_)row->cancelPointer();if(bar_)bar_->stop();QMenu::hideEvent(event);}

void NativeCaptionElasticMotion::track(NativeCaptionScrollPhase phase,int delta,qint64 eventTime,qint64 now,int styleScalePercent){
    checkScale(styleScalePercent);eventTime=eventTime?eventTime:now;
    const bool momentum=phase==NativeCaptionScrollPhase::Momentum;
    if(phase!=NativeCaptionScrollPhase::Update&&!momentum){
        if(phase==NativeCaptionScrollPhase::Begin){velocity_=0;velocityTime_=0;lastEvent_=eventTime;pending_=0;}
        lastMomentum_=false;return;
    }
    const auto elapsed=lastEvent_?eventTime-lastEvent_:0;
    if(elapsed>0&&elapsed<100){const auto limit=6000.*styleScalePercent/100.;velocity_=std::clamp(delta*1000./elapsed,-limit,limit);velocityTime_=now;}
    else if(!momentum||lastMomentum_){velocity_=0;velocityTime_=now;}
    lastEvent_=eventTime;lastMomentum_=momentum;
}
void NativeCaptionElasticMotion::addOverscroll(int delta,bool touch,int styleScalePercent){
    checkScale(styleScalePercent);delta=boundedInt(double(delta)*(touch?2.:1.));
    if(!delta)return;
    if(!accumulated_){
        if(opposite(pending_,delta))pending_=0;
        pending_=boundedInt(double(pending_)+delta);
        const auto minimum=std::max(1,boundedInt(std::round(10.*styleScalePercent/100.-.01)));
        if(std::abs(double(pending_))<minimum)return;
        delta=pending_;pending_=0;
    }
    const auto next=boundedInt(double(accumulated_)+delta);
    accumulated_=opposite(accumulated_,next)?0:next;
    offset_=boundedInt(std::round(accumulated_/20.));
}
int NativeCaptionElasticMotion::reconcile(int delta){
    if(delta&&offset_&&!returning_&&opposite(offset_,delta)){
        const int unwound=offset_<0?std::min(boundedInt(double(offset_)+delta),0):std::max(boundedInt(double(offset_)+delta),0);
        delta-=unwound-offset_;offset_=unwound;accumulated_=boundedInt(offset_*20.);
    }
    return delta;
}
void NativeCaptionElasticMotion::startReturn(int side,qint64 now){
    if(side!=-1&&side!=1)throw std::invalid_argument("Invalid caption spring side");
    side_=side;x0_=offset_;v0_=velocityTime_&&now-velocityTime_<=100?velocity_:0.;
    const auto reference=x0_?x0_:double(side_);const auto push=v0_*.31;const auto decay=20./1.6;
    peak_=push!=0&&((push>0)==(reference>0))?std::max(0.,1./decay-x0_/push):0.;
    returnStart_=now;returning_=true;
}
void NativeCaptionElasticMotion::advance(qint64 now,bool animations){
    if(!returning_)return;
    const auto elapsed=std::max<qint64>(0,now-returnStart_);const auto time=std::min<qint64>(1000,elapsed)/1000.;
    const auto value=(x0_+v0_*.31*time)*std::exp(-(20./1.6)*time);const auto rounded=boundedInt(std::round(value));
    const auto reference=x0_?x0_:double(side_);const bool crossed=value==0?x0_!=0:((value>0)!=(reference>0));
    if(!animations||!side_||crossed||elapsed>=1000||(!rounded&&time>=peak_)){finish();return;}
    offset_=rounded;
}
void NativeCaptionElasticMotion::cancelReturn(){
    if(!returning_)return;returning_=false;side_=0;accumulated_=boundedInt(offset_*20.);
}
void NativeCaptionElasticMotion::finish(){returning_=false;side_=0;offset_=accumulated_=0;}
void NativeCaptionElasticMotion::reset(){*this=NativeCaptionElasticMotion();}

void NativeCaptionTouchVelocity::sample(QPoint position,qint64 now,bool automatic){
    if(valid_){
        const auto elapsed=now-time_;
        if(elapsed>0){
            const auto pixels=(position-position_)*(elapsed>1000?0:1000/int(elapsed));
            const int y=std::abs(pixels.y())>3?pixels.y():0,x=std::abs(pixels.x())>3?pixels.x():0;
            if(automatic){
                const int oldY=speed_.y(),oldX=speed_.x();
                if((oldY<=0&&y<=0)||((oldY>=0&&y>=0)&&(oldX<=0&&x<=0))||(oldX>=0&&x>=0)){
                    speed_.setY(std::clamp(oldY+y/4,-4000,4000));speed_.setX(std::clamp(oldX+x/4,-4000,4000));
                }else speed_={};
            }else if(!speed_.isNull()){
                speed_.setX(std::clamp(speed_.x()/4+x*3/4,-2500,2500));speed_.setY(std::clamp(speed_.y()/4+y*3/4,-2500,2500));
            }else speed_={x,y};
        }
    }else valid_=true;
    time_=now;position_=position;
}
void NativeCaptionTouchVelocity::decelerate(int elapsed){
    if(elapsed<0)throw std::invalid_argument("Invalid caption momentum elapsed time");
    const int x=speed_.x(),y=speed_.y();speed_.setX(x==0?x:x>0?std::max(0,x-elapsed):std::min(0,x+elapsed));speed_.setY(y==0?y:y>0?std::max(0,y-elapsed):std::min(0,y+elapsed));
}
void NativeCaptionTouchVelocity::reset(){speed_={};valid_=false;}

void NativeStoryRadialAnimation::start(double progress,qint64 now){
    checkProgress(progress);first_=lastStart_=lastTime_=now;from_=current_=qRound(progress*5744);to_=qRound(std::max(progress,.0001)*5744);active_=true;
}
void NativeStoryRadialAnimation::update(double progress,bool finished,qint64 now,bool animations){
    checkProgress(progress);const auto target=qRound(std::max(progress,.0001)*5744);
    if(target!=qRound(to_)||finished_!=finished){from_=current_;to_=target;finished_=finished;lastStart_=lastTime_;}
    lastTime_=now;const double dt=now-lastStart_,full=now-first_;opacity_=std::min((finished_?double(lastStart_-first_):full)/350.,1.);
    if(!animations){current_=to_;if(finished)stop();}
    else if(!finished_)current_=from_+(to_-from_)*(1.-350./(350.+dt));
    else if(dt>=350){current_=to_;stop();}
    else{current_=from_+(to_-from_)*(dt/350.);opacity_*=1.-dt/350.;}
    const auto phase=full/3000.;rotation_=5760*(phase-std::floor(phase));
}
void NativeStoryRadialAnimation::stop(){first_=lastStart_=lastTime_=0;from_=to_=current_=0;active_=false;}
NativeStoryRadialState NativeStoryRadialAnimation::state(bool rtl,bool animations)const{
    const auto length=16+qRound(current_);auto from=1440-length-(animations?qRound(rotation_):0);if(rtl){from=1440-(from-1440)-length;if(from<0)from+=5760;}return {opacity_,from,length,active_};
}


struct NativeStoriesPhotoViewer::VideoState {
    NativeStoryVideoWaitingAnimation waiting;
    bool decoderWaiting=false;
    std::optional<NativeStoryVideo> active;
    std::unique_ptr<NativeCachedVideoPlayer> player;
    std::unique_ptr<NativeStoryMediaControls> controls;
    QImage frame;
    qint64 position=0,duration=0;
    quint64 token=0;
    bool ended=false,error=false,syncing=false,advancePosted=false;
};

NativeStoriesPhotoViewer::NativeStoriesPhotoViewer(std::vector<NativeStoryPhoto> photos,int index,QImage avatar,QWidget* parent,Clock clock)
:QWidget(parent),photos_(std::move(photos)),index_(index),avatar_(std::move(avatar)),clock_(clock?std::move(clock):Clock(monotonicNow)),timer_(this),loading_timer_(this){
    if(photos_.empty()||index<0||index>=int(photos_.size()))throw std::invalid_argument("Invalid story photo selection");
    QSet<QString> ids;
    for(const auto& photo:photos_){
        if(!validStoryPhoto(photo)||ids.contains(photo.id))throw std::invalid_argument("Invalid ready story photo");
        ids.insert(photo.id);
    }
    setObjectName("nativeStoriesPhotoViewer");setMinimumSize(480,360);resize(800,600);setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_TranslucentBackground);timer_.setObjectName("storyPhotoPlaybackTimer");timer_.setInterval(100);last_=clock_();
    loading_timer_.setObjectName("storyPhotoLoadingTimer");loading_timer_.setInterval(16);QObject::connect(&loading_timer_,&QTimer::timeout,this,[this]{pollLoading();});
    QObject::connect(&timer_,&QTimer::timeout,this,[this]{poll();});refreshIdentity();
}
NativeStoriesPhotoViewer::~NativeStoriesPhotoViewer(){closed_=true;timer_.stop();loading_timer_.stop();resetVideo();if(destructionCleanup)destructionCleanup();}
QImage NativeStoriesPhotoViewer::currentMediaFrame()const{
    if(!currentPhoto().video)return currentPhoto().image;
    return video_&&video_->active==currentPhoto().video?video_->frame:QImage();
}
bool NativeStoriesPhotoViewer::imageReady()const{return !currentMediaFrame().isNull();}
bool NativeStoriesPhotoViewer::playbackAllowed()const{return isVisible()&&!closed_&&!paused_&&!held_&&!menu_&&!layer_&&!caption_&&!inactive_&&!tooltip_;}
void NativeStoriesPhotoViewer::resetVideo(){
    if(!video_)return;const QPointer<NativeStoriesPhotoViewer> guard(this);const bool syncing=video_->syncing;video_->syncing=true;
    ++video_->token;video_->player.reset();video_->active.reset();video_->frame={};video_->position=video_->duration=0;video_->ended=video_->error=video_->advancePosted=false;video_->waiting.reset();video_->decoderWaiting=false;
    if(video_->controls)video_->controls->hidePopups();
    if(guard&&video_)video_->syncing=syncing;
}
void NativeStoriesPhotoViewer::syncMediaControls(){
    if(!video_||!video_->controls)return;const auto& media=currentPhoto().video;
    video_->controls->place(storyLayout().header,storyLayout().content);
    video_->controls->setState({media.has_value(),media?media->silent:false,paused_||held_,inactive_||menu_||layer_,media&&video_->error});
}
void NativeStoriesPhotoViewer::syncVideo(){
    if(closed_){if(video_&&video_->player)video_->player->setPaused(true);return;}
    if(!video_){if(!currentPhoto().video)return;video_=std::make_unique<VideoState>();}
    if(video_->syncing)return;video_->syncing=true;
    const QPointer<NativeStoriesPhotoViewer> guard(this);const auto release=qScopeGuard([guard]{if(guard&&guard->video_)guard->video_->syncing=false;});
    if(video_->active!=currentPhoto().video){resetVideo();if(!guard)return;video_->active=currentPhoto().video;}
    if(!currentPhoto().video){syncMediaControls();return;}
    syncLoading();
    if(!video_->controls){
        video_->controls=std::make_unique<NativeStoryMediaControls>(this);
        video_->controls->toggleRequested=[guard]{if(guard&&!guard->closed_)guard->setPaused(!guard->paused_);};
        video_->controls->volumeChanged=[guard](qreal value){if(!guard||guard->closed_)return;if(guard->contextValid&&!guard->contextValid()){guard->close();return;}if(guard->video_&&guard->video_->player)guard->video_->player->setVolume(value);};
        video_->controls->tooltipShownChanged=[guard](bool shown){if(guard&&!guard->closed_){guard->tooltip_=shown;guard->syncVideo();}};
    }
    const auto asset=currentPhoto().video->cached;
    if(asset&&!video_->player&&!video_->error){
        const auto token=++video_->token;
        const auto accept=[guard,token]{
            if(!guard||guard->closed_||!guard->video_||guard->video_->token!=token||guard->video_->active!=guard->currentPhoto().video)return false;
            if(guard->contextValid&&!guard->contextValid()){guard->close();return false;}return true;
        };
        NativeCachedVideoPlayer::Callbacks callbacks;
        callbacks.frame=[guard,accept](QImage frame,qint64,qint64){if(!accept())return;guard->video_->frame=std::move(frame);guard->syncLoading();guard->update();};
        callbacks.position=[guard,accept](qint64 value){if(accept()){guard->video_->position=std::max<qint64>(0,value);guard->update();}};
        callbacks.duration=[guard,accept](qint64 value){if(accept()){guard->video_->duration=std::max<qint64>(0,value);guard->update();}};
        callbacks.waiting=[guard,accept](bool waiting){if(accept())guard->setVideoWaiting(waiting);};
        callbacks.finished=[guard,accept]{if(!accept())return;guard->video_->ended=true;if(guard->video_->duration>0)guard->video_->position=guard->video_->duration;guard->poll();};
        callbacks.error=[guard,accept](QString){
            if(!accept())return;++guard->video_->token;guard->video_->player.reset();guard->video_->frame={};guard->video_->position=0;guard->video_->error=true;guard->paused_=true;
            guard->refreshIdentity();guard->syncMediaControls();const auto callback=guard->playbackError;if(callback)callback();
        };
        video_->player=std::make_unique<NativeCachedVideoPlayer>(asset->content,asset->filename,this,std::move(callbacks),false,true,std::shared_ptr<std::atomic_bool>{},!currentPhoto().video->silent,video_->controls->volume());
    }
    if(video_->player)video_->player->setPaused(!playbackAllowed()||video_->ended);
    syncMediaControls();
    if(video_->ended&&playbackAllowed()&&!video_->advancePosted){
        video_->advancePosted=true;const auto token=video_->token;
        QTimer::singleShot(0,this,[guard,token]{
            if(!guard||guard->closed_||!guard->video_||guard->video_->token!=token)return;
            guard->video_->advancePosted=false;if(guard->contextValid&&!guard->contextValid()){guard->close();return;}
            if(guard->video_->ended&&guard->playbackAllowed())guard->step(1);
        });
    }
}
void NativeStoriesPhotoViewer::setBottomShadow(QImage shadow){bottomShadow_=std::move(shadow);update();}

void NativeStoriesPhotoViewer::setThumbnailPrepare(std::function<QImage(QImage)> prepare){thumbnailPrepare_=std::move(prepare);thumbnailKey_=0;preparedThumbnail_={};update();}
QRect NativeStoriesPhotoViewer::radialRect()const{const auto content=storyLayout().content;return QRect((width()-50)/2,content.y()+(content.height()-50)/2,50,50);}
NativeStoryRadialState NativeStoriesPhotoViewer::radialState()const{return radial_.state(layoutDirection()==Qt::RightToLeft,!animationAllowed||animationAllowed());}
NativeStoryVideoWaitingState NativeStoriesPhotoViewer::videoWaitingState()const{
    return currentPhoto().video&&video_?video_->waiting.state(clock_(),!animationAllowed||animationAllowed()):NativeStoryVideoWaitingState{};
}
void NativeStoriesPhotoViewer::setVideoWaiting(bool waiting){
    if(closed_)return;if(contextValid&&!contextValid()){close();return;}
    if(!currentPhoto().video||!video_||video_->error)return;
    video_->decoderWaiting=waiting;syncLoading();update(radialRect());
}
void NativeStoriesPhotoViewer::syncLoading(){
    const auto& photo=currentPhoto();if(radialId_!=photo.id){radial_.stop();radialId_=photo.id;}
    if(photo.video){
        radial_.stop();if(!video_)video_=std::make_unique<VideoState>();
        if(video_->error){video_->waiting.reset();video_->decoderWaiting=false;loading_timer_.stop();return;}
        const bool animate=!animationAllowed||animationAllowed();
        video_->waiting.setWaiting(video_->decoderWaiting||(!photo.video->cached&&photo.load==NativeStoryLoadState::Loading),clock_(),animate);
        if(video_->waiting.needsTicks(animate)&&isVisible()&&!closed_){if(!loading_timer_.isActive())loading_timer_.start();}else loading_timer_.stop();
        return;
    }
    const bool loading=!imageReady()&&photo.load==NativeStoryLoadState::Loading;const auto progress=imageReady()?1.:loading?photo.downloadProgress.value_or(0):0.;
    if(loading&&!radial_.state().active)radial_.start(progress,clock_());
    const bool animate=!animationAllowed||animationAllowed();if(radial_.state().active)radial_.update(progress,!loading,clock_()+350,animate);
    if(radial_.state().active&&animate&&isVisible()&&!closed_){if(!loading_timer_.isActive())loading_timer_.start();}else loading_timer_.stop();
}
void NativeStoriesPhotoViewer::pollLoading(){
    if(closed_){loading_timer_.stop();return;}if(contextValid&&!contextValid()){close();return;}
    if(currentPhoto().video){syncLoading();update(radialRect());return;}
    const auto before=radialState();syncLoading();const auto after=radialState();if(before.active!=after.active||before.opacity!=after.opacity||before.from!=after.from||before.length!=after.length)update(radialRect());
}

void NativeStoriesPhotoViewer::replacePhotos(std::vector<NativeStoryPhoto> photos){
    if(closed_)return;
    if(contextValid&&!contextValid()){close();return;}
    if(photos.empty()){close();return;}
    QSet<QString> ids;
    for(const auto& photo:photos){if(!validStoryPhoto(photo)||ids.contains(photo.id))return;ids.insert(photo.id);}
    const auto now=clock_();if(!currentPhoto().video&&playing())elapsed_+=std::max<qint64>(0,now-last_);last_=now;
    const auto old=currentPhoto();const auto found=std::find_if(photos.begin(),photos.end(),[&](const auto& photo){return photo.id==old.id;});
    const auto next=found==photos.end()?std::min(index_,int(photos.size())-1):int(found-photos.begin());
    const bool same=photos[next].id==old.id&&photos[next].video==old.video&&(old.video||photos[next].image==old.image);
    const bool completed=photos[next].id==old.id&&(old.video?(photos[next].video&&!old.video->cached&&photos[next].video->cached):(old.image.isNull()&&!photos[next].image.isNull()));
    if(!same)resetVideo();photos_=std::move(photos);index_=next;if(!same){elapsed_=0;if(!completed)paused_=false;}last_=clock_();refreshIdentity();syncVideo();if(selectionChanged)selectionChanged();
}

namespace {
NativeStoryLayout story_layout_for_size(QSize size, int top_notch, bool embedded) {
    size = size.expandedTo(QSize(embedded ? 1 : 480, 360));
    const auto topNotch = std::max(0, top_notch);
    constexpr int header=40,slider=15,outside=header+slider+4,field=72;
    NativeStoryLayout result;result.outsideHeader=size.height()>=12+outside+960+field;
    const auto top=topNotch+12+(result.outsideHeader?outside:0);
    const auto available=std::max(1,size.height()-top-field);
    const auto maxHeight=std::min(available,960),nowWidth=maxHeight*540/960;
    const auto side_skip = embedded ? std::min(24, size.width() - 1) : 290;
    const auto width = std::max(1, std::min(nowWidth, size.width() - side_skip));
    const auto height=width<nowWidth?width*960/540:maxHeight;
    result.content=QRect((size.width()-width)/2,top+(available-height)/2,width,height);
    const auto headerTop=result.outsideHeader?result.content.y()-outside:result.content.y()+slider;
    result.header=QRect(result.content.x(),headerTop,width,result.outsideHeader?outside:header);
    result.slider=QRect(result.content.x(),result.outsideHeader?headerTop+header:result.content.y(),width,slider);
    const auto controls = embedded
        ? std::min(std::max(width + 8, 280), size.width())
        : std::max(width + 8, 280);
    result.views=QRect((size.width()-controls)/2,result.content.y()+height-12,controls,field);
    return result;
}
}  // namespace

NativeStoryLayout NativeStoriesPhotoViewer::layoutFor(QSize size, int topNotch) {
    return story_layout_for_size(size, topNotch, false);
}

NativeStoryLayout NativeStoriesPhotoViewer::storyLayout() const {
    return story_layout_for_size(size(), 0, embedded_layout_);
}
QRect NativeStoriesPhotoViewer::headerInfoRect()const{
    const auto header=storyLayout().header;auto normal=font();normal.setPixelSize(13);normal.setWeight(QFont::Normal);auto bold=normal;bold.setWeight(QFont::DemiBold);
    const auto width=[](const QFont& f,const QString& s){return int(std::ceil(QFontMetricsF(f).horizontalAdvance(s)));};
    const auto right=header.width()-(currentPhoto().video?94:12);
    const auto available=right-50-width(normal,counterText())-width(normal," ");
    const auto name=std::max(0,std::min(available,width(bold,owner_name_)));
    const auto date=std::max(0,std::min(right-50,width(normal,timestamp(currentPhoto().posted,QDateTime::currentDateTime()))));
    return QRect(header.topLeft(),QSize(std::min(header.width(),50+std::max(name,date)),40));
}
QString NativeStoriesPhotoViewer::timestamp(QDateTime posted,QDateTime now){
    if(!posted.isValid()||!now.isValid())return {};
    const auto seconds=std::max<qint64>(0,posted.secsTo(now)),minutes=seconds/60,hours=seconds/3600;
    if(!minutes)return "just now";
    if(minutes<60)return QString::number(minutes)+(minutes==1?" minute ago":" minutes ago");
    if(hours<12)return QString::number(hours)+(hours==1?" hour ago":" hours ago");
    posted=posted.toLocalTime();now=now.toLocalTime();const auto time=QLocale().toString(posted.time(),QLocale::ShortFormat);
    if(posted.date()==now.date())return "today at "+time;
    if(posted.date().addDays(1)==now.date())return "yesterday at "+time;
    return QLocale().toString(posted.date(),QLocale::ShortFormat)+" at "+time;
}
const NativeStoryPhoto& NativeStoriesPhotoViewer::currentPhoto()const{return photos_[index_];}
qint64 NativeStoriesPhotoViewer::playback_position_ms() const {
    return currentPhoto().video ? (video_ ? video_->position : 0) : elapsed_;
}
double NativeStoriesPhotoViewer::progress()const{if(currentPhoto().video)return video_&&video_->duration>0?std::clamp(video_->position/double(video_->duration),0.,1.):0.;return std::clamp(elapsed_/double(duration),0.,1.);}
bool NativeStoriesPhotoViewer::playing()const{return imageReady()&&playbackAllowed()&&(!currentPhoto().video||(video_&&!video_->error&&!video_->ended));}
bool NativeStoriesPhotoViewer::playbackRunning()const{return timer_.isActive()&&playing();}
QString NativeStoriesPhotoViewer::counterText()const{return QString::fromUtf8(" • %1/%2").arg(index_+1).arg(photos_.size());}
void NativeStoriesPhotoViewer::set_embedded_layout(bool enabled) {
    embedded_layout_ = enabled;
    setMinimumWidth(enabled ? 0 : 480);
    updateGeometry();
    update();
    if (geometryChanged) {
        geometryChanged();
    }
}

void NativeStoriesPhotoViewer::set_owner_name(const QString& name) {
    owner_name_ = name.trimmed().isEmpty() ? QStringLiteral("My Story") : name;
    refreshIdentity();
}

void NativeStoriesPhotoViewer::refreshIdentity(){syncLoading();setAccessibleName(owner_name_+counterText());setAccessibleDescription(currentPhoto().video&&video_&&video_->error?QStringLiteral("Video playback is unavailable."):timestamp(currentPhoto().posted,QDateTime::currentDateTime()));update();}
void NativeStoriesPhotoViewer::poll(){
    if(closed_)return;
    if(contextValid&&!contextValid()){close();return;}
    if(currentPhoto().video){last_=clock_();syncVideo();if(!closed_)refreshIdentity();return;}
    const auto previous=elapsed_;const auto now=clock_();if(playing())elapsed_+=std::max<qint64>(0,now-last_);last_=now;
    pollLoading();if(closed_)return;
    if(elapsed_>=duration){step(1);return;}
    if(elapsed_!=previous||accessibleDescription()!=timestamp(currentPhoto().posted,QDateTime::currentDateTime()))refreshIdentity();
}
void NativeStoriesPhotoViewer::step(int delta){
    if(closed_)return;
    if(contextValid&&!contextValid()){close();return;}
    const QPointer<NativeStoriesPhotoViewer> guard(this);
    if (navigation_starting) {
        navigation_starting(delta);
    }
    if (!guard || closed_) {
        return;
    }
    if(delta>0&&index_+1>=int(photos_.size())){close();return;}
    resetVideo();index_=std::clamp(index_+(delta>0?1:delta<0?-1:0),0,int(photos_.size())-1);
    elapsed_=0;last_=clock_();paused_=false;refreshIdentity();syncVideo();syncMediaControls();if(selectionChanged)selectionChanged();
}
void NativeStoriesPhotoViewer::setPaused(bool paused){
    poll();if(closed_)return;
    if(!paused&&currentPhoto().video&&!currentPhoto().video->cached&&currentPhoto().load==NativeStoryLoadState::Stopped){
        paused_=true;last_=clock_();syncVideo();const auto callback=playbackError;if(callback)callback();return;
    }
    if(!paused&&currentPhoto().video&&video_&&video_->error)resetVideo();
    paused_=paused;last_=clock_();syncVideo();update();
}
void NativeStoriesPhotoViewer::setMenuPaused(bool paused){poll();if(!closed_){menu_=paused;last_=clock_();syncVideo();}}
void NativeStoriesPhotoViewer::setLayerPaused(bool paused){poll();if(!closed_){layer_=paused;last_=clock_();syncVideo();}}
void NativeStoriesPhotoViewer::setCaptionPaused(bool paused){poll();if(!closed_){caption_=paused;last_=clock_();syncVideo();}}
void NativeStoriesPhotoViewer::setContentFade(double opacity){const auto value=std::clamp(std::isfinite(opacity)?opacity:0.,0.,.6);if(contentFade_!=value){contentFade_=value;update(storyLayout().content);}}
void NativeStoriesPhotoViewer::setInactive(bool inactive){poll();if(!closed_){inactive_=inactive;last_=clock_();syncVideo();}}
void NativeStoriesPhotoViewer::showEvent(QShowEvent* event){QWidget::showEvent(event);if(!closed_){last_=clock_();timer_.start();pollLoading();syncVideo();}}
void NativeStoriesPhotoViewer::hideEvent(QHideEvent* event){
    const auto now=clock_();
    if(!currentPhoto().video&&!closed_&&imageReady()&&!paused_&&!held_&&!menu_&&!layer_&&!caption_&&!inactive_)elapsed_+=std::max<qint64>(0,now-last_);
    timer_.stop();loading_timer_.stop();last_=now;held_=false;if(video_){if(video_->player)video_->player->setPaused(true);if(video_->controls)video_->controls->hidePopups();}QWidget::hideEvent(event);
}
void NativeStoriesPhotoViewer::closeEvent(QCloseEvent* event){
    if(closed_){event->accept();return;}closed_=true;timer_.stop();loading_timer_.stop();held_=false;resetVideo();QWidget::closeEvent(event);if(closedRequested)closedRequested();
}
bool NativeStoriesPhotoViewer::event(QEvent* event){
    if(event->type()==QEvent::WindowDeactivate)setInactive(true);
    else if(event->type()==QEvent::WindowActivate)setInactive(false);
    const auto result=QWidget::event(event);if(event->type()==QEvent::DevicePixelRatioChange&&geometryChanged)geometryChanged();return result;
}
bool NativeStoriesPhotoViewer::eventFilter(QObject* watched,QEvent* event){
    if(event->type()==QEvent::KeyPress){auto* key=static_cast<QKeyEvent*>(event);if(key->matches(QKeySequence::Copy)||key->matches(QKeySequence::Save)||key->matches(QKeySequence::SaveAs)||key->key()==Qt::Key_Space||key->key()==Qt::Key_Escape||key->key()==Qt::Key_Left||key->key()==Qt::Key_Right){keyPressEvent(key);return true;}}
    return QWidget::eventFilter(watched,event);
}
void NativeStoriesPhotoViewer::resizeEvent(QResizeEvent* event){QWidget::resizeEvent(event);if(geometryChanged)geometryChanged();syncMediaControls();}
void NativeStoriesPhotoViewer::keyPressEvent(QKeyEvent* event){
    if(event->matches(QKeySequence::Copy)||event->key()==Qt::Key_Copy){if(copyRequested)copyRequested();event->accept();return;}
    if(event->matches(QKeySequence::Save)||event->matches(QKeySequence::SaveAs)){if(saveRequested)saveRequested();event->accept();return;}
    if(event->key()==Qt::Key_Escape){close();event->accept();return;}
    if(event->key()==Qt::Key_Space){if(!held_&&!event->isAutoRepeat())setPaused(!paused_);event->accept();return;}
    if(event->key()==Qt::Key_Left||event->key()==Qt::Key_Right){step(event->key()==Qt::Key_Left?-1:1);event->accept();return;}
    QWidget::keyPressEvent(event);
}
void NativeStoriesPhotoViewer::mousePressEvent(QMouseEvent* event){
    if(event->button()==Qt::LeftButton&&storyLayout().content.contains(event->position().toPoint())){poll();if(!closed_){held_=true;syncVideo();}event->accept();return;}
    QWidget::mousePressEvent(event);
}
void NativeStoriesPhotoViewer::mouseReleaseEvent(QMouseEvent* event){
    if(event->button()==Qt::LeftButton&&held_){poll();held_=false;last_=clock_();syncVideo();event->accept();return;}
    QWidget::mouseReleaseEvent(event);
}
void NativeStoriesPhotoViewer::contextMenuEvent(QContextMenuEvent* event){
    if(contextMenuRequested&&!closed_&&storyLayout().content.contains(event->pos())){setMenuPaused(true);if(!closed_)contextMenuRequested(event->globalPos());event->accept();return;}
    QWidget::contextMenuEvent(event);
}
void NativeStoriesPhotoViewer::paintEvent(QPaintEvent*){
    QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);painter.fillRect(rect(),QColor(34,34,34,235));
    const auto layout=storyLayout();QPainterPath clip;clip.addRoundedRect(QRectF(layout.content),8,8);painter.save();painter.setClipPath(clip);painter.fillRect(layout.content,Qt::black);
    // Renderer::StoryCropTextureRect: centered crop of the wider/taller axis.
    const auto& photo=currentPhoto();
    const auto frame=currentMediaFrame();
    if(frame.isNull()&&thumbnailKey_!=photo.thumbnail.cacheKey()){
        thumbnailKey_=photo.thumbnail.cacheKey();preparedThumbnail_=photo.thumbnail.isNull()?QImage():thumbnailPrepare_?thumbnailPrepare_(photo.thumbnail):photo.thumbnail;
    }
    const auto image=frame.isNull()?(photo.video&&video_&&video_->error?QImage():preparedThumbnail_):frame;
    if(!image.isNull()){
        const auto factor=std::max(layout.content.width()/double(image.width()),layout.content.height()/double(image.height()));const auto cropWidth=layout.content.width()/factor,cropHeight=layout.content.height()/factor;
        painter.setRenderHint(QPainter::SmoothPixmapTransform);painter.drawImage(QRectF(layout.content),image,QRectF((image.width()-cropWidth)/2.,(image.height()-cropHeight)/2.,cropWidth,cropHeight));
    }
    if(!bottomShadow_.isNull()){
        const auto height=qRound(bottomShadow_.height()/bottomShadow_.devicePixelRatio());
        painter.drawImage(QRect(layout.content.x(),layout.content.y()+layout.content.height()-height,layout.content.width(),height),bottomShadow_);
        if(!layout.outsideHeader)painter.drawImage(QRect(layout.content.x(),layout.content.y(),layout.content.width(),height),bottomShadow_.flipped(Qt::Vertical));
    }
    if(contentFade_>0)painter.fillRect(layout.content,QColor(0,0,0,qRound(contentFade_*255)));
    painter.restore();
    auto font=painter.font();font.setPixelSize(13);painter.setFont(font);painter.setPen(Qt::white);
    const QRect avatar(layout.header.topLeft()+QPoint(12,4),QSize(28,28));
    if(!avatar_.isNull()){painter.save();QPainterPath path;path.addEllipse(QRectF(avatar));painter.setClipPath(path);const auto scale=std::max(28./avatar_.width(),28./avatar_.height());const auto w=28/scale,h=28/scale;painter.drawImage(QRectF(avatar),avatar_,QRectF((avatar_.width()-w)/2,(avatar_.height()-h)/2,w,h));painter.restore();}
    // Header::show reserves the complete counter first. Only the name elides;
    // the child header, rather than a shortened counter rectangle, clips it.
    const auto counter=counterText();const auto counterWidth=int(std::ceil(QFontMetricsF(font).horizontalAdvance(counter)));
    const auto space=int(std::ceil(QFontMetricsF(font).horizontalAdvance(' ')));
    const auto headerRight=layout.header.width()-(photo.video?94:12);
    const auto nameAvailable=headerRight-50-counterWidth-space;
    painter.save();painter.setClipRect(layout.header);font.setWeight(QFont::DemiBold);painter.setFont(font);const auto left=layout.header.x()+50;
    const auto nameWidth=std::max(0,std::min(nameAvailable,int(std::ceil(QFontMetricsF(font).horizontalAdvance(owner_name_)))));
    if(nameAvailable>0)painter.drawText(QRect(left,layout.header.y(),nameWidth,20),Qt::AlignLeft|Qt::AlignVCenter,QFontMetricsF(font).elidedText(owner_name_,Qt::ElideRight,nameWidth));
    font.setWeight(QFont::Normal);painter.setFont(font);const auto counterLeft=left+(nameAvailable>0?nameWidth+space:0);
    painter.drawText(QRect(counterLeft,layout.header.y(),counterWidth,20),Qt::AlignLeft|Qt::AlignVCenter,counter);
    painter.setOpacity(.8);const auto date=timestamp(currentPhoto().posted,QDateTime::currentDateTime());const auto dateWidth=std::max(0,headerRight-50);
    painter.drawText(QRect(left,layout.header.y()+17,dateWidth,20),Qt::AlignLeft|Qt::AlignVCenter,QFontMetricsF(font).elidedText(date,Qt::ElideRight,dateWidth));painter.restore();
    const auto slider=layout.slider.adjusted(8,7,-8,-6);const auto count=std::clamp(int(photos_.size()),1,std::max(1,(slider.width()+4)/6));const auto one=(slider.width()-(count-1)*4)/double(count);painter.setPen(Qt::NoPen);painter.setBrush(Qt::white);
    for(int i=0;i<count;++i){const QRectF segment(slider.x()+i*(one+4),slider.y(),one,2);painter.setOpacity(i<index_?1.:.4);painter.drawRoundedRect(segment,1,1);if(i==index_){painter.setOpacity(1.);painter.drawRoundedRect(QRectF(segment.topLeft(),QSizeF(std::max(2.,one*progress()),2)),1,1);}}
    if(currentPhoto().views&&!property("storyRecentViewsManaged").toBool()){painter.setOpacity(1.);painter.setPen(Qt::white);const auto views=*currentPhoto().views;const auto text=views?QString::number(views)+(views==1?" view":" views"):QStringLiteral("No views yet");painter.drawText(layout.views,Qt::AlignCenter,text);}
    const auto waiting=videoWaitingState();
    if(currentPhoto().video)native_paint_story_video_waiting(painter,radialRect(),width(),waiting,layoutDirection()==Qt::RightToLeft,!animationAllowed||animationAllowed(),native_theme_color("radialBg",QColor(0,0,0,86)),native_theme_color("radialFg",Qt::white));
    const auto radial=radialState();if(!currentPhoto().video&&radial.active){
        painter.save();painter.setOpacity(radial.opacity);painter.setPen(Qt::NoPen);painter.setBrush(QColor(0,0,0,86));const auto outer=radialRect();painter.drawEllipse(outer);
        QPen pen(Qt::white);pen.setWidthF(3);pen.setCapStyle(Qt::RoundCap);painter.setPen(pen);painter.setBrush(Qt::NoBrush);painter.drawArc(QRectF(outer.marginsRemoved(QMargins(3,3,3,3))),radial.from,radial.length);painter.restore();
    }

}

} // namespace telegram_like::client::app_desktop
