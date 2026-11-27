#include "app_desktop/desktop_template_history.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_message_bubble.h"
#include "app_desktop/desktop_history_navigation.h"
#include "app_desktop/desktop_rich_message.h"
#include "app_desktop/design_tokens.h"
#include <QAbstractTextDocumentLayout>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QHash>
#include <QPainter>
#include <QPaintEvent>
#include <QPointer>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSet>
#include <QStyle>
#include <QTextBlock>
#include <QTextLayout>
#include <QTimer>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>

namespace telegram_like::client::app_desktop {
namespace {

class TemplateBubble final:public QWidget {
public:
    explicit TemplateBubble(NativeTemplateHistory* history,QWidget* parent)
        :QWidget(parent),history_(history),body_(new NativeRichMessageBody(this)){
        setObjectName("templateMessageBubble");
        body_->viewport()->installEventFilter(this);
        body_->formattingContextValid=[this]{return valid();};
        body_->linkActivated=[this](QString target){
            if(!valid())return;const auto callback=history_->linkActivated;const auto id=message_.id;
            if(callback)callback(id,std::move(target));
        };
        body_->messageContextMenuRequested=[this](QPoint point){showContextMenu(point);};
        body_->heightChanged=[this](int){if(layoutChanged)layoutChanged();};
    }
    void setMessage(const NativeTemplateMessage& message){
        if(message_==message)return;message_=message;setProperty("templateMessageId",message.id);
        body_->setMessageState(message.body,true);setAccessibleName(message.body.text);
    }
    void setGrouping(bool previous,bool next){previous_=previous;next_=next;update();}
    QSize fittedSize(int available){
        // Source430 includes the11px horizontal padding on both sides.
        const int maximum=std::max(1,std::min(430,available)-22);
        body_->resize(maximum,body_->height());
        (void)body_->document()->documentLayout()->documentSize();
        int content=std::clamp(qCeil(body_->document()->idealWidth()),std::min(32,maximum),maximum);
        const auto* document=body_->document();const auto last=document->lastBlock();
        const bool plainLast=last.blockFormat().leftMargin()==0;
        const int skip=28; // msgDateSpace12 + Shortcut state18 - delta.x2.
        if(document->blockCount()==1&&message_.body.blocks.empty()){
            if(content+skip<=maximum)content+=skip;
        }
        body_->resize(content,body_->height());
        (void)document->documentLayout()->documentSize();
        const auto lastLayout=document->lastBlock().layout();
        const auto line=lastLayout&&lastLayout->lineCount()?lastLayout->lineAt(lastLayout->lineCount()-1):QTextLine();
        const bool fits=plainLast&&line.isValid()&&line.naturalTextWidth()+skip<=content;
        QFont dateFont("Open Sans");dateFont.setPixelSize(13);
        const int footer=fits?0:std::max(0,QFontMetrics(dateFont).height()-5);
        const int textHeight=body_->heightForWidth(content);
        body_->setGeometry(11,8,content,textHeight);
        setProperty("templateFooterWidth",18);setProperty("templateFooterHeight",footer);
        setProperty("templateBodyGeometry",body_->geometry());
        return QSize(content+22,textHeight+16+footer);
    }
    std::function<void()> layoutChanged;
protected:
    bool eventFilter(QObject* watched,QEvent* event)override{
        if(watched==body_->viewport()&&event->type()==QEvent::Wheel&&history_){
            // The fixed-height text document has no scroll range of its own.
            // Preserve touchpad phases/deltas and let the enclosing history
            // handle wheel scrolling instead of losing it in QTextEdit.
            auto* wheel=static_cast<QWheelEvent*>(event);
            const auto position=history_->viewport()->mapFrom(body_->viewport(),wheel->position());
            QWheelEvent forwarded(position,wheel->globalPosition(),wheel->pixelDelta(),wheel->angleDelta(),
                wheel->buttons(),wheel->modifiers(),wheel->phase(),wheel->inverted(),wheel->source(),wheel->pointingDevice());
            QCoreApplication::sendEvent(history_->viewport(),&forwarded);
            wheel->setAccepted(forwarded.isAccepted());return true;
        }
        return QWidget::eventFilter(watched,event);
    }
    void paintEvent(QPaintEvent*)override{
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);painter.setRenderHint(QPainter::TextAntialiasing);
        const QRect bubble(0,0,std::max(1,width()-6),std::max(1,height()-1));
        const auto& theme=design::active_theme();QLinearGradient gradient(bubble.topLeft(),bubble.bottomLeft());
        gradient.setColorAt(0,QColor(theme.own_bubble_top));gradient.setColorAt(1,QColor(theme.own_bubble_bottom));
        paintNativeMessageBubble(painter,bubble,true,previous_,next_,!next_,gradient);
        const int right=bubble.x()+bubble.width()-9,bottom=bubble.y()+bubble.height()-3;
        paintNativeShortcutSent(painter,QPoint(right-15,bottom-15),design::native_message_color(design::NativeMessageColor::OutgoingCheck));
    }
    void contextMenuEvent(QContextMenuEvent* event)override{showContextMenu(event->globalPos());event->accept();}
private:
    bool valid()const{
        if(!history_||!isEnabled())return false;
        const QPointer<const TemplateBubble> self(this);const auto history=history_;
        const auto check=history->contextValid;const bool allowed=!check||check();
        return self&&history&&allowed;
    }
    void showContextMenu(QPoint point){
        if(!valid())return;const auto callback=history_->messageContextMenuRequested;const auto id=message_.id;
        if(callback)callback(id,point);
    }
    QPointer<NativeTemplateHistory> history_;
    NativeRichMessageBody* body_;
    NativeTemplateMessage message_;
    bool previous_=false,next_=false;
};

class TemplateCanvas final:public QWidget {
public:
    explicit TemplateCanvas(QScrollArea* area):area_(area){setObjectName("templateHistoryCanvas");}
protected:
    void paintEvent(QPaintEvent* event)override{
        const auto variant=design::active_theme_variant();const bool dark=variant==design::ThemeVariant::Tinted||variant==design::ThemeVariant::Night;
        QPainter painter(this);const QRect viewport(0,area_->verticalScrollBar()->value(),area_->viewport()->width(),area_->viewport()->height());
        desktop_assets::paint_native_wallpaper(painter,viewport,event->rect(),dark,QColor(design::active_theme().app_background));
    }
private:
    QScrollArea* area_;
};

class HistoryNavigationEvents final:public QObject {
public:
    explicit HistoryNavigationEvents(QObject* parent):QObject(parent){}
    std::function<void()> directionChanged;
protected:
    bool eventFilter(QObject*,QEvent* event)override{
        if(event->type()==QEvent::LayoutDirectionChange&&directionChanged)directionChanged();
        return false;
    }
};

} // namespace

