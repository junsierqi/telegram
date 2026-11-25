#include "app_desktop/desktop_stories_viewer.h"

#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSet>
#include <QResizeEvent>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
constexpr qint64 duration=5000;
qint64 monotonicNow(){return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}

bool validStoryPhoto(const NativeStoryPhoto& photo){
    const bool phase=photo.load==NativeStoryLoadState::Ready||photo.load==NativeStoryLoadState::Loading||photo.load==NativeStoryLoadState::Stopped;
    return phase&&!photo.id.isEmpty()&&photo.posted.isValid()&&(!photo.views||*photo.views>=0)
        &&(!photo.image.isNull()||photo.load!=NativeStoryLoadState::Ready)
        &&(!photo.downloadProgress||(std::isfinite(*photo.downloadProgress)&&*photo.downloadProgress>=0&&*photo.downloadProgress<=1));
}
void checkProgress(double value){if(!std::isfinite(value)||value<0||value>1)throw std::invalid_argument("Invalid photo download progress");}
}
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
NativeStoriesPhotoViewer::~NativeStoriesPhotoViewer(){timer_.stop();loading_timer_.stop();if(destructionCleanup)destructionCleanup();}
void NativeStoriesPhotoViewer::setBottomShadow(QImage shadow){bottomShadow_=std::move(shadow);update();}

void NativeStoriesPhotoViewer::setThumbnailPrepare(std::function<QImage(QImage)> prepare){thumbnailPrepare_=std::move(prepare);thumbnailKey_=0;preparedThumbnail_={};update();}
QRect NativeStoriesPhotoViewer::radialRect()const{const auto content=storyLayout().content;return QRect((width()-50)/2,content.y()+(content.height()-50)/2,50,50);}
NativeStoryRadialState NativeStoriesPhotoViewer::radialState()const{return radial_.state(layoutDirection()==Qt::RightToLeft,!animationAllowed||animationAllowed());}
void NativeStoriesPhotoViewer::syncLoading(){
    const auto& photo=currentPhoto();if(radialId_!=photo.id){radial_.stop();radialId_=photo.id;}
    const bool loading=!imageReady()&&photo.load==NativeStoryLoadState::Loading;const auto progress=imageReady()?1.:loading?photo.downloadProgress.value_or(0):0.;
    if(loading&&!radial_.state().active)radial_.start(progress,clock_());
    const bool animate=!animationAllowed||animationAllowed();if(radial_.state().active)radial_.update(progress,!loading,clock_()+350,animate);
    if(radial_.state().active&&animate&&isVisible()&&!closed_){if(!loading_timer_.isActive())loading_timer_.start();}else loading_timer_.stop();
}
void NativeStoriesPhotoViewer::pollLoading(){
    if(closed_){loading_timer_.stop();return;}if(contextValid&&!contextValid()){close();return;}
    const auto before=radialState();syncLoading();const auto after=radialState();if(before.active!=after.active||before.opacity!=after.opacity||before.from!=after.from||before.length!=after.length)update(radialRect());
}

void NativeStoriesPhotoViewer::replacePhotos(std::vector<NativeStoryPhoto> photos){
    if(closed_)return;
    if(contextValid&&!contextValid()){close();return;}
    if(photos.empty()){close();return;}
    QSet<QString> ids;
    for(const auto& photo:photos){if(!validStoryPhoto(photo)||ids.contains(photo.id))return;ids.insert(photo.id);}
    const auto now=clock_();if(playing())elapsed_+=std::max<qint64>(0,now-last_);last_=now;
    const auto old=currentPhoto();const auto found=std::find_if(photos.begin(),photos.end(),[&](const auto& photo){return photo.id==old.id;});
    const auto next=found==photos.end()?std::min(index_,int(photos.size())-1):int(found-photos.begin());
    const bool same=photos[next].id==old.id&&photos[next].image==old.image;
    const bool completed=photos[next].id==old.id&&old.image.isNull()&&!photos[next].image.isNull();
    photos_=std::move(photos);index_=next;if(!same){elapsed_=0;if(!completed)paused_=false;}last_=clock_();refreshIdentity();if(selectionChanged)selectionChanged();
}

