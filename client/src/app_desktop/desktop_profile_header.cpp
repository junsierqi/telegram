#include "app_desktop/desktop_profile_header.h"
#include "app_desktop/desktop_animation_policy.h"

#include <QApplication>
#include <QEvent>
#include <QPainter>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QWheelEvent>
#include <QMouseEvent>
#include <algorithm>
#include <cmath>
#include <utility>

namespace telegram_like::client::app_desktop {
NativeStoriesPhotoGrid::NativeStoriesPhotoGrid(QWidget* parent):QWidget(parent){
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
    photos_=std::move(photos);openable_=openable.size()==photos_.size()?std::move(openable):std::vector<bool>(photos_.size(),false);pressed_=-1;setCursor(Qt::ArrowCursor);setAccessibleDescription(QString::number(photoCount())+" photo stories");refreshHeight();updateGeometry();update();
}
int NativeStoriesPhotoGrid::openableAt(QPoint point)const{
    if(!photoActivated)return -1;
    for(int i=0;i<photoCount();++i)if(openable_[i]&&photoRect(i).contains(point))return i;
    return -1;
}
void NativeStoriesPhotoGrid::mousePressEvent(QMouseEvent* event){
    if(event->button()==Qt::LeftButton){pressed_=openableAt(event->position().toPoint());if(pressed_>=0){event->accept();return;}}
    QWidget::mousePressEvent(event);
}
void NativeStoriesPhotoGrid::mouseReleaseEvent(QMouseEvent* event){
    const auto pressed=std::exchange(pressed_,-1);
    if(event->button()==Qt::LeftButton&&pressed>=0&&pressed==openableAt(event->position().toPoint())){event->accept();const auto callback=photoActivated;if(callback)callback(pressed);return;}
    QWidget::mouseReleaseEvent(event);
}
void NativeStoriesPhotoGrid::mouseMoveEvent(QMouseEvent* event){setCursor(openableAt(event->position().toPoint())>=0?Qt::PointingHandCursor:Qt::ArrowCursor);QWidget::mouseMoveEvent(event);}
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