struct NativeTemplateHistory::Impl {
    explicit Impl(NativeTemplateHistory* owner):owner(owner),canvas(new TemplateCanvas(owner)){}
    void positionDown(qreal progress){
        if(closing||!down)return;
        const auto bounds=owner->viewport()->rect();
        const auto position=QStyle::visualRect(owner->layoutDirection(),bounds,
            QRect(bounds.width()-64,bounds.height()-qRound(72*progress),52,62));
        down->move(position.topLeft());down->raise();
    }
    void updateDown(bool animated=true){
        if(closing||!down)return;
        const auto* scroll=owner->verticalScrollBar();
        setNativeHistoryDownShown(down,!messages.isEmpty()&&scroll->maximum()-scroll->value()>480,animated);
    }
    void activateDown(){
        const QPointer<NativeTemplateHistory> guard(owner);
        const auto check=owner->contextValid;
        if(check&&!check())return;
        if(!guard)return;
        guard->impl_->followBottom=true;
        guard->verticalScrollBar()->setValue(guard->verticalScrollBar()->maximum());
        guard->impl_->updateDown();
    }
    void requestLayout(){
        if(closing||pending)return;pending=true;
        QTimer::singleShot(0,owner,[this]{pending=false;if(!closing)layout();});
    }
    void layout(){
        if(closing||layingOut)return;const QScopedValueRollback guard(layingOut,true);
        auto* scroll=owner->verticalScrollBar();const int oldValue=scroll->value();const bool follow=followBottom;
        const int width=std::max(1,owner->viewport()->width());const int available=std::max(1,width-32);
        QVector<QSize> sizes;int total=0;
        for(int i=0;i<messages.size();++i){
            auto* bubble=bubbles.value(messages[i].id);bubble->setGrouping(i>0,i+1<messages.size());
            const auto size=bubble->fittedSize(available);sizes.push_back(size);
            total+=size.height()+1+(i?0:6);
        }
        total+=2;const int height=std::max(total,owner->viewport()->height());
        canvas->setMinimumSize(width,height);canvas->resize(width,height);
        int y=std::max(0,height-total);
        for(int i=0;i<messages.size();++i){
            y+=(i?0:6);const auto size=sizes[i];auto* bubble=bubbles.value(messages[i].id);
            // Six extra pixels contain the source tail; one contains shadow.
            bubble->setGeometry(std::max(0,width-16-size.width()),y,size.width()+6,size.height()+1);
            bubble->show();y+=size.height()+1;
        }
        scroll->setValue(follow?scroll->maximum():std::min(oldValue,scroll->maximum()));canvas->update();updateDown();
    }
    NativeTemplateHistory* owner;
    TemplateCanvas* canvas;
    QAbstractButton* down=nullptr;
    QVector<NativeTemplateMessage> messages;
    QHash<QString,TemplateBubble*> bubbles;
    bool pending=false,layingOut=false,closing=false,followBottom=true;
};

