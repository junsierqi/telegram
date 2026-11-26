// Timestamp parsing, chapter transitions and fps-derived stepping adapted
// from pinned Telegram Desktop media overlay and CrossFadeLabel; GPL-3.0-or-later.
#include "app_desktop/desktop_media_timestamps.h"
#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/desktop_widgets.h"
#include <QAbstractTextDocumentLayout>
#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextLayout>
#include <QTimer>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {
QColor ink(const char* role,QColor fallback){return native_theme_color(role,fallback);}
QFont mediaFont(int size,bool bold=false){QFont font("Open Sans");font.setPixelSize(size);if(bold)font.setWeight(QFont::DemiBold);return font;}
}
std::vector<NativeMediaTimestamp> native_media_timestamps(const QString& text,qint64 duration){
    const auto seconds=duration/1000;if(seconds<=0)return {};
    static const QRegularExpression expression(QString::fromLatin1(R"rx((?<![^\s\(\)\[\]"\,\.\-])(?:(?:(\d{1,2}):)?(\d))?(\d):(\d\d)(?![^\s\(\)\[\]",\.\-\+]))rx"));
    std::vector<NativeMediaTimestamp> result;auto matches=expression.globalMatch(text);
    while(matches.hasNext()){
        const auto match=matches.next();const auto hours=match.captured(1),minutes=match.captured(2)+match.captured(3);const int h=hours.isEmpty()?0:hours.toInt(),m=minutes.toInt(),s=match.captured(4).toInt();const qint64 time=h*3600+m*60+s;
        if(s>=60||(!hours.isEmpty()&&m>=60)||time>seconds)continue;
        const int offset=match.capturedStart(),length=match.capturedLength(),end=offset+length;QString label;
        if(offset==0||text[offset-1]==QChar('\n')){const int newline=text.indexOf('\n',end);label=text.mid(end,(newline<0?text.size():newline)-end).trimmed();if(label.startsWith("-"))label=label.mid(1).trimmed();}
        result.push_back({offset,length,time*1000,std::move(label),qreal(time)/seconds});
    }
    return result;
}

struct NativeMediaTimestampLabel::Impl {
    explicit Impl(QObject* owner):motion(owner){motion.setDuration(200);motion.setEasingCurve(QEasingCurve::OutCubic);}
    QString text,previous;qreal progress=1.;int direction=1;NativeVariantAnimation motion;
};
NativeMediaTimestampLabel::NativeMediaTimestampLabel(QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>(this)){
    setObjectName("mediaVideoChapterLabel");setFont(mediaFont(12));setFixedHeight(QFontMetrics(font()).height());setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_TranslucentBackground);setStyleSheet("background:transparent;padding:0;margin:0;border:0;");
    connect(&impl_->motion,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){impl_->progress=value.toReal();update();});
}
NativeMediaTimestampLabel::~NativeMediaTimestampLabel()=default;
void NativeMediaTimestampLabel::setText(QString text,int direction){
    auto& s=*impl_;if(text==s.text)return;s.previous=s.text;s.text=std::move(text);s.direction=direction;setAccessibleName(s.text);s.motion.stop();s.motion.setStartValue(0.);s.motion.setEndValue(1.);s.motion.start();update();
}
QString NativeMediaTimestampLabel::text()const{return impl_->text;}
void NativeMediaTimestampLabel::paintEvent(QPaintEvent*){
    const auto& s=*impl_;QPainter p(this);p.setFont(font());p.setPen(ink("mediaviewPlaybackProgressFg",Qt::white));const QFontMetrics metrics(font());const int slide=metrics.height(),baseline=metrics.ascent();
    const auto draw=[&](const QString& text,qreal opacity,int dx){if(text.isEmpty())return;p.setOpacity(opacity);const auto clipped=metrics.horizontalAdvance(text)>width()?metrics.elidedText(text,Qt::ElideRight,std::max(0,width())):text;p.drawText((width()-metrics.horizontalAdvance(clipped))/2+dx,baseline,clipped);};
    if(s.progress<1.)draw(s.previous,1.-s.progress,int(slide*s.direction*s.progress));draw(s.text,s.progress,int(slide*-s.direction*(1.-s.progress)));
}