NativeStoryLayout NativeStoriesPhotoViewer::layoutFor(QSize size,int topNotch){
    size=size.expandedTo(QSize(480,360));topNotch=std::max(0,topNotch);
    constexpr int header=40,slider=15,outside=header+slider+4,field=72;
    NativeStoryLayout result;result.outsideHeader=size.height()>=12+outside+960+field;
    const auto top=topNotch+12+(result.outsideHeader?outside:0);
    const auto available=std::max(1,size.height()-top-field);
    const auto maxHeight=std::min(available,960),nowWidth=maxHeight*540/960;
    const auto width=std::max(1,std::min(nowWidth,size.width()-290));
    const auto height=width<nowWidth?width*960/540:maxHeight;
    result.content=QRect((size.width()-width)/2,top+(available-height)/2,width,height);
    const auto headerTop=result.outsideHeader?result.content.y()-outside:result.content.y()+slider;
    result.header=QRect(result.content.x(),headerTop,width,result.outsideHeader?outside:header);
    result.slider=QRect(result.content.x(),result.outsideHeader?headerTop+header:result.content.y(),width,slider);
    const auto controls=std::max(width+8,280);
    result.views=QRect((size.width()-controls)/2,result.content.y()+height-12,controls,field);
    return result;
}
NativeStoryLayout NativeStoriesPhotoViewer::storyLayout()const{return layoutFor(size());}
QRect NativeStoriesPhotoViewer::headerInfoRect()const{
    const auto header=storyLayout().header;auto normal=font();normal.setPixelSize(13);normal.setWeight(QFont::Normal);auto bold=normal;bold.setWeight(QFont::DemiBold);
    const auto width=[](const QFont& f,const QString& s){return int(std::ceil(QFontMetricsF(f).horizontalAdvance(s)));};
    const auto available=header.width()-62-width(normal,counterText())-width(normal," ");
    const auto name=std::max(0,std::min(available,width(bold,"My Story")));
    const auto date=std::max(0,std::min(header.width()-62,width(normal,timestamp(currentPhoto().posted,QDateTime::currentDateTime()))));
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
double NativeStoriesPhotoViewer::progress()const{return std::clamp(elapsed_/double(duration),0.,1.);}
bool NativeStoriesPhotoViewer::playing()const{return imageReady()&&isVisible()&&!closed_&&!paused_&&!held_&&!menu_&&!layer_&&!caption_&&!inactive_;}
bool NativeStoriesPhotoViewer::playbackRunning()const{return timer_.isActive()&&playing();}
QString NativeStoriesPhotoViewer::counterText()const{return QString::fromUtf8(" • %1/%2").arg(index_+1).arg(photos_.size());}
void NativeStoriesPhotoViewer::refreshIdentity(){syncLoading();setAccessibleName("My Story"+counterText());setAccessibleDescription(timestamp(currentPhoto().posted,QDateTime::currentDateTime()));update();}
void NativeStoriesPhotoViewer::poll(){
    if(closed_)return;
    if(contextValid&&!contextValid()){close();return;}
    const auto previous=elapsed_;const auto now=clock_();if(playing())elapsed_+=std::max<qint64>(0,now-last_);last_=now;
    pollLoading();if(closed_)return;
    if(elapsed_>=duration){step(1);return;}
    if(elapsed_!=previous||accessibleDescription()!=timestamp(currentPhoto().posted,QDateTime::currentDateTime()))refreshIdentity();
}
void NativeStoriesPhotoViewer::step(int delta){
    if(closed_)return;
    if(contextValid&&!contextValid()){close();return;}
    if(delta>0&&index_+1>=int(photos_.size())){close();return;}
    index_=std::clamp(index_+(delta>0?1:delta<0?-1:0),0,int(photos_.size())-1);
    elapsed_=0;last_=clock_();paused_=false;refreshIdentity();if(selectionChanged)selectionChanged();
}
void NativeStoriesPhotoViewer::setPaused(bool paused){poll();if(!closed_){paused_=paused;last_=clock_();update();}}
void NativeStoriesPhotoViewer::setMenuPaused(bool paused){poll();if(!closed_){menu_=paused;last_=clock_();}}
void NativeStoriesPhotoViewer::setLayerPaused(bool paused){poll();if(!closed_){layer_=paused;last_=clock_();}}
void NativeStoriesPhotoViewer::setCaptionPaused(bool paused){poll();if(!closed_){caption_=paused;last_=clock_();}}
void NativeStoriesPhotoViewer::setContentFade(double opacity){const auto value=std::clamp(std::isfinite(opacity)?opacity:0.,0.,.6);if(contentFade_!=value){contentFade_=value;update(storyLayout().content);}}
void NativeStoriesPhotoViewer::setInactive(bool inactive){poll();if(!closed_){inactive_=inactive;last_=clock_();}}
void NativeStoriesPhotoViewer::showEvent(QShowEvent* event){QWidget::showEvent(event);if(!closed_){last_=clock_();timer_.start();pollLoading();}}
void NativeStoriesPhotoViewer::hideEvent(QHideEvent* event){
    const auto now=clock_();
    if(!closed_&&imageReady()&&!paused_&&!held_&&!menu_&&!layer_&&!caption_&&!inactive_)elapsed_+=std::max<qint64>(0,now-last_);
    timer_.stop();loading_timer_.stop();last_=now;held_=false;QWidget::hideEvent(event);
}
void NativeStoriesPhotoViewer::closeEvent(QCloseEvent* event){
    if(closed_){event->accept();return;}closed_=true;timer_.stop();loading_timer_.stop();held_=false;QWidget::closeEvent(event);if(closedRequested)closedRequested();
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
void NativeStoriesPhotoViewer::resizeEvent(QResizeEvent* event){QWidget::resizeEvent(event);if(geometryChanged)geometryChanged();}
void NativeStoriesPhotoViewer::keyPressEvent(QKeyEvent* event){
    if(event->matches(QKeySequence::Copy)){if(copyRequested)copyRequested();event->accept();return;}
    if(event->matches(QKeySequence::Save)||event->matches(QKeySequence::SaveAs)){if(saveRequested)saveRequested();event->accept();return;}
    if(event->key()==Qt::Key_Escape){close();event->accept();return;}
    if(event->key()==Qt::Key_Space){if(!held_&&!event->isAutoRepeat())setPaused(!paused_);event->accept();return;}
    if(event->key()==Qt::Key_Left||event->key()==Qt::Key_Right){step(event->key()==Qt::Key_Left?-1:1);event->accept();return;}
    QWidget::keyPressEvent(event);
}
void NativeStoriesPhotoViewer::mousePressEvent(QMouseEvent* event){
    if(event->button()==Qt::LeftButton&&storyLayout().content.contains(event->position().toPoint())){poll();if(!closed_)held_=true;event->accept();return;}
    QWidget::mousePressEvent(event);
}
void NativeStoriesPhotoViewer::mouseReleaseEvent(QMouseEvent* event){
    if(event->button()==Qt::LeftButton&&held_){poll();held_=false;last_=clock_();event->accept();return;}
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
    if(photo.image.isNull()&&thumbnailKey_!=photo.thumbnail.cacheKey()){
        thumbnailKey_=photo.thumbnail.cacheKey();preparedThumbnail_=photo.thumbnail.isNull()?QImage():thumbnailPrepare_?thumbnailPrepare_(photo.thumbnail):photo.thumbnail;
    }
    const auto& image=photo.image.isNull()?preparedThumbnail_:photo.image;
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
    const auto nameAvailable=layout.header.width()-12-50-counterWidth-space;
    painter.save();painter.setClipRect(layout.header);font.setWeight(QFont::DemiBold);painter.setFont(font);const auto left=layout.header.x()+50;
    const auto nameWidth=std::max(0,std::min(nameAvailable,int(std::ceil(QFontMetricsF(font).horizontalAdvance("My Story")))));
    if(nameAvailable>0)painter.drawText(QRect(left,layout.header.y(),nameWidth,20),Qt::AlignLeft|Qt::AlignVCenter,QFontMetricsF(font).elidedText("My Story",Qt::ElideRight,nameWidth));
    font.setWeight(QFont::Normal);painter.setFont(font);const auto counterLeft=left+(nameAvailable>0?nameWidth+space:0);
    painter.drawText(QRect(counterLeft,layout.header.y(),counterWidth,20),Qt::AlignLeft|Qt::AlignVCenter,counter);
    painter.setOpacity(.8);const auto date=timestamp(currentPhoto().posted,QDateTime::currentDateTime());const auto dateWidth=std::max(0,layout.header.width()-62);
    painter.drawText(QRect(left,layout.header.y()+17,dateWidth,20),Qt::AlignLeft|Qt::AlignVCenter,QFontMetricsF(font).elidedText(date,Qt::ElideRight,dateWidth));painter.restore();
    const auto slider=layout.slider.adjusted(8,7,-8,-6);const auto count=std::clamp(int(photos_.size()),1,std::max(1,(slider.width()+4)/6));const auto one=(slider.width()-(count-1)*4)/double(count);painter.setPen(Qt::NoPen);painter.setBrush(Qt::white);
    for(int i=0;i<count;++i){const QRectF segment(slider.x()+i*(one+4),slider.y(),one,2);painter.setOpacity(i<index_?1.:.4);painter.drawRoundedRect(segment,1,1);if(i==index_){painter.setOpacity(1.);painter.drawRoundedRect(QRectF(segment.topLeft(),QSizeF(std::max(2.,one*progress()),2)),1,1);}}
    if(currentPhoto().views){painter.setOpacity(1.);painter.setPen(Qt::white);const auto views=*currentPhoto().views;const auto text=views?QString::number(views)+(views==1?" view":" views"):QStringLiteral("No views yet");painter.drawText(layout.views,Qt::AlignCenter,text);}
    const auto radial=radialState();if(radial.active){
        painter.save();painter.setOpacity(radial.opacity);painter.setPen(Qt::NoPen);painter.setBrush(QColor(0,0,0,86));const auto outer=radialRect();painter.drawEllipse(outer);
        QPen pen(Qt::white);pen.setWidthF(3);pen.setCapStyle(Qt::RoundCap);painter.setPen(pen);painter.setBrush(Qt::NoBrush);painter.drawArc(QRectF(outer.marginsRemoved(QMargins(3,3,3,3))),radial.from,radial.length);painter.restore();
    }

}

} // namespace telegram_like::client::app_desktop
