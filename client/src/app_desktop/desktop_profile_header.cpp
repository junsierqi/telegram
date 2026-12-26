#include "app_desktop/desktop_profile_header.h"
#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/desktop_assets.h"

#include <QApplication>
#include <QEvent>
#include <QPainter>
#include <QFontMetricsF>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QHideEvent>
#include <algorithm>
#include <cmath>
#include <utility>

namespace telegram_like::client::app_desktop {
struct NativeStoriesPhotoGrid::SelectionMotion {
    bool mode=false;std::vector<bool> selected,down;std::vector<double> progress,pression;std::vector<NativeVariantAnimation*> checks,presses;
    void clear(){for(auto* animation:checks)delete animation;for(auto* animation:presses)delete animation;checks.clear();presses.clear();selected.clear();down.clear();progress.clear();pression.clear();mode=false;}
    ~SelectionMotion(){clear();}
    void resize(NativeStoriesPhotoGrid* q,int count){clear();selected.resize(count);down.resize(count);progress.resize(count);pression.resize(count);for(int i=0;i<count;++i){auto* check=new NativeVariantAnimation(q);auto* press=new NativeVariantAnimation(q);check->setDuration(160);press->setDuration(160);QObject::connect(check,&QVariantAnimation::valueChanged,q,[this,q,i](const QVariant& value){progress[i]=value.toDouble();q->update();});QObject::connect(press,&QVariantAnimation::valueChanged,q,[this,q,i](const QVariant& value){pression[i]=value.toDouble();q->update();});checks.push_back(check);presses.push_back(press);}}
};
NativeStoriesPhotoGrid::~NativeStoriesPhotoGrid()=default;
void NativeStoriesPhotoGrid::setDecorations(std::vector<bool> hidden,std::vector<bool> pinned){hidden_=hidden.size()==photos_.size()?std::move(hidden):std::vector<bool>(photos_.size());pinned_=pinned.size()==photos_.size()?std::move(pinned):std::vector<bool>(photos_.size());update();}
void NativeStoriesPhotoGrid::setVideoDurations(std::vector<std::optional<qint64>> seconds){
    if(seconds.size()!=photos_.size())seconds.assign(photos_.size(),std::nullopt);
    for(auto& value:seconds)if(value&&*value<0)value.reset();
    video_durations_=std::move(seconds);update();
}
QString NativeStoriesPhotoGrid::videoDurationText(int index)const{
    if(index<0||index>=int(video_durations_.size())||!video_durations_[index])return {};
    const auto seconds=*video_durations_[index],hours=seconds/3600;
    return (hours?QString::number(hours)+':':QString())+QString::number(seconds%3600/60).rightJustified(2,'0')+':'+QString::number(seconds%60).rightJustified(2,'0');
}
QRect NativeStoriesPhotoGrid::videoBadgeRect(int index)const{
    const auto text=videoDurationText(index);if(text.isEmpty()||selected(index)||selecting())return {};
    const auto target=photoRect(index);QFont normal("Open Sans");normal.setPixelSize(13);
    const QFontMetrics metrics(normal);const auto icon=desktop_assets::native_mask_image("story_grid_video_play",1,Qt::white);
    const int fullWidth=icon.width()+18+int(std::ceil(QFontMetricsF(normal).horizontalAdvance(text))),width=fullWidth<=target.width()-6?fullWidth:icon.width()+12;
    QRect result(target.left()+3,target.bottom()+1-3-metrics.height(),width,metrics.height());
    if(isRightToLeft())result.moveLeft(target.right()+1-3-width);
    return result;
}
bool NativeStoriesPhotoGrid::selected(int index)const{return index>=0&&index<int(selection_->selected.size())&&selection_->selected[index];}
bool NativeStoriesPhotoGrid::selecting()const{return selection_->mode;}
void NativeStoriesPhotoGrid::setSelection(std::vector<bool> selected,bool selecting,bool animated){if(selected.size()!=photos_.size())selected.assign(photos_.size(),false);if(selection_->selected.size()!=photos_.size())selection_->resize(this,photoCount());selection_->mode=selecting;for(int i=0;i<photoCount();++i){auto* animation=selection_->checks[i];const bool changed=selected[i]!=selection_->selected[i];selection_->selected[i]=selected[i];if(changed){animation->stop();animation->setStartValue(selected[i]?0.:1.);animation->setEndValue(selected[i]?1.:0.);if(animated&&isVisible())animation->start();else{animation->setCurrentTime(animation->duration());selection_->progress[i]=selected[i]?1.:0.;}}else if(!animated){animation->stop();selection_->progress[i]=selected[i]?1.:0.;}}update();}
void NativeStoriesPhotoGrid::setPressed(int index,bool pressed){if(index<0||index>=int(selection_->presses.size())||selection_->down[index]==pressed)return;selection_->down[index]=pressed;auto* animation=selection_->presses[index];animation->stop();animation->setStartValue(pressed?0.:1.);animation->setEndValue(pressed?1.:0.);animation->start();}

NativeStoriesPhotoGrid::NativeStoriesPhotoGrid(QWidget* parent):QWidget(parent),selection_(std::make_unique<SelectionMotion>()){
    auto policy=sizePolicy();policy.setHeightForWidth(true);policy.setHorizontalPolicy(QSizePolicy::Expanding);policy.setVerticalPolicy(QSizePolicy::Fixed);setSizePolicy(policy);
    setFocusPolicy(Qt::NoFocus);setMouseTracking(true);setAccessibleName("Profile stories");refreshHeight();
}
NativeStoriesPhotoGrid::Geometry NativeStoriesPhotoGrid::geometryForWidth(int width){
    const auto available=std::max(1,width-6+2);
    const auto columns=std::max(1,available/(82+2));
    const auto cell=std::max(1,available/columns-2);
    const auto photo=std::min(cell,180);
    return {columns,cell,photo,int(std::round(photo*1.46)),(width-(cell+2)*columns+2)/2};
}
void NativeStoriesPhotoGrid::setPhotos(std::vector<QImage> photos,std::vector<bool> openable){
    cancelRange();selection_->clear();photos_=std::move(photos);video_durations_.assign(photos_.size(),std::nullopt);hidden_.assign(photos_.size(),false);pinned_.assign(photos_.size(),false);openable_=openable.size()==photos_.size()?std::move(openable):std::vector<bool>(photos_.size(),false);pressed_=-1;focused_=std::min(focused_,photoCount()-1);setCursor(Qt::ArrowCursor);setAccessibleDescription(QString::number(photoCount())+" stories");refreshHeight();updateGeometry();update();
}
void NativeStoriesPhotoGrid::setSelectionInteractionEnabled(bool enabled){if(!enabled)cancelRange();selection_interaction_=enabled;setFocusPolicy(enabled?Qt::StrongFocus:Qt::NoFocus);}
void NativeStoriesPhotoGrid::setPhoto(int index, QImage photo) {
    if (index < 0 || index >= photoCount() || photo.isNull()) {
        return;
    }
    photos_[index] = std::move(photo);
    update(photoRect(index));
}
int NativeStoriesPhotoGrid::photoAt(QPoint point)const{for(int i=0;i<photoCount();++i)if(photoRect(i).contains(point))return i;return -1;}
int NativeStoriesPhotoGrid::openableAt(QPoint point)const{
    if(!photoActivated)return -1;
    for(int i=0;i<photoCount();++i)if((openable_[i]||(selection_interaction_&&selection_->mode))&&photoRect(i).contains(point))return i;
    return -1;
}
void NativeStoriesPhotoGrid::mousePressEvent(QMouseEvent* event){
    if(event->button()==Qt::LeftButton){cancelRange();press_position_=event->position().toPoint();pressed_=selection_interaction_?photoAt(press_position_):openableAt(press_position_);if(pressed_>=0){focused_=range_to_=pressed_;range_value_=!selected(pressed_);setPressed(pressed_,true);event->accept();return;}}
    QWidget::mousePressEvent(event);
}
void NativeStoriesPhotoGrid::mouseReleaseEvent(QMouseEvent* event){
    if(event->button()==Qt::LeftButton&&range_dragging_){const int from=std::exchange(pressed_,-1),to=range_to_;range_dragging_=false;setPressed(from,false);const auto callback=selectionRangeChanged;event->accept();if(callback)callback(from,to,range_value_,NativeStoryGridRangePhase::Commit);return;}
    const auto pressed=std::exchange(pressed_,-1);setPressed(pressed,false);
    if(event->button()==Qt::LeftButton&&pressed>=0&&pressed==openableAt(event->position().toPoint())){event->accept();const auto callback=photoActivated;if(callback)callback(pressed);return;}
    QWidget::mouseReleaseEvent(event);
}
void NativeStoriesPhotoGrid::mouseMoveEvent(QMouseEvent* event){
    const auto point=event->position().toPoint();const int over=openableAt(point);setCursor(over>=0?Qt::PointingHandCursor:Qt::ArrowCursor);if(pressed_>=0)setPressed(pressed_,over==pressed_);
    if(selection_interaction_&&selectionRangeChanged&&pressed_>=0&&(event->buttons()&Qt::LeftButton)&&(range_dragging_||(point-press_position_).manhattanLength()>=QApplication::startDragDistance())){const int to=photoAt(point);if(to>=0){range_dragging_=true;range_to_=to;const auto callback=selectionRangeChanged;event->accept();callback(pressed_,to,range_value_,NativeStoryGridRangePhase::Preview);return;}}
    QWidget::mouseMoveEvent(event);
}
void NativeStoriesPhotoGrid::cancelRange(){if(range_dragging_){range_dragging_=false;const auto callback=selectionRangeChanged;if(callback)callback(pressed_,range_to_,range_value_,NativeStoryGridRangePhase::Cancel);}const int pressed=std::exchange(pressed_,-1);setPressed(pressed,false);}
void NativeStoriesPhotoGrid::contextMenuEvent(QContextMenuEvent* event){cancelRange();const int index=event->reason()==QContextMenuEvent::Keyboard?(focused_>=0?focused_:photoCount()?0:-1):photoAt(event->pos());if(index>=0&&contextMenuRequested){focused_=index;event->accept();const auto callback=contextMenuRequested;callback(index,event->reason()==QContextMenuEvent::Keyboard?mapToGlobal(photoRect(index).center()):event->globalPos());return;}QWidget::contextMenuEvent(event);}
void NativeStoriesPhotoGrid::keyPressEvent(QKeyEvent* event){
    if(selection_interaction_){if(event->key()==Qt::Key_Escape){cancelRange();const auto callback=selectionCancelled;event->accept();if(callback)callback();return;}if(event->key()==Qt::Key_Menu||(event->key()==Qt::Key_F10&&event->modifiers()==Qt::ShiftModifier)){QContextMenuEvent menu(QContextMenuEvent::Keyboard,QPoint());contextMenuEvent(&menu);event->accept();return;}if(photoCount()){if(focused_<0)focused_=0;const int columns=geometryForWidth(width()).columns;int step=event->key()==Qt::Key_Left?(isRightToLeft()?1:-1):event->key()==Qt::Key_Right?(isRightToLeft()?-1:1):event->key()==Qt::Key_Up?-columns:event->key()==Qt::Key_Down?columns:0;if(step){focused_=std::clamp(focused_+step,0,photoCount()-1);event->accept();return;}if(event->key()==Qt::Key_Space||event->key()==Qt::Key_Return||event->key()==Qt::Key_Enter){if(photoActivated&&(selection_->mode||openable_[focused_])){const auto callback=photoActivated;event->accept();callback(focused_);return;}}}}
    QWidget::keyPressEvent(event);
}
void NativeStoriesPhotoGrid::hideEvent(QHideEvent* event){cancelRange();QWidget::hideEvent(event);}
int NativeStoriesPhotoGrid::heightForWidth(int width)const{
    if(photos_.empty())return 0;
    const auto g=geometryForWidth(width);const auto rows=(photoCount()+g.columns-1)/g.columns;
    return 10+rows*(g.height+2);
}
QSize NativeStoriesPhotoGrid::sizeHint()const{return {392,heightForWidth(392)};}
QRect NativeStoriesPhotoGrid::photoRect(int index)const{
    if(index<0||index>=photoCount())return {};
    const auto g=geometryForWidth(width());
    return {g.left+(index%g.columns)*(g.cell+2),8+(index/g.columns)*(g.height+2),g.width,g.height};
}
void NativeStoriesPhotoGrid::refreshHeight(){setFixedHeight(heightForWidth(width()));}
void NativeStoriesPhotoGrid::resizeEvent(QResizeEvent* event){QWidget::resizeEvent(event);refreshHeight();}
void NativeStoriesPhotoGrid::paintEvent(QPaintEvent*){
    QPainter painter(this);painter.setRenderHint(QPainter::SmoothPixmapTransform);
    for(int i=0;i<photoCount();++i){
        const auto target=photoRect(i);if(!target.intersects(rect()))continue;
        const auto& image=photos_[i];if(image.isNull())continue;
        const auto factor=std::max(target.width()/double(image.width()),target.height()/double(image.height()));
        const auto w=target.width()/factor,h=target.height()/factor;
        painter.drawImage(QRectF(target),image,QRectF((image.width()-w)/2.,(image.height()-h)/2.,w,h));
        const auto dpr=devicePixelRatioF();const int scale=std::clamp(int(std::ceil(dpr)),1,3);
        if(hidden_[i]){
            QImage frame(QSize(target.size())*dpr,QImage::Format_ARGB32_Premultiplied);frame.setDevicePixelRatio(dpr);frame.fill(Qt::transparent);{QPainter p(&frame);p.setRenderHint(QPainter::SmoothPixmapTransform);p.drawImage(QRectF(QPointF(),QSizeF(target.size())),image,QRectF((image.width()-w)/2.,(image.height()-h)/2.,w,h));}
            const int sw=std::min(frame.width(),qRound(28*dpr)),sh=std::min(frame.height(),qRound(28*dpr)),sx=(frame.width()-sw)/2,sy=(frame.height()-sh)/2;quint64 r=0,g=0,b=0,a=0;for(int y=sy;y<sy+sh;++y){const auto* line=reinterpret_cast<const QRgb*>(frame.constScanLine(y));for(int x=sx;x<sx+sw;++x){r+=qRed(line[x]);g+=qGreen(line[x]);b+=qBlue(line[x]);a+=qAlpha(line[x]);}}
            const auto gray=native_theme_color("windowSubTextFg",Qt::gray);const QColor average=a?QColor(int(r*255/a),int(g*255/a),int(b*255/a)):gray;const int bOpacity=std::clamp(qRound(255*.3),0,255)+1,aOpacity=256-bOpacity;const QColor color((average.red()*aOpacity+gray.red()*bOpacity)>>8,(average.green()*aOpacity+gray.green()*bOpacity)>>8,(average.blue()*aOpacity+gray.blue()*bOpacity)>>8,(average.alpha()*aOpacity+gray.alpha()*bOpacity)>>8);
            QImage badge(QSize(28,28)*dpr,QImage::Format_ARGB32_Premultiplied);badge.setDevicePixelRatio(dpr);badge.fill(color);QImage mask(badge.size(),badge.format());mask.fill(Qt::transparent);{QPainter p(&mask);p.setRenderHint(QPainter::Antialiasing);p.setBrush(Qt::white);p.setPen(Qt::NoPen);p.drawEllipse(mask.rect());}{QPainter p(&badge);p.setCompositionMode(QPainter::CompositionMode_DestinationIn);p.drawImage(QRectF(0,0,badge.width()/dpr,badge.height()/dpr),mask);}
            const QPoint top(target.x()+(target.width()-28)/2,target.y()+(target.height()-28)/2);painter.drawImage(top,badge);auto icon=desktop_assets::native_mask_image("story_grid_hidden",scale,native_theme_color("premiumButtonFg",Qt::white));icon.setDevicePixelRatio(scale);painter.drawImage(QPoint(isRightToLeft()?target.x()+target.width()-(top.x()-target.x())-28+4:top.x()+4,top.y()+4),icon);
        }
        if(selected(i))painter.fillRect(target,native_theme_color("overviewPhotoSelectOverlay",QColor(64,172,227,51)));
        if(pinned_[i]){for(const auto& key:{QStringLiteral("story_grid_pinned_shadow"),QStringLiteral("story_grid_pinned")}){auto icon=desktop_assets::native_mask_image(key,scale,native_theme_color(key.endsWith("shadow")?"windowShadowFg":selected(i)?"historyFileThumbIconFgSelected":"historyFileThumbIconFg",key.endsWith("shadow")?QColor(0,0,0,80):QColor(Qt::white)));icon.setDevicePixelRatio(scale);painter.drawImage(QPoint(isRightToLeft()?target.left():target.right()+1-icon.width()/scale,target.top()),icon);}}
        if(const auto badge=videoBadgeRect(i);!badge.isEmpty()){
            painter.save();painter.setClipRect(target);painter.setRenderHint(QPainter::Antialiasing);painter.setPen(Qt::NoPen);painter.setBrush(native_theme_color("msgDateImgBg",QColor(0,0,0,140)));painter.drawRoundedRect(badge,4,4);
            QFont font("Open Sans");font.setPixelSize(13);painter.setFont(font);painter.setPen(native_theme_color("msgDateImgFg",Qt::white));
            auto icon=desktop_assets::native_mask_image("story_grid_video_play",scale,native_theme_color("historyFileThumbIconFg",Qt::white));icon.setDevicePixelRatio(scale);
            const int iw=icon.width()/scale,ih=icon.height()/scale,iconX=isRightToLeft()?badge.right()+1-6-iw:badge.left()+6;
            painter.drawImage(QPoint(iconX,badge.top()+(badge.height()-ih)/2),icon);
            if(badge.width()>iw+12){const QRect text(isRightToLeft()?badge.left()+6:badge.left()+12+iw,badge.top(),badge.width()-18-iw,badge.height());painter.drawText(text,Qt::AlignVCenter|(isRightToLeft()?Qt::AlignRight:Qt::AlignLeft),videoDurationText(i));}
            painter.restore();
        }
        if(selection_->mode||selected(i)){const auto progress=i<int(selection_->progress.size())?selection_->progress[i]:0.,pressed=i<int(selection_->pression.size())?selection_->pression[i]:0.;paint_native_story_overview_check(painter,QPoint(target.right()+1-34,target.bottom()+1-34),progress,selection_->mode,pressed);}

    }
}

namespace {
// anim::interpolate uses base::SafeRound(a + (b-a)*ratio).
int interpolate(int a,int b,double ratio){return int(std::round(a+double(b-a)*ratio));}
}
namespace profile_header {
double progress(int height){return std::clamp((height-minimumHeight)/double(maximumHeight-minimumHeight),0.,1.);}
QRect userpicGeometry(int width,int height){
    const auto p=progress(height);const auto size=interpolate(20,80,p);
    return QRect((width-size)/2,interpolate(-20,24,p),size,size);
}
int wheelTarget(int current,int maximum,int delta,int single){
    // CountSnapAnchors(max184 < base236): first181, second180.
    constexpr int step1=181,step2=180;
    const auto diff=delta>0?-single:single;const auto plain=current+diff;
    const auto anchor=diff>0?(current==0?step1:current==step1?step2:plain)
        :(plain<step1?0:plain<step2?step1:plain);
    return std::clamp(anchor,0,maximum);
}
}

void NativeProfileHeaderLabel::paintEvent(QPaintEvent* event){
    if(hasSelectedText()||fontMetrics().horizontalAdvance(text())<=contentsRect().width()){
        QLabel::paintEvent(event);return;
    }
    QPainter painter(this);painter.setFont(font());painter.setPen(palette().color(QPalette::WindowText));
    painter.drawText(contentsRect(),alignment()|Qt::TextSingleLine,fontMetrics().elidedText(text(),Qt::ElideRight,contentsRect().width()));
}

struct NativeProfileHeader::Impl {
    Impl(NativeProfileHeader* owner,QScrollArea* scroll,Controls controls,std::function<void(int)> overlay)
    :owner(owner),scroll(scroll),cover(controls.cover),avatar(controls.avatar),title(controls.title),status(controls.status),back(controls.back),edit(controls.edit),close(controls.close),overlayTop(std::move(overlay)),motion(owner){
        motion.setObjectName("profileHeaderScrollAnimation");motion.setDuration(260);motion.setEasingCurve(QEasingCurve::OutQuint);
        QObject::connect(&motion,&QVariantAnimation::valueChanged,owner,[this](const QVariant& value){
            if(!this->scroll)return;applying=true;this->scroll->verticalScrollBar()->setValue(int(std::round(value.toDouble())));lastApplied=this->scroll->verticalScrollBar()->value();applying=false;
        });
    }
    void apply(){
        if(!scroll||!cover||!avatar||!title||!status)return;
        const auto width=scroll->width();const auto height=std::clamp(profile_header::maximumHeight-scroll->verticalScrollBar()->value(),profile_header::minimumHeight,profile_header::maximumHeight);
        cover->setGeometry(scroll->x(),scroll->y(),width,height);cover->raise();
        const auto p=profile_header::progress(height);avatar->setGeometry(profile_header::userpicGeometry(width,height));
        for(auto* child:avatar->findChildren<QWidget*>(QString(),Qt::FindDirectChildrenOnly))child->setGeometry(avatar->rect());
        const auto leading=back&&!back->isHidden()?back->width():16;
        const auto right=(edit&&!edit->isHidden()?edit->width():0)+(close&&!close->isHidden()?close->width():0);
        const auto padding=interpolate(leading,48,p),reserved=interpolate(0,right,1.-p);
        const auto titleWidth=std::min(title->fontMetrics().horizontalAdvance(title->text()),std::max(0,width-padding-reserved));
        title->setAlignment(Qt::AlignLeft|Qt::AlignVCenter);title->setGeometry(interpolate(leading,(width-titleWidth)/2,p),interpolate(8,113,p),titleWidth,20);
        const auto statusWidth=std::min(status->fontMetrics().horizontalAdvance(status->text()),std::max(0,width-padding-reserved));
        status->setAlignment(Qt::AlignLeft|Qt::AlignVCenter);status->setGeometry(interpolate(leading,(width-statusWidth)/2,p),interpolate(28,134,p),statusWidth,20);
        if(close)close->move(width-close->width(),0);
        if(edit)edit->move(width-(close?close->width():0)-edit->width(),0);
        if(overlayTop)overlayTop(height);
    }
    NativeProfileHeader* owner;QPointer<QScrollArea> scroll;QPointer<QWidget> cover;
    QPointer<QLabel> avatar,title,status;QPointer<QWidget> back,edit,close;
    std::function<void(int)> overlayTop;NativeVariantAnimation motion;
    bool applying=false;int lastApplied=-1,target=0;
};

NativeProfileHeader::NativeProfileHeader(QScrollArea* scroll,Controls controls,std::function<void(int)> overlayTop,QObject* parent)
:QObject(parent),impl_(std::make_unique<Impl>(this,scroll,controls,std::move(overlayTop))){
    setObjectName("profileHeaderController");
    scroll->installEventFilter(this);scroll->viewport()->installEventFilter(this);controls.cover->installEventFilter(this);
    controls.title->installEventFilter(this);controls.status->installEventFilter(this);
    controls.avatar->setScaledContents(true);
    QObject::connect(scroll->verticalScrollBar(),&QScrollBar::valueChanged,this,[this](int value){
        auto& i=*impl_;if(i.motion.state()==QAbstractAnimation::Running&&!i.applying&&value!=i.lastApplied)i.motion.stop();i.apply();
    });
    QObject::connect(scroll->verticalScrollBar(),&QScrollBar::rangeChanged,this,[this]{impl_->motion.stop();impl_->apply();});
    refresh();
}
NativeProfileHeader::~NativeProfileHeader()=default;
void NativeProfileHeader::refresh(){impl_->apply();}
bool NativeProfileHeader::eventFilter(QObject* watched,QEvent* event){
    auto& i=*impl_;if(!i.scroll||!i.cover)return false;
    if(event->type()==QEvent::Wheel&&(watched==i.cover||watched==i.scroll->viewport())){
        auto* wheel=static_cast<QWheelEvent*>(event);const auto delta=wheel->angleDelta().y();
        if(std::abs(delta)==120&&wheel->phase()==Qt::NoScrollPhase){
            const auto* bar=i.scroll->verticalScrollBar();const auto base=i.motion.state()==QAbstractAnimation::Running?i.target:bar->value();
            i.target=profile_header::wheelTarget(base,bar->maximum(),delta,bar->singleStep()*QApplication::wheelScrollLines());
            i.motion.stop();i.motion.setStartValue(double(bar->value()));i.motion.setEndValue(double(i.target));i.lastApplied=-1;i.motion.start();wheel->accept();return true;
        }
        i.motion.stop();
        // QScrollBar's wheel handler consumes angle deltas; preserve the source
        // scroll area's pixel-delta path for touchpads, including over the cover.
        if(!wheel->pixelDelta().isNull()){
            auto* bar=i.scroll->verticalScrollBar();bar->setValue(bar->value()-wheel->pixelDelta().y());wheel->accept();return true;
        }
        if(watched==i.cover){
            const auto local=i.scroll->viewport()->mapFromGlobal(wheel->globalPosition().toPoint());
            QWheelEvent forwarded(local,wheel->globalPosition(),wheel->pixelDelta(),wheel->angleDelta(),wheel->buttons(),wheel->modifiers(),wheel->phase(),wheel->inverted(),wheel->source());
            QCoreApplication::sendEvent(i.scroll->viewport(),&forwarded);wheel->setAccepted(forwarded.isAccepted());return true;
        }
    }
    if(event->type()==QEvent::Resize||event->type()==QEvent::Show||event->type()==QEvent::FontChange||event->type()==QEvent::StyleChange||event->type()==QEvent::LayoutRequest)i.apply();
    return QObject::eventFilter(watched,event);
}

} // namespace telegram_like::client::app_desktop