struct NativeMediaVideoCaption::Impl {
    QTextDocument document;QString text;qint64 duration=-1;std::vector<NativeMediaTimestamp> links;int pressed=-1;
};
NativeMediaVideoCaption::NativeMediaVideoCaption(QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>()){
    setObjectName("mediaVideoCaption");setFont(mediaFont(13));setAttribute(Qt::WA_TranslucentBackground);setMouseTracking(true);setStyleSheet("background:transparent;padding:0;margin:0;border:0;");
    auto& doc=impl_->document;doc.setDocumentMargin(0);doc.setDefaultFont(font());QTextOption option;option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);doc.setDefaultTextOption(option);
}
NativeMediaVideoCaption::~NativeMediaVideoCaption()=default;
void NativeMediaVideoCaption::setCaption(QString text,qint64 duration){
    auto& s=*impl_;if(s.text==text&&s.duration==duration)return;cancelInteraction();s.text=std::move(text);s.duration=duration;s.links=native_media_timestamps(s.text,duration);s.document.setPlainText(s.text);
    QTextCursor cursor(&s.document);QTextCharFormat base;base.setForeground(ink("mediaviewCaptionFg",Qt::white));cursor.select(QTextCursor::Document);cursor.setCharFormat(base);
    for(const auto& link:s.links){cursor.setPosition(link.offset);cursor.setPosition(link.offset+link.length,QTextCursor::KeepAnchor);QTextCharFormat format;format.setForeground(ink("mediaviewTextLinkFg",QColor("#52b2f2")));cursor.mergeCharFormat(format);}
    setAccessibleName(s.text);s.document.setTextWidth(std::max(1,width()-22));update();
}
int NativeMediaVideoCaption::heightForWidth(int width,int maximum){impl_->document.setTextWidth(std::max(1,width-22));return std::max(1,std::min(maximum,qCeil(impl_->document.size().height())+12));}
void NativeMediaVideoCaption::resizeEvent(QResizeEvent* event){QWidget::resizeEvent(event);impl_->document.setTextWidth(std::max(1,width()-22));}
int NativeMediaVideoCaption::timestampAt(QPoint point)const{
    if(!QRect(11,6,std::max(0,width()-22),std::max(0,height()-12)).contains(point))return -1;
    const int position=impl_->document.documentLayout()->hitTest(point-QPoint(11,6),Qt::ExactHit);if(position<0)return -1;
    for(int i=0;i<int(impl_->links.size());++i){const auto& link=impl_->links[i];if(position>=link.offset&&position<link.offset+link.length)return i;}return -1;
}
QRect NativeMediaVideoCaption::timestampRect(int index)const{
    const auto& s=*impl_;if(index<0||index>=int(s.links.size()))return {};const auto& link=s.links[index];const auto block=s.document.findBlock(link.offset);if(!block.isValid()||!block.layout())return {};
    const auto line=block.layout()->lineForTextPosition(link.offset-block.position());if(!line.isValid())return {};const auto origin=s.document.documentLayout()->blockBoundingRect(block).topLeft()+QPointF(11,6);
    const int from=link.offset-block.position(),till=std::min(from+link.length,line.textStart()+line.textLength());return QRectF(origin+QPointF(line.cursorToX(from),line.y()),QSizeF(line.cursorToX(till)-line.cursorToX(from),line.height())).toAlignedRect().intersected(QRect(11,6,std::max(0,width()-22),std::max(0,height()-12)));
}
void NativeMediaVideoCaption::cancelInteraction(){impl_->pressed=-1;unsetCursor();}
void NativeMediaVideoCaption::paintEvent(QPaintEvent*){
    QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);p.setBrush(ink("mediaviewCaptionBg",QColor(17,17,17,128)));p.drawRoundedRect(rect(),6,6);p.translate(11,6);p.setClipRect(QRect(0,0,std::max(0,width()-22),std::max(0,height()-12)));QAbstractTextDocumentLayout::PaintContext context;impl_->document.documentLayout()->draw(&p,context);
}
void NativeMediaVideoCaption::mousePressEvent(QMouseEvent* event){if(event->button()!=Qt::LeftButton){event->ignore();return;}impl_->pressed=timestampAt(event->position().toPoint());event->accept();}
void NativeMediaVideoCaption::mouseMoveEvent(QMouseEvent* event){setCursor(timestampAt(event->position().toPoint())>=0?Qt::PointingHandCursor:Qt::ArrowCursor);event->accept();}
void NativeMediaVideoCaption::mouseReleaseEvent(QMouseEvent* event){
    if(event->button()!=Qt::LeftButton)return;const int pressed=std::exchange(impl_->pressed,-1),over=timestampAt(event->position().toPoint());event->accept();if(pressed<0||pressed!=over)return;const auto position=impl_->links[pressed].position;const auto f=seekRequested;if(f)f(position);
}
void NativeMediaVideoCaption::leaveEvent(QEvent* event){unsetCursor();QWidget::leaveEvent(event);}

