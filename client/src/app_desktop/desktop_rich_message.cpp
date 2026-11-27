#include "app_desktop/desktop_rich_message.h"
#include "app_desktop/design_tokens.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QContextMenuEvent>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QScrollBar>
#include <QScopedValueRollback>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextCursor>
#include <QTextLayout>
#include <QTimer>
#include <QtMath>
#include <algorithm>
#include <utility>

namespace telegram_like::client::app_desktop {

NativeRichMessageBody::NativeRichMessageBody(QWidget* parent):NativeTaggedTextEdit(parent){
    setObjectName("nativeRichMessageBody");setProperty("nativeRichMessageDisplay",true);setProperty("nativeRichMessageCodeCopyLabel","copy");
    setReadOnly(true);setUndoRedoEnabled(false);setAcceptDrops(false);setFrameShape(QFrame::NoFrame);
    setTextInteractionFlags(Qt::TextSelectableByMouse);setCursorWidth(0);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setMinimumWidth(1);auto policy=QSizePolicy(QSizePolicy::Preferred,QSizePolicy::Fixed);policy.setHeightForWidth(true);setSizePolicy(policy);
    QFont font("Open Sans");font.setPixelSize(13);setFont(font);document()->setDocumentMargin(0);
    viewport()->setAutoFillBackground(false);setAutoFillBackground(false);
    setFormattingEnabled(true);setQuoteObjectsEnabled(true);refreshMessagePalette();
    connect(document()->documentLayout(),&QAbstractTextDocumentLayout::documentSizeChanged,this,[this]{syncHeight();});
}
void NativeRichMessageBody::setMessageState(NativeRichTextState state,bool outgoing){
    state_=std::move(state);outgoing_=outgoing;pressed_link_.clear();refreshMessagePalette();
    auto display=state_;
    // A pre block is sufficient to describe code. The input formatter applies
    // character styles from spans, so supply that implied style only in the
    // display copy. Pre is exclusive in the native tag grammar: it also keeps
    // URLs inside code from acquiring link styling or activation.
    for(const auto& block:state_.blocks){
        if(!block.tag.startsWith("```")||block.position<0||block.length<=0
            ||qint64(block.position)+block.length>state_.text.size())continue;
        display.spans.push_back({block.position,block.length,block.tag});
    }
    setRichState(display);syncHeight();setAccessibleName(state_.text);
}
void NativeRichMessageBody::refreshMessagePalette(){
    if(palette_updating_)return;const QScopedValueRollback guard(palette_updating_,true);
    setProperty("nativeRichMessageOutgoing",outgoing_);setProperty("nativeRichMessageBackgroundColor",native_theme_color(outgoing_?"msgOutBg":"msgInBg",QColor(design::active_theme().surface)));
    const auto fg=native_theme_color(outgoing_?"historyTextOutFg":"historyTextInFg",QColor(design::active_theme().text_primary));
    const auto link=native_theme_color(outgoing_?"historyLinkOutFg":"historyLinkInFg",QColor(design::active_theme().primary));
    const auto mono=native_theme_color(outgoing_?"msgOutMonoFg":"msgInMonoFg",link);
    const auto selected=native_theme_color(outgoing_?"historyTextOutFgSelected":"historyTextInFgSelected",fg);
    auto colors=palette();colors.setColor(QPalette::Text,fg);colors.setColor(QPalette::Link,link);colors.setColor(QPalette::HighlightedText,selected);
    setPalette(colors);setProperty("nativeRichMessageMonoColor",mono);
    setStyleSheet(QString("QTextEdit {background:transparent;border:none;padding:0;color:%1;selection-color:%2;}").arg(fg.name(),selected.name()));
    setRichPaletteColors(link,mono);setRichQuoteColor(native_theme_color(outgoing_?"msgOutReplyBarColor":"msgInReplyBarColor",link));
    viewport()->update();
}
bool NativeRichMessageBody::contextValid()const{
    return isEnabled()&&(!formattingContextValid||formattingContextValid());
}
int NativeRichMessageBody::heightForWidth(int width)const{
    return std::max(1,qCeil(measuredRichTextHeight(std::max(1,width))));
}
QSize NativeRichMessageBody::sizeHint()const{return QSize(320,heightForWidth(320));}
QSize NativeRichMessageBody::minimumSizeHint()const{return QSize(1,1);}
void NativeRichMessageBody::syncHeight(){
    if(measuring_||width()<1)return;const QScopedValueRollback guard(measuring_,true);
    const int wanted=heightForWidth(viewport()->width());if(height()!=wanted){setFixedHeight(wanted);QTimer::singleShot(0,this,[this]{if(!contextValid())return;const auto notify=heightChanged;if(notify)notify(height());});}updateGeometry();
}
void NativeRichMessageBody::resizeEvent(QResizeEvent* event){NativeTaggedTextEdit::resizeEvent(event);syncHeight();}

QString NativeRichMessageBody::linkAt(QPoint point)const{
    const QPointF inDocument=point+QPoint(horizontalScrollBar()->value(),verticalScrollBar()->value());
    const int physical=document()->documentLayout()->hitTest(inDocument,Qt::ExactHit);
    if(physical<0||physical>=document()->characterCount()-1)return{};
    QTextCursor at(document());at.setPosition(physical);at.setPosition(physical+1,QTextCursor::KeepAnchor);
    if(at.charFormat().objectType()>=QTextFormat::UserObject)return{};
    const auto block=document()->findBlock(physical);if(!block.isValid()||!block.layout())return{};
    const auto line=block.layout()->lineForTextPosition(physical-block.position());if(!line.isValid())return{};
    const auto bounds=document()->documentLayout()->blockBoundingRect(block);
    const qreal x=line.cursorToX(physical-block.position()),right=line.cursorToX(physical-block.position()+1);
    const QRectF glyph(bounds.x()+std::min(x,right),bounds.y()+line.y(),std::abs(right-x),line.height());
    if(!glyph.contains(inDocument))return{};
    const auto piece=richStateForDocumentRange(physical,physical+1);
    bool mono=false;QString explicitLink;
    for(const auto& span:piece.spans)for(const auto& tag:span.tags.split(QChar(92))){
        if(tag=="`"||tag.startsWith("```"))mono=true;
        else if(tag.contains('.')||tag.contains(':'))explicitLink=tag;
    }
    if(mono)return{};if(!explicitLink.isEmpty())return explicitLink;
    const int logical=richStateForDocumentRange(0,physical).text.size();const auto text=richState().text;
    for(const auto& link:native_detect_text_links(text))if(logical>=link.offset&&logical<link.offset+link.length)return native_text_link_target(link.kind,text.mid(link.offset,link.length));
    return{};
}
void NativeRichMessageBody::mousePressEvent(QMouseEvent* event){
    pressed_link_.clear();if(event->button()==Qt::LeftButton&&contextValid()){pressed_link_=linkAt(event->pos());pressed_point_=event->pos();pressed_revision_=richRevision();}
    NativeTaggedTextEdit::mousePressEvent(event);
}
void NativeRichMessageBody::mouseReleaseEvent(QMouseEvent* event){
    const QPointer<NativeRichMessageBody> guard(this);const auto link=std::exchange(pressed_link_,QString());NativeTaggedTextEdit::mouseReleaseEvent(event);if(!guard)return;
    if(event->button()==Qt::LeftButton&&!link.isEmpty()&&contextValid()&&pressed_revision_==richRevision()
        &&(event->pos()-pressed_point_).manhattanLength()<QApplication::startDragDistance()
        &&!textCursor().hasSelection()&&linkAt(event->pos())==link&&linkActivated){const auto activate=linkActivated;activate(link);}
}
void NativeRichMessageBody::mouseMoveEvent(QMouseEvent* event){
    NativeTaggedTextEdit::mouseMoveEvent(event);if(contextValid()&&!linkAt(event->pos()).isEmpty())viewport()->setCursor(Qt::PointingHandCursor);
}
void NativeRichMessageBody::contextMenuEvent(QContextMenuEvent* event){
    if(!contextValid()){event->accept();return;}
    // The history host supplies its existing native menu. Do not introduce
    // another platform popup or the input formatting menu in this primitive.
    if(messageContextMenuRequested){const auto show=messageContextMenuRequested;show(event->globalPos());}event->accept();
}

} // namespace telegram_like::client::app_desktop