NativeTemplateHistory::NativeTemplateHistory(QWidget* parent):QScrollArea(parent),impl_(std::make_unique<Impl>(this)){
    setObjectName("nativeTemplateHistory");setFrameShape(QFrame::NoFrame);setMinimumWidth(0);
    setStyleSheet("QScrollArea#nativeTemplateHistory {background:transparent;border:none;} QWidget#templateHistoryCanvas, QWidget#templateMessageBubble {background:transparent;}");
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWidget(impl_->canvas);viewport()->setAutoFillBackground(false);
    impl_->down=createNativeHistoryDownButton(viewport(),[this](qreal progress){impl_->positionDown(progress);});
    impl_->down->setObjectName("templateHistoryJumpDown");
    connect(impl_->down,&QAbstractButton::clicked,this,[this]{impl_->activateDown();});
    auto* navigationEvents=new HistoryNavigationEvents(this);
    navigationEvents->directionChanged=[this]{impl_->updateDown(false);};installEventFilter(navigationEvents);
    connect(verticalScrollBar(),&QScrollBar::valueChanged,this,[this](int value){
        if(impl_->closing)return;
        if(!impl_->layingOut)impl_->followBottom=value>=verticalScrollBar()->maximum()-2;
        impl_->canvas->update();impl_->updateDown();
    });
    // Hidden stack pages can receive their range only after first show. Keep
    // the prior reader intent instead of treating that late range as a scroll.
    connect(verticalScrollBar(),&QScrollBar::rangeChanged,this,[this]{if(!impl_->closing&&!impl_->layingOut)impl_->requestLayout();});
}
NativeTemplateHistory::~NativeTemplateHistory(){
    impl_->closing=true;disconnect(verticalScrollBar(),nullptr,this,nullptr);
    delete impl_->down;impl_->down=nullptr;delete takeWidget();
}
bool NativeTemplateHistory::setMessages(QVector<NativeTemplateMessage> messages){
    QSet<QString> ids;for(const auto& message:messages){if(message.id.isEmpty()||ids.contains(message.id))return false;ids.insert(message.id);}
    for(auto it=impl_->bubbles.begin();it!=impl_->bubbles.end();){
        if(!ids.contains(it.key())){delete it.value();it=impl_->bubbles.erase(it);}else ++it;
    }
    for(const auto& message:messages){
        auto*& bubble=impl_->bubbles[message.id];if(!bubble){bubble=new TemplateBubble(this,impl_->canvas);bubble->layoutChanged=[this]{impl_->requestLayout();};}
        bubble->setMessage(message);
    }
    impl_->messages=std::move(messages);impl_->layout();return true;
}
const QVector<NativeTemplateMessage>& NativeTemplateHistory::messages()const{return impl_->messages;}
void NativeTemplateHistory::resizeEvent(QResizeEvent* event){const QScopedValueRollback guard(impl_->layingOut,true);QScrollArea::resizeEvent(event);impl_->requestLayout();}
void NativeTemplateHistory::scrollContentsBy(int dx,int dy){QScrollArea::scrollContentsBy(dx,dy);if(impl_&&!impl_->closing){viewport()->update();impl_->canvas->update();}}

} // namespace telegram_like::client::app_desktop