struct NativeMediaChapterIndicator::Impl {
    explicit Impl(QObject* owner):fade(owner){}
    struct Arrow {explicit Arrow(QObject* owner):motion(owner){motion.setDuration(2150);}int direction=1;qreal progress=0.;NativeVariantAnimation motion;};
    QString text;qreal opacity=0.;NativeVariantAnimation fade;QTimer hold;std::vector<std::unique_ptr<Arrow>> arrows;
};
NativeMediaChapterIndicator::NativeMediaChapterIndicator(QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>(this)){
    impl_->fade.setObjectName("mediaVideoChapterFade");
    setObjectName("mediaVideoChapterIndicator");setFont(mediaFont(15,true));setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_TranslucentBackground);setStyleSheet("background:transparent;padding:0;margin:0;border:0;");
    connect(&impl_->fade,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){impl_->opacity=value.toReal();update();});
    connect(&impl_->fade,&QVariantAnimation::finished,this,[this]{if(impl_->opacity<=0)hide();else impl_->hold.start(1500);});
    impl_->hold.setSingleShot(true);impl_->hold.setInterval(1500);connect(&impl_->hold,&QTimer::timeout,this,[this]{auto& s=*impl_;s.fade.stop();s.fade.setDuration(400);s.fade.setStartValue(s.opacity);s.fade.setEndValue(0.);s.fade.start();});hide();
}
NativeMediaChapterIndicator::~NativeMediaChapterIndicator()=default;
void NativeMediaChapterIndicator::showChapter(QString name,int direction){
    if(name.isEmpty())return;auto& s=*impl_;s.text=std::move(name);setAccessibleName(s.text);const QFontMetrics metrics(font());resize(std::min(parentWidget()?parentWidget()->width()-24:800,metrics.horizontalAdvance(s.text)+76),metrics.height()+24);reposition();
    const bool showing=isVisible();show();raise();if(!showing||s.fade.endValue().toReal()==0.){s.fade.stop();s.fade.setDuration(200);s.fade.setStartValue(s.opacity);s.fade.setEndValue(1.);s.fade.start();}else s.hold.start(1500);
    std::erase_if(s.arrows,[&](const auto& arrow){return arrow->motion.state()!=QAbstractAnimation::Running||arrow->direction!=direction;});auto arrow=std::make_unique<Impl::Arrow>(this);arrow->direction=direction;auto* item=arrow.get();connect(&item->motion,&QVariantAnimation::valueChanged,this,[this,item](const QVariant& value){item->progress=value.toReal();update();});item->motion.setStartValue(0.);item->motion.setEndValue(1.);s.arrows.push_back(std::move(arrow));item->motion.start();update();
}
void NativeMediaChapterIndicator::reposition(){if(parentWidget())move((parentWidget()->width()-width())/2,(parentWidget()->height()-height())/2);}
void NativeMediaChapterIndicator::cancel(){auto& s=*impl_;s.hold.stop();s.fade.stop();s.arrows.clear();s.text.clear();s.opacity=0;hide();}
void NativeMediaChapterIndicator::paintEvent(QPaintEvent*){
    const auto& s=*impl_;QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setOpacity(s.opacity);p.setPen(Qt::NoPen);p.setBrush(ink("mediaviewSaveMsgBg",QColor(0,0,0,180)));p.drawRoundedRect(rect(),9,9);p.setFont(font());const auto color=ink("mediaviewSaveMsgFg",Qt::white);p.setPen(color);const QFontMetrics metrics(font());p.drawText(38,12+metrics.ascent(),metrics.horizontalAdvance(s.text)>width()-76?metrics.elidedText(s.text,Qt::ElideRight,std::max(0,width()-76)):s.text);QPen pen(color);pen.setWidthF(1.5);pen.setCapStyle(Qt::RoundCap);pen.setJoinStyle(Qt::RoundJoin);p.setPen(pen);p.setBrush(Qt::NoBrush);
    for(const auto& arrow:s.arrows){if(arrow->motion.state()!=QAbstractAnimation::Running)continue;const auto progress=arrow->progress,slide=std::min(progress/(350./2150),1.),fadeStart=1.-300./2150,opacity=progress<=fadeStart?slide:(1.-progress)/(1.-fadeStart);p.setOpacity(s.opacity*opacity);const auto ax=arrow->direction>0?width()-38+16*slide:38-16*slide,cy=height()/2.;QPainterPath path;path.moveTo(ax,cy-5);path.lineTo(ax+arrow->direction*6,cy);path.lineTo(ax,cy+5);p.drawPath(path);}
}

struct NativeMediaFrameStepper::Impl {QTimer throttle;int pending=0;qreal fps=30.;};
NativeMediaFrameStepper::NativeMediaFrameStepper(QObject* parent):QObject(parent),impl_(std::make_unique<Impl>()){impl_->throttle.setSingleShot(true);impl_->throttle.setInterval(150);connect(&impl_->throttle,&QTimer::timeout,this,[this]{flush();});}
NativeMediaFrameStepper::~NativeMediaFrameStepper()=default;
void NativeMediaFrameStepper::request(int direction,qreal fps){if(!direction)return;auto& s=*impl_;s.pending+=direction>0?1:-1;s.fps=std::isfinite(fps)&&fps>0?fps:30.;if(!s.throttle.isActive())flush();}
void NativeMediaFrameStepper::cancel(){impl_->pending=0;impl_->throttle.stop();}
void NativeMediaFrameStepper::flush(){
    if(!impl_->pending){impl_->throttle.stop();return;}const QPointer<NativeMediaFrameStepper> guard(this);const auto check=current;const bool allowed=!check||check();if(!guard)return;if(!allowed){cancel();return;}const auto pending=std::exchange(impl_->pending,0);const auto shift=qRound64(pending*1000./impl_->fps);impl_->throttle.start();const auto f=seekRelative;if(f)f(shift);
}
} // namespace telegram_like::client::app_desktop
