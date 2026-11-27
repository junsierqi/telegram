#include "app_desktop/desktop_keys_legend.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/design_tokens.h"
#include <QFile>
#include <QApplication>
#include <QJsonDocument>
#include <QKeySequence>
#include <QKeyEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QScopedValueRollback>
#include <QSvgRenderer>
#include <QTextLayout>
#include <QToolButton>
#include <QtMath>
#include <algorithm>

namespace telegram_like::client::app_desktop {
QJsonObject nativeKeysLegendCatalog(){
    static const auto result=[] {QFile f(":/keys_legend/catalog.json");return f.open(QIODevice::ReadOnly)?QJsonDocument::fromJson(f.readAll()).object():QJsonObject();}();
    return result;
}
QString nativeSettingsHelpText(const char* key){return nativeKeysLegendCatalog()["labels"].toObject()[key].toString();}
namespace {
class LegendHotkey final : public QObject {
public:
    LegendHotkey(QWidget* window,std::function<void()> toggle):QObject(window),window_(window),toggle_(std::move(toggle)){qApp->installEventFilter(this);}
    ~LegendHotkey() override {qApp->removeEventFilter(this);}
protected:
    bool eventFilter(QObject* watched,QEvent* event) override {
        if(event->type()!=QEvent::KeyPress || !window_)return false;
        const auto* key=static_cast<QKeyEvent*>(event);if((key->key()!=Qt::Key_Question && key->text()!="?") || key->modifiers()&(Qt::ControlModifier|Qt::AltModifier|Qt::MetaModifier))return false;
        auto* widget=qobject_cast<QWidget*>(watched);if(!widget || widget->window()!=window_ || QApplication::activeWindow()!=window_)return false;
        const auto* focus=QApplication::focusWidget();if(focus && (focus->inherits("QLineEdit")||focus->inherits("QTextEdit")||focus->inherits("QPlainTextEdit")))return false;
        for(auto* parent=widget;parent;parent=parent->parentWidget())if(dynamic_cast<NativePhotoEditor*>(parent)||dynamic_cast<NativeVideoEditor*>(parent)||parent->objectName()=="photoEditorModal"||parent->objectName()=="videoEditorModal")return false;
        if(!key->isAutoRepeat()&&toggle_)toggle_();return true;
    }
private:QPointer<QWidget> window_;std::function<void()> toggle_;
};
int token(const char* key){return nativeKeysLegendCatalog()["layout"].toObject()[key].toInt();}
QFont legendFont(int pixels,bool bold=false){QFont f("Open Sans");f.setPixelSize(pixels);f.setWeight(bold?QFont::DemiBold:QFont::Normal);return f;}
QColor legendColor(const char* role,const char* fallback){return native_theme_color(role,QColor(fallback));}
QStringList splitCaps(QString text){
    const QRegularExpression names("(?<=^|[+ ])(Up|Down|Left|Right|Space)(?=$|[+,])");
    auto matches=names.globalMatch(text);QString converted;int from=0;
    while(matches.hasNext()) {const auto match=matches.next();converted+=text.mid(from,match.capturedStart()-from);
        const auto name=match.captured(1);converted+=name=="Up"?QString(QChar(0x2191)):name=="Down"?QString(QChar(0x2193)):name=="Left"?QString(QChar(0x2190)):name=="Right"?QString(QChar(0x2192)):nativeSettingsHelpText("lng_keys_legend_space");
        from=match.capturedEnd();}
    converted+=text.mid(from);QStringList result;int start=0;
    while(true){const int next=converted.indexOf('+',start);if(next<0||next+1==converted.size())break;result<<converted.mid(start,next-start);start=next+1;}
    result<<converted.mid(start);return result;
}
QStringList groupCaps(const QVector<QStringList>& parts){
    if(parts.isEmpty())return {};int shared=0;
    while(std::all_of(parts.cbegin(),parts.cend(),[&](const auto& part){return shared+1<part.size()&&part[shared]==parts.front()[shared];}))++shared;
    QStringList result=parts.front().mid(0,shared),tails;
    for(const auto& part:parts){const auto tail=part.mid(shared).join('+');if(!tails.contains(tail))tails<<tail;}
    const auto digit=[](const QString& s){return s.size()==1&&s[0].isDigit();};
    for(int i=0;i<tails.size();){int j=i+1;if(digit(tails[i]))while(j<tails.size()&&digit(tails[j])&&tails[j][0].unicode()==tails[j-1][0].unicode()+1)++j;
        if(j-i>=3)result<<tails[i]+QChar(0x2026)+tails[j-1];else for(int k=i;k<j;++k)result<<tails[k];i=j;}
    return result;
}
int textHeight(const QString& text,int width,const QFont& font){
    if(text.isEmpty())return 0;QTextLayout layout(text,font);layout.beginLayout();qreal height=0;
    while(true){auto line=layout.createLine();if(!line.isValid())break;line.setLineWidth(std::max(1,width));height+=line.height();}
    layout.endLayout();return qCeil(height);
}
void drawText(QPainter& p,const QString& text,int x,int y,int width,const QFont& font){
    if(text.isEmpty())return;QTextLayout layout(text,font);layout.beginLayout();qreal top=0;
    while(true){auto line=layout.createLine();if(!line.isValid())break;line.setLineWidth(std::max(1,width));line.setPosition(QPointF(0,top));top+=line.height();}
    layout.endLayout();layout.draw(&p,QPointF(x,y));
}
struct Cap {QString text;int width=0,height=0;};
Cap makeCap(QString text){
    const QFontMetricsF fm(legendFont(token("CapFont"),true));const int pad=token("CapPadding"),minimum=token("CapMinWidth"),maximum=token("CapMaxWidth"),height=token("CapHeight");
    const int width=std::max(minimum,qCeil(fm.horizontalAdvance(text))+2*pad);
    if(!text.contains('\n')&&width<=maximum)return {text,width,height};
    const int inner=std::max(1,maximum-2*pad);
    const auto measure=[&](const QString& value){return fm.boundingRect(QRectF(0,0,inner,10000),Qt::TextWordWrap|Qt::AlignHCenter,value);};
    const qreal maxHeight=measure("X\nX").height();const auto fits=[&](const QString& value){const auto r=measure(value);return r.width()<=inner&&r.height()<=maxHeight;};
    if(!fits(text)){
        auto flat=text;flat.replace('\n',' ');
        if(fits(flat))text=flat;else {int low=0,high=flat.size();while(low+1<high){int middle=(low+high)/2;if(fits(flat.left(middle)+QChar(0x2026)))low=middle;else high=middle;}
            auto cut=flat.left(low);const auto space=cut.lastIndexOf(' ');text=(space>0?cut.left(space):cut)+QChar(0x2026);}
    }
    const auto bound=measure(text);const int vpad=std::max(0,(height-qRound(fm.height()))/2);
    return {text,std::clamp(qCeil(bound.width())+2*pad,minimum,maximum),std::max(height,qCeil(bound.height())+2*vpad)};
}
}
void installNativeKeysLegendHotkey(QWidget* window,std::function<void()> toggle){new LegendHotkey(window,std::move(toggle));}
QIcon nativeSettingsHelpIcon(const QString& key,const QColor& color){
    QIcon result;const auto mask=nativeKeysLegendCatalog()["masks"].toObject()[key].toObject();if(mask.isEmpty())return result;
    for(int scale:{1,2,3}){
        QImage image;
        if(mask.contains("png")) {image.loadFromData(QByteArray::fromBase64(mask["png"].toArray()[scale-1].toString().toLatin1()));image=desktop_assets::native_grayscale_mask(image,color);image.setDevicePixelRatio(scale);}
        else {QSvgRenderer svg(QByteArray::fromBase64(mask["svg"].toString().toLatin1()));image=QImage(svg.defaultSize()*scale,QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(scale);image.fill(Qt::transparent);QPainter p(&image);svg.render(&p,QRect(QPoint(),svg.defaultSize()));p.setCompositionMode(QPainter::CompositionMode_SourceIn);p.fillRect(QRect(QPoint(),svg.defaultSize()),color);}
        result.addPixmap(QPixmap::fromImage(image));
    }
    return result;
}
struct NativeKeysLegendContent::Impl {
    struct Row {QVector<Cap> caps;QString text,key;int height=0;};
    struct Section {QString title;QVector<Row> rows;bool stick=false;int column=0,top=0,height=0;};
    std::shared_ptr<NativeShortcutBindings> bindings;QVector<Section> sections;
    int capsWidth=0,columns=1,columnWidth=0,textWidth=0,height=0,rows=0;
    bool layingOut=false;
};
NativeKeysLegendContent::NativeKeysLegendContent(std::shared_ptr<NativeShortcutBindings> bindings,QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>()){
    setObjectName("keysLegendContent");impl_->bindings=std::move(bindings);refresh();
}
NativeKeysLegendContent::~NativeKeysLegendContent()=default;
void NativeKeysLegendContent::refresh(){
    auto& d=*impl_;d.sections.clear();d.capsWidth=0;d.rows=0;
    QMap<QKeySequence,QStringList> currents;
    if(d.bindings)for(const auto& entry:d.bindings->entries())for(const auto& key:d.bindings->keys(entry.command)){
        const auto sequence=QKeySequence::fromString(key,QKeySequence::PortableText);
        if(!sequence.isEmpty()&&d.bindings->activeCommands(sequence).contains(entry.command))currents[sequence]<<entry.command;
    }
    const auto commandCaps=[&](const QString& command){for(auto i=currents.cbegin();i!=currents.cend();++i)if(i.value().contains(command))return splitCaps(i.key().toString());return QStringList();};
    QString accessible;
    for(const auto& raw:nativeKeysLegendCatalog()["sections"].toArray()){
        const auto source=raw.toObject();Impl::Section section;section.title=source["title"].toString();section.stick=source["stick_to_previous"].toBool();accessible+=section.title+'\n';
        for(const auto& item:source["rows"].toArray()){
            const auto value=item.toObject();QStringList keys;
            if(value.contains("command"))keys=commandCaps(value["command"].toString());
            else if(value.contains("group")){QVector<QStringList> parts;for(const auto& command:value["group"].toArray()){auto caps=commandCaps(command.toString());if(!caps.isEmpty())parts<<caps;}keys=groupCaps(parts);}
            else for(const auto& cap:value["caps"].toArray())keys<<cap.toString();
            if(keys.isEmpty())continue;
            Impl::Row row;row.text=value["text"].toString();row.key=value["text_key"].toString();int width=0;
            for(const auto& text:keys){auto cap=makeCap(text);width+=cap.width+token("CapSkip");row.caps<<cap;}
            d.capsWidth=std::max(d.capsWidth,width-token("CapSkip"));accessible+=keys.join('+')+": "+row.text+'\n';section.rows<<row;++d.rows;
        }
        d.sections<<section;
    }
    setAccessibleName(nativeSettingsHelpText("lng_keys_legend_title"));setAccessibleDescription(accessible);layoutForWidth(width());update();
}
int NativeKeysLegendContent::layoutForWidth(int width){
    auto& d=*impl_;const QScopedValueRollback guard(d.layingOut,true);const int padding=token("PanelPadding"),gap=token("ColumnGap"),available=width-2*padding;
    d.columns=std::clamp((available+gap)/(token("ColumnMin")+gap),1,3);
    d.columnWidth=std::max(1,(available-(d.columns-1)*gap)/d.columns);
    d.textWidth=std::clamp(d.columnWidth-d.capsWidth-token("TextSkip"),token("TextMinWidth"),token("TextWidth"));
    QVector<int> heights(d.columns,0);
    for(int i=0;i<d.sections.size();++i){auto& section=d.sections[i];int height=textHeight(section.title,d.columnWidth,legendFont(token("TitleFont"),true))+token("TitleSkip");
        for(auto& row:section.rows){int capsHeight=token("CapHeight");for(const auto& cap:row.caps)capsHeight=std::max(capsHeight,cap.height);row.height=std::max(capsHeight,textHeight(row.text,d.textWidth,legendFont(13)));height+=row.height+token("RowSkip");}
        section.height=height-token("RowSkip");int column=0;
        if(section.stick&&i>0)column=d.sections[i-1].column;else for(int j=1;j<d.columns;++j)if(heights[j]<heights[column])column=j;
        section.column=column;section.top=heights[column]+(heights[column]>0?token("SectionSkip"):0);heights[column]=section.top+section.height;
    }
    d.height=*std::max_element(heights.cbegin(),heights.cend())+padding;
    if(height()!=d.height)setFixedHeight(d.height);update();return d.height;
}
int NativeKeysLegendContent::columnCount()const{return impl_->columns;}
int NativeKeysLegendContent::rowCount()const{return impl_->rows;}
QJsonArray NativeKeysLegendContent::layoutSnapshot()const{
    QJsonArray result;for(const auto& section:impl_->sections){QJsonArray rows;
        for(const auto& row:section.rows){QJsonArray caps;for(const auto& cap:row.caps)caps<<QJsonObject{{"text",cap.text},{"width",cap.width},{"height",cap.height}};
            rows<<QJsonObject{{"key",row.key},{"text",row.text},{"caps",caps},{"height",row.height}};}
        result<<QJsonObject{{"title",section.title},{"column",section.column},{"top",section.top},{"height",section.height},{"rows",rows}};}
    return result;
}
void NativeKeysLegendContent::resizeEvent(QResizeEvent* event){QWidget::resizeEvent(event);if(!impl_->layingOut)layoutForWidth(width());}
void NativeKeysLegendContent::paintEvent(QPaintEvent*){
    auto& d=*impl_;QPainter p(this);p.fillRect(rect(),legendColor("windowBg","#ffffff"));p.setRenderHint(QPainter::Antialiasing);
    for(const auto& section:d.sections){const int left=token("PanelPadding")+section.column*(d.columnWidth+token("ColumnGap"));int top=section.top;
        p.setPen(legendColor("windowActiveTextFg","#168acd"));drawText(p,section.title,left,top,d.columnWidth,legendFont(token("TitleFont"),true));
        top+=textHeight(section.title,d.columnWidth,legendFont(token("TitleFont"),true))+token("TitleSkip");
        for(const auto& row:section.rows){int x=left;
            for(const auto& cap:row.caps){const QRect rect(x,top+(row.height-cap.height)/2,cap.width,cap.height);p.setPen(QPen(legendColor("windowSubTextFg","#999999"),1));p.setBrush(legendColor("windowBgOver","#f1f1f1"));p.drawRoundedRect(QRectF(rect).adjusted(.5,.5,-.5,-.5),token("CapRadius"),token("CapRadius"));p.setPen(legendColor("windowFg","#222222"));p.setFont(legendFont(token("CapFont"),true));p.drawText(rect.adjusted(token("CapPadding"),0,-token("CapPadding"),0),Qt::AlignCenter|Qt::TextWordWrap,cap.text);x+=cap.width+token("CapSkip");}
            p.setPen(legendColor("boxTextFg","#222222"));const int h=textHeight(row.text,d.textWidth,legendFont(13));drawText(p,row.text,left+d.capsWidth+token("TextSkip"),top+(row.height-h)/2,d.textWidth,legendFont(13));top+=row.height+token("RowSkip");
        }
    }
}
NativeKeysLegendDialog::NativeKeysLegendDialog(std::shared_ptr<NativeShortcutBindings> bindings,QWidget* parent,QScrollArea* scroll,QToolButton* close)
:NativeResponsiveDialog(parent),scroll_(scroll?scroll:new QScrollArea(this)),content_(new NativeKeysLegendContent(std::move(bindings))),close_(close?close:new QToolButton(this)){
    setObjectName("keysLegendModal");setWindowTitle(nativeSettingsHelpText("lng_keys_legend_title"));setAttribute(Qt::WA_DeleteOnClose);
    scroll_->setParent(this);scroll_->setObjectName("keysLegendScroll");scroll_->setFrameShape(QFrame::NoFrame);scroll_->setWidgetResizable(true);scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);scroll_->setWidget(content_);
    const auto bg=legendColor("windowBg","#ffffff");setAutoFillBackground(true);auto colors=palette();colors.setColor(QPalette::Window,bg);colors.setColor(QPalette::Base,bg);setPalette(colors);scroll_->viewport()->setAutoFillBackground(true);scroll_->viewport()->setPalette(colors);
    close_->setParent(this);close_->setObjectName("keysLegendClose");close_->setAccessibleName("Close");close_->setFixedSize(token("CloseButtonSize"),token("CloseButtonSize"));close_->setIconSize(QSize(24,24));close_->setProperty("nativeBoxTitleControl",true);close_->setAutoRaise(true);
    if(close_->icon().isNull())close_->setIcon(desktop_assets::native_icon("close",24,legendColor("boxTitleCloseFg","#999999")));
    connect(close_,&QToolButton::clicked,this,&QDialog::reject);
}
QSize NativeKeysLegendDialog::nativeSizeForParent(QSize parentSize){
    const int margin=parentSize.width()<token("CompactWidth")?0:token("OuterMargin"),padding=token("PanelPadding"),gap=token("ColumnGap");
    const auto maxWidth=[&](int columns){return 2*padding+columns*token("ColumnMax")+(columns-1)*gap;};
    int width=std::max(1,std::min(parentSize.width()-2*margin,maxWidth(3)));
    const int count=std::clamp((width-2*padding+gap)/(token("ColumnMin")+gap),1,3);width=std::min(width,maxWidth(count));
    return QSize(width,std::max(1,std::min(parentSize.height()-2*margin,token("HeaderHeight")+content_->layoutForWidth(width))));
}
void NativeKeysLegendDialog::resizeEvent(QResizeEvent* event){QDialog::resizeEvent(event);scroll_->setGeometry(0,token("HeaderHeight"),width(),std::max(0,height()-token("HeaderHeight")));content_->layoutForWidth(scroll_->viewport()->width());close_->move(width()-token("CloseSkip")-close_->width(),(token("HeaderHeight")-close_->height())/2);close_->raise();}
void NativeKeysLegendDialog::paintEvent(QPaintEvent*){QPainter p(this);p.fillRect(rect(),legendColor("windowBg","#ffffff"));p.setFont(legendFont(token("HeaderFont"),true));p.setPen(legendColor("windowFg","#222222"));p.drawText(QRect(token("PanelPadding"),0,width()-2*token("PanelPadding")-close_->width()-token("TextSkip"),token("HeaderHeight")),Qt::AlignLeft|Qt::AlignVCenter,nativeSettingsHelpText("lng_keys_legend_title"));}
} // namespace telegram_like::client::app_desktop
