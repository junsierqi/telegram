#include "app_desktop/desktop_business.h"
#include "app_desktop/desktop_template_history.h"
#include <QStackedWidget>
#include <QLabel>
#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/design_tokens.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_premium.h"
#include "app_desktop/localization/language_resources.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTextLayout>
#include <QTextDocument>
#include <QAbstractTextDocumentLayout>
#include <QSvgRenderer>
#include <QVBoxLayout>
#include <QLocale>
#include <QUuid>
#include <QPainter>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QtMath>
#include <algorithm>

namespace telegram_like::client::app_desktop {
namespace {
constexpr int Day=1440,Week=7*Day,NextDay=360;
const QJsonObject& businessCatalog(){static const auto c=[] {QFile f(":/business/catalog.json");if(!f.open(QIODevice::ReadOnly))return QJsonObject();return QJsonDocument::fromJson(f.readAll()).object();}();return c;}
QString business_format(const char* key, const std::map<std::string, std::string>& arguments = {}) {
    return native_language_format(key, businessCatalog()["labels"].toObject()[key].toString(), arguments);
}
NativeBusinessIntervals merge(NativeBusinessIntervals values){
    std::sort(values.begin(),values.end(),[](auto a,auto b){return a.start<b.start;});NativeBusinessIntervals result;
    for(const auto value:values){if(value.start>=value.end)continue;if(!result.empty()&&value.start<=result.back().end)result.back().end=std::max(result.back().end,value.end);else result.push_back(value);}return result;
}
QColor businessColor(const char* key,bool muted=false){return native_theme_color(key,QColor(muted?design::active_theme().text_secondary:design::active_theme().text_primary));}
}
NativeBusinessIntervals nativeBusinessNormalize(NativeBusinessIntervals values,bool weekly){
    if(!weekly)return merge(std::move(values));
    NativeBusinessIntervals result;
    for(auto v:values){v.start=std::clamp(v.start,0,Week);v.end=std::clamp(v.end,0,Week+NextDay);if(v.start>=v.end)continue;if(v.end>Week){result.push_back({0,v.end-Week});v.end=Week;}if(v.start<v.end)result.push_back(v);}
    return merge(std::move(result));
}
NativeBusinessIntervals nativeBusinessDay(const NativeBusinessIntervals& week,int day){
    if(day<0||day>=7)return{};NativeBusinessIntervals values;
    for(const auto v:week)for(int shift:{-Week,0,Week}){
        const int start=std::max(v.start+shift,(day-1)*Day)-day*Day,end=std::min(v.end+shift,(day+2)*Day)-day*Day;
        if(start<end)values.push_back({start,end});
    }
    values=merge(std::move(values));values.erase(std::remove_if(values.begin(),values.end(),[](auto v){return v.end<=0||v.start>=Day;}),values.end());
    if(!values.empty()&&values.back().start<=0&&values.back().end>=Day)values.back()={0,Day};
    else if(!values.empty()&&values.back().end>Day+NextDay)values.back().end=Day;
    if(!values.empty()&&values.front().start<=0){if(values.front().start<0&&values.front().end<=NextDay&&values.front().start>-Day)values.removeFirst();else{values.front().start=0;values.front().end=std::min(Day,values.front().end);if(values.front().start>=values.front().end)values.removeFirst();}}
    return values;
}
NativeBusinessIntervals nativeBusinessReplaceDay(const NativeBusinessIntervals& week,int day,NativeBusinessIntervals replacement){
    if(day<0||day>=7)return week;const int start=day*Day,end=start+Day;NativeBusinessIntervals result;
    const auto normalized=nativeBusinessNormalize(week,true);
    for(const auto v:normalized){
        // A normalized Sunday overnight tail is stored at the week's front.
        if(day==6&&normalized.size()>1&&normalized.back().start>=start
            &&normalized.back().end==Week&&v.start==0&&v.end<=NextDay)continue;
        if(v.end<=start||v.start>=end){result.push_back(v);continue;}
        // The <=06:00 continuation belongs to the preceding business day.
        if(v.end<=start+NextDay&&(v.start<start||(!day&&v.start==0&&!normalized.empty()&&normalized.back().end>=Week))){result.push_back(v);continue;}
        if(v.start>=start&&v.start<end&&v.end<=end+NextDay)continue;
        // Retain both sides of a merged multi-day interval.
        if(v.start<start)result.push_back({v.start,start});if(v.end>end)result.push_back({end,v.end});
    }
    for(auto v:replacement){v.start=std::clamp(v.start,0,Day-1);v.end=std::clamp(v.end,0,Day+NextDay);if(v.start<v.end)result.push_back({start+v.start,start+v.end});}
    return nativeBusinessNormalize(std::move(result),true);
}
bool nativeBusinessFullDay(const NativeBusinessIntervals& values){return !values.empty()&&values.front().start==0&&(values.front().end==Day||values.front().end==Day-1);}
bool nativeBusinessCanAdd(const NativeBusinessIntervals& values){return values.empty()||values.back().end+1<Day;}
NativeBusinessIntervals nativeBusinessAddInterval(NativeBusinessIntervals values){
    if(values.empty())values.push_back({480,1200});else if(nativeBusinessCanAdd(values)){const int last=values.back().end,from=std::max(std::min(last+30,Day-30),last+1);values.push_back({from,from+240});}return values;
}
QString nativeBusinessLabel(const char* key){return native_language_text(key,businessCatalog()["labels"].toObject()[key].toString());}
QString nativeBusinessTime(int minute,bool explicitNextDay){
    const bool next = minute > Day || (explicitNextDay && minute == Day);
    const int value = minute >= Day ? minute - Day : minute;
    const auto time = QString("%1:%2").arg(value / 60, 2, 10, QChar('0')).arg(value % 60, 2, 10, QChar('0'));
    return next ? business_format("lng_hours_next_day", {{"time", time.toUtf8().toStdString()}}) : time;
}
QString nativeBusinessDayStatus(const NativeBusinessIntervals& values){
    if(values.empty())return nativeBusinessLabel("lng_hours_closed");if(nativeBusinessFullDay(values))return nativeBusinessLabel("lng_hours_open_full");QStringList lines;for(auto v:values)lines.push_back(nativeBusinessTime(v.start)+" - "+nativeBusinessTime(v.end));return lines.join(", ");
}
QString nativeBusinessTimezoneName(const NativeBusinessTimezone& zone){const qint64 offset=zone.utcOffset;const auto absolute=qAbs(offset);return QString("(UTC%1%2:%3) %4").arg(offset<0?"-":"+").arg(absolute/3600).arg((absolute%3600)/60,2,10,QChar('0')).arg(zone.name);}

QString nativeBusinessCount(const char* key,int count){auto value=nativeBusinessLabel(key);if(value.isEmpty())value=nativeBusinessLabel((QByteArray(key)+(count==1?"#one":"#other")).constData());return value.replace("{count}",QString::number(count));}

QString nativeBusinessTemplateTitle(const QString& name){
    return name=="hello"?nativeBusinessLabel("lng_greeting_title")
        :name=="away"?nativeBusinessLabel("lng_away_title"):"/"+name;
}
namespace {
class BusinessTemplateEmpty final:public QWidget {
public:
    explicit BusinessTemplateEmpty(QString name,QWidget* parent):QWidget(parent),name_(std::move(name)){
        setObjectName("businessTemplateEmpty");setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        const auto prefix=name_=="hello"?"lng_greeting_empty_":name_=="away"?"lng_away_empty_":"lng_replies_empty_";
        const auto title=nativeBusinessLabel((QByteArray(prefix)+"title").constData());
        auto about=nativeBusinessLabel((QByteArray(prefix)+"about").constData()).toHtmlEscaped();
        about.replace("{shortcut}","<b>"+QString("/"+name_).toHtmlEscaped()+"</b>");
        setAccessibleName(title);setAccessibleDescription(nativeBusinessLabel((QByteArray(prefix)+"about").constData()).replace("{shortcut}","/"+name_));
        text_.setDocumentMargin(0);QFont f("Open Sans");f.setPixelSize(businessCatalog()["quick_replies"].toObject()["text_font"].toInt(13));text_.setDefaultFont(f);
        text_.setHtml("<b>"+title.toHtmlEscaped()+"</b><br><br>"+about.replace("\n","<br>"));
    }
protected:
    void paintEvent(QPaintEvent* event)override{
        const auto& theme=design::active_theme();const bool dark=design::active_theme_variant()==design::ThemeVariant::Tinted||design::active_theme_variant()==design::ThemeVariant::Night;
        QPainter p(this);desktop_assets::paint_native_wallpaper(p,rect(),event->rect(),dark,QColor(theme.app_background));p.setRenderHint(QPainter::Antialiasing);
        const int bubbleWidth=std::min(264,std::max(1,width()-16));int low=std::min(66,std::max(1,bubbleWidth-20)),high=std::max(low,bubbleWidth-20);
        const auto heightForWidth=[this](int width){text_.setTextWidth(width);return qCeil(text_.size().height());};
        const int desired=heightForWidth(high);while(high-low>1){const int mid=(low+high)/2;if(heightForWidth(mid)>desired)low=mid;else high=mid;}
        const int textHeight=heightForWidth(high),bubbleHeight=20+60+16+textHeight+16;
        const QRect bubble((width()-bubbleWidth)/2,std::max(0,(height()-bubbleHeight)/3),bubbleWidth,bubbleHeight);
        setProperty("businessEmptyBubble",bubble);setProperty("businessEmptyTextWidth",high);setProperty("businessEmptyTextHeight",textHeight);
        QFont service("Open Sans");service.setPixelSize(13);service.setWeight(QFont::DemiBold);const qreal radius=(3+QFontMetrics(service).height()+4)/2.;
        p.setPen(Qt::NoPen);p.setBrush(native_theme_color("msgServiceBg",QColor(80,100,80,140)));p.drawRoundedRect(bubble,radius,radius);
        const auto foreground=native_theme_color("msgServiceFg",Qt::white);QPixmap icon;
        const int scale=std::clamp(qCeil(devicePixelRatioF()),1,3);
        if(name_=="hello"){
            QPixmap image(56*scale,52*scale);image.setDevicePixelRatio(scale);image.fill(Qt::transparent);
            QPainter render(&image);QSvgRenderer svg(QByteArray::fromBase64(businessCatalog()["template_welcome_svg"].toString().toLatin1()));svg.render(&render,QRectF(0,0,56,52));render.end();
            QPainter tint(&image);tint.setCompositionMode(QPainter::CompositionMode_SourceIn);tint.fillRect(image.rect(),foreground);tint.end();icon=image;
        }else{
            const auto key=name_=="away"?"template-away":"template-replies";const auto values=businessCatalog()["masks"].toObject()[key].toArray();
            if(values.size()>=scale){QImage mask;mask.loadFromData(QByteArray::fromBase64(values[scale-1].toString().toLatin1()));auto tinted=desktop_assets::native_grayscale_mask(mask,foreground);tinted.setDevicePixelRatio(scale);icon=QPixmap::fromImage(tinted);}
        }
        if(!icon.isNull())p.drawPixmap(bubble.x()+(bubble.width()-qRound(icon.width()/icon.devicePixelRatioF()))/2,bubble.y()+20+(name_=="hello"?4:0),icon);
        QAbstractTextDocumentLayout::PaintContext context;context.palette.setColor(QPalette::Text,foreground);
        p.save();p.translate(bubble.x()+(bubble.width()-high)/2,bubble.y()+20+60+16);text_.documentLayout()->draw(&p,context);p.restore();
    }
private:
    QString name_;QTextDocument text_;
};
}
NativeBusinessTemplateEditor::NativeBusinessTemplateEditor(QString name,QWidget* parent):QWidget(parent){
    setObjectName("businessTemplateEditor");setMinimumWidth(0);auto* root=new QVBoxLayout(this);root->setContentsMargins(0,0,0,0);root->setSpacing(0);
    pages_=new QStackedWidget(this);pages_->setObjectName("businessTemplatePages");empty_=new BusinessTemplateEmpty(name,pages_);history_=new NativeTemplateHistory(pages_);pages_->addWidget(empty_);pages_->addWidget(history_);root->addWidget(pages_,1);auto* controls=new QWidget(this);controls_=controls;controls->setObjectName("businessTemplateComposerBar");controls->setAutoFillBackground(true);auto palette=controls->palette();palette.setColor(QPalette::Window,native_theme_color("historyComposeAreaBg",QColor(design::active_theme().surface)));controls->setPalette(palette);
    bar_=new QHBoxLayout(controls);bar_->setContentsMargins(2,9,2,9);bar_->setSpacing(0);
    composer_=new ComposerField(controls);composer_->setObjectName("businessTemplateComposer");composer_->setHeightRange(36,224);composer_->setSendOnEnter(true);composer_->setMinimumWidth(0);
    const auto key=name=="hello"?"lng_greeting_message_placeholder":name=="away"?"lng_away_message_placeholder":"lng_replies_message_placeholder";composer_->setPlaceholderText(nativeBusinessLabel(key));composer_->setAccessibleName(nativeBusinessLabel(key));
    QFont font("Open Sans");font.setPixelSize(businessCatalog()["quick_replies"].toObject()["text_font"].toInt(13));composer_->setFont(font);
    const auto foreground=native_theme_color("historyComposeAreaFg",QColor(design::active_theme().text_primary));auto inputPalette=composer_->palette();inputPalette.setColor(QPalette::Text,foreground);inputPalette.setColor(QPalette::PlaceholderText,native_theme_color("placeholderFg",QColor(design::active_theme().text_muted)));composer_->setPalette(inputPalette);
    composer_->setStyleSheet(QString("QTextEdit {background:transparent;border:none;padding:4px 0;color:%1;placeholder-text-color:%2;}").arg(foreground.name(),inputPalette.color(QPalette::PlaceholderText).name()));bar_->addWidget(composer_,1,Qt::AlignBottom);root->addWidget(controls);
    restriction_=new QLabel(this);restriction_->setObjectName("businessTemplateWriteRestriction");restriction_->setFixedHeight(46);restriction_->setContentsMargins(2,0,2,0);restriction_->setWordWrap(true);restriction_->setAlignment(Qt::AlignLeft|Qt::AlignVCenter);restriction_->setFont(font);restriction_->setStyleSheet(QString("background:%1;color:%2;").arg(native_theme_color("historyComposeAreaBg",QColor(design::active_theme().surface)).name(),native_theme_color("placeholderFg",QColor(design::active_theme().text_muted)).name()));restriction_->hide();root->addWidget(restriction_);
}
bool NativeBusinessTemplateEditor::setMessages(QVector<NativeTemplateMessage> messages){const bool empty=messages.empty();if(!history_->setMessages(std::move(messages)))return false;pages_->setCurrentWidget(empty?empty_:history_);return true;}
void NativeBusinessTemplateEditor::setTemplateName(QString name){
    const bool active=pages_->currentWidget()==empty_;auto* old=empty_;pages_->removeWidget(old);empty_=new BusinessTemplateEmpty(name,pages_);pages_->insertWidget(0,empty_);if(active)pages_->setCurrentWidget(empty_);delete old;
    composer_->setPlaceholderText(nativeBusinessLabel(name=="hello"?"lng_greeting_message_placeholder":name=="away"?"lng_away_message_placeholder":"lng_replies_message_placeholder"));composer_->setAccessibleName(composer_->placeholderText());
}
void NativeBusinessTemplateEditor::setWriteRestriction(QString text){const bool restricted=!text.isEmpty();restriction_->setText(text);restriction_->setVisible(restricted);controls_->setVisible(!restricted);}

bool nativeBusinessShortcutNameValid(const QString& name){if(name.isEmpty()||name.size()>32)return false;for(auto ch:name)if(!ch.isLetterOrNumber()&&ch!=QChar('_')&&ch.unicode()!=0x200c&&ch.unicode()!=0x00b7&&(ch.unicode()<0x0d80||ch.unicode()>0x0dff))return false;return true;}
QVector<NativeBusinessShortcut> nativeBusinessVisibleShortcuts(const QVector<NativeBusinessShortcut>& shortcuts){QVector<NativeBusinessShortcut> result;for(auto it=shortcuts.crbegin();it!=shortcuts.crend();++it)if(it->count>0)result.push_back(*it);return result;}
QString nativeBusinessEmplaceShortcut(QVector<NativeBusinessShortcut>& shortcuts,const QString& name){if(!nativeBusinessShortcutNameValid(name))return{};for(const auto& shortcut:shortcuts)if(shortcut.name==name)return shortcut.id;const auto id="local:"+QUuid::createUuid().toString(QUuid::WithoutBraces);shortcuts.push_back({id,name,0});return id;}
namespace {
// settings_common.cpp CreateRightLabel: retain the complete value, allowing
// the title to wrap or moving the value below it. Existing row input/ripple
// behavior stays in NativeSettingsRow; other callers retain their own layout.
class BusinessShortcutRow final:public NativeSettingsRow {
public:
    BusinessShortcutRow(QString name,QString count):NativeSettingsRow(std::move(name),std::move(count)){
        setProperty("nativeSettingsCustomLabel",true);setProperty("nativeSettingsCustomValue",true);setMinimumHeight(0);setMaximumHeight(QWIDGETSIZE_MAX);auto policy=QSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);policy.setHeightForWidth(true);setSizePolicy(policy);
    }
    bool hasHeightForWidth()const override{return true;}
    int heightForWidth(int width)const override{return measure(width).height;}
    QSize sizeHint()const override{return{364,heightForWidth(364)};}
    QSize minimumSizeHint()const override{return{120,38};}
protected:
    void resizeEvent(QResizeEvent* event)override{NativeSettingsRow::resizeEvent(event);const auto m=measure(width());setProperty("businessShortcutValueBelow",!m.side);setProperty("businessShortcutValueHeight",m.valueHeight);setProperty("businessShortcutValueLines",m.valueHeight/QFontMetrics(font()).height());if(height()!=m.height||minimumHeight()!=m.height)setFixedHeight(m.height);}
    void paintEvent(QPaintEvent* event)override{
        NativeSettingsRow::paintEvent(event);const auto m=measure(width());QPainter painter(this);const bool over=underMouse()||isDown()||property("nativeSettingsKeyboardSelected").toBool();painter.setPen(isEnabled()?native_theme_color(over?"windowFgOver":"windowFg",QColor(design::active_theme().text_primary)):palette().color(QPalette::Disabled,QPalette::Text));auto name=lines(text(),m.nameWidth);name->draw(&painter,QPointF(layoutDirection()==Qt::RightToLeft?width()-22-m.nameWidth:22,10));painter.setPen(isEnabled()?native_theme_color("windowActiveTextFg",QColor(design::active_theme().primary)):palette().color(QPalette::Disabled,QPalette::Text));auto count=lines(value(),m.valueWidth);count->draw(&painter,QPointF(layoutDirection()==Qt::RightToLeft?23:width()-23-m.valueWidth,m.side?10+(height()-38)/2:height()-8-m.valueHeight));
    }
private:
    struct Metrics {int nameWidth,valueWidth,valueHeight,height;bool side;};
    static QFont font(){QFont font("Open Sans");font.setPixelSize(14);return font;}
    std::unique_ptr<QTextLayout> lines(const QString& text,int width)const{auto result=std::make_unique<QTextLayout>(text,font());QTextOption option;option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);option.setTextDirection(layoutDirection());option.setAlignment(layoutDirection()==Qt::RightToLeft?Qt::AlignRight:Qt::AlignLeft);result->setTextOption(option);result->beginLayout();int y=0;for(;;){auto line=result->createLine();if(!line.isValid())break;line.setLineWidth(std::max(1,width));line.setPosition(QPointF(0,y));y+=QFontMetrics(font()).height();}result->endLayout();return result;}
    int naturalWidth(const QString& text)const{const auto layout=lines(text,1<<20);return layout->lineCount()?qCeil(layout->lineAt(0).naturalTextWidth()):0;}
    Metrics measure(int width)const{const QFontMetrics metrics(font());const int full=std::max(1,width-22-22-23),textWidth=naturalWidth(text()),natural=naturalWidth(value());int widest=0;for(const auto& word:text().split(' ',Qt::SkipEmptyParts))widest=std::max(widest,naturalWidth(word));const bool side=textWidth+natural<=full||natural<=full-std::max(widest,full/3);const int valueWidth=side?natural:std::min(natural,full+22),nameWidth=std::max(1,width-44-(side?23+valueWidth:0)),lineHeight=metrics.height(),nameHeight=std::max(20,lines(text(),nameWidth)->lineCount()*lineHeight),valueHeight=lines(value(),std::max(1,valueWidth))->lineCount()*lineHeight;return{nameWidth,valueWidth,valueHeight,10+nameHeight+8+(side?0:valueHeight),side};}
};
}
NativeBusinessQuickReplies::NativeBusinessQuickReplies(QWidget* parent):QWidget(parent),add_(new NativeSettingsRow(nativeBusinessLabel("lng_replies_add"))),separator_(new QWidget()),rows_(new QWidget()){
    setObjectName("businessQuickRepliesContent");auto* body=new QVBoxLayout(this);body->setContentsMargins(0,0,0,0);body->setSpacing(0);body->addWidget(nativeBusinessCover("writing",nativeBusinessLabel("lng_replies_about")));body->addSpacing(6);add_->setObjectName("businessQuickRepliesAdd");body->addWidget(add_);
    auto* bar=new QVBoxLayout(separator_);bar->setContentsMargins(0,0,0,0);bar->setSpacing(0);bar->addSpacing(6);bar->addWidget(createNativePromoDivider(separator_));bar->addSpacing(6);body->addWidget(separator_);auto* rows=new QVBoxLayout(rows_);rows->setContentsMargins(0,0,0,0);rows->setSpacing(0);body->addWidget(rows_);
    connect(add_,&QPushButton::clicked,this,[this]{if(addRequested)addRequested();});setShortcuts({});
}
QStringList NativeBusinessQuickReplies::visibleIds()const{QStringList result;for(const auto& shortcut:nativeBusinessVisibleShortcuts(shortcuts_))result.push_back(shortcut.id);return result;}
void NativeBusinessQuickReplies::setShortcuts(QVector<NativeBusinessShortcut> shortcuts,int limit){
    limit=std::max(0,limit);if(shortcuts_==shortcuts&&limit_==limit)return;shortcuts_=std::move(shortcuts);limit_=limit;const auto visible=nativeBusinessVisibleShortcuts(shortcuts_);add_->setVisible(visible.size()<limit_);separator_->setVisible(!visible.empty()&&visible.size()<limit_);auto* body=static_cast<QVBoxLayout*>(rows_->layout());while(auto* item=body->takeAt(0)){delete item->widget();delete item;}
    for(const auto& shortcut:visible){auto* row=new BusinessShortcutRow('/'+shortcut.name,nativeBusinessCount("lng_forum_messages",shortcut.count));row->setObjectName("businessShortcutRow_"+shortcut.id);row->setProperty("businessShortcutId",shortcut.id);body->addWidget(row);connect(row,&QPushButton::clicked,this,[this,id=shortcut.id]{if(shortcutRequested)shortcutRequested(id);});row->show();}body->invalidate();body->activate();rows_->updateGeometry();if(layout())layout()->invalidate();updateGeometry();
}
QVector<int> nativeBusinessPeriods(int current){QVector<int> result{7,14,21,28};if(current>0&&!result.contains(current)){result.push_back(current);std::sort(result.begin(),result.end());}return result;}
qint64 nativeBusinessMinimumDate(){return QDateTime(QDate(2013,8,1),QTime(0,0)).toMSecsSinceEpoch();}
qint64 nativeBusinessMaximumDate(){return(QDateTime::currentDateTime().addYears(1).toMSecsSinceEpoch()/1000-1)*1000;}
void NativeBusinessAutomationDraft::normalize(qint64 now){days=std::max(1,days);recipients.normalize();if(start<nativeBusinessMinimumDate()||end<nativeBusinessMinimumDate()+3600000||start>=end){start=std::max(now,nativeBusinessMinimumDate());end=start+86400000;}}
void NativeBusinessRecipients::normalize(){included.users.removeDuplicates();excluded.users.removeDuplicates();if(included.empty())allExcept=true;}
void NativeBusinessRecipients::setChats(bool include,NativeBusinessChats value){value.users.removeDuplicates();if(include){included=std::move(value);if(!included.empty())excluded.types.clear();}else{excluded=std::move(value);if(!excluded.empty())included={};}normalize();}
QString nativeBusinessChatKey(NativeBusinessChatType type){switch(type){case NativeBusinessChatType::NewChats:return"new";case NativeBusinessChatType::ExistingChats:return"existing";case NativeBusinessChatType::Contacts:return"contacts";case NativeBusinessChatType::NonContacts:return"noncontacts";}return{};}
QString nativeBusinessChatName(NativeBusinessChatType type){const char* key="";switch(type){case NativeBusinessChatType::NewChats:key="lng_filters_type_new";break;case NativeBusinessChatType::ExistingChats:key="lng_filters_type_existing";break;case NativeBusinessChatType::Contacts:key="lng_filters_type_contacts";break;case NativeBusinessChatType::NonContacts:key="lng_filters_type_non_contacts";break;}return nativeBusinessLabel(key);}
QIcon nativeBusinessActionIcon(const QString& key,const QColor& color,qreal dpr){const int scale=std::clamp(qCeil(dpr),1,3);const auto bytes=businessCatalog()["masks"].toObject()[key].toArray();if(bytes.size()<scale)return{};QImage image;image.loadFromData(QByteArray::fromBase64(bytes[scale-1].toString().toLatin1()));image=desktop_assets::native_grayscale_mask(image,color);image.setDevicePixelRatio(scale);return QIcon(QPixmap::fromImage(image));}
QIcon nativeBusinessRecipientAction(bool include,qreal dpr){auto icon=nativeBusinessActionIcon(include?"add":"remove",native_theme_color("windowFgActive",Qt::white),dpr);const auto size=icon.actualSize(QSize(100,100));QPixmap result(qCeil(size.width()*dpr),qCeil(size.height()*dpr));result.setDevicePixelRatio(dpr);result.fill(Qt::transparent);QPainter p(&result);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);p.setBrush(native_theme_color("windowBgActive",QColor("#168acd")));p.drawEllipse(QRectF(QPointF(),QSizeF(size)));icon.paint(&p,QRect(QPoint(),size));return QIcon(result);}
QPixmap nativeBusinessCategoryAvatar(NativeBusinessChatType type,qreal dpr){const int id=type==NativeBusinessChatType::NewChats?5:type==NativeBusinessChatType::ExistingChats?8:type==NativeBusinessChatType::Contacts?4:7;QPixmap result(qCeil(34*dpr),qCeil(34*dpr));result.setDevicePixelRatio(dpr);result.fill(Qt::transparent);QPainter p(&result);p.setRenderHint(QPainter::Antialiasing);QLinearGradient gradient(0,0,0,34);gradient.setColorAt(0,native_theme_color(QString("historyPeer%1UserpicBg").arg(id).toUtf8().constData(),QColor("#62b5e5")));gradient.setColorAt(1,native_theme_color(QString("historyPeer%1UserpicBg2").arg(id).toUtf8().constData(),QColor("#3e9cda")));p.setPen(Qt::NoPen);p.setBrush(gradient);p.drawEllipse(QRectF(0,0,34,34));const auto icon=nativeBusinessActionIcon(nativeBusinessChatKey(type),native_theme_color("historyPeerUserpicFg",Qt::white),dpr);const auto actual=icon.actualSize(QSize(34,34));icon.paint(&p,QRect((34-actual.width())/2,(34-actual.height())/2,actual.width(),actual.height()));return result;}
QString nativeBusinessDateTime(QDateTime value, QDate today) {
    const auto date = value.date();
    const auto greater = [](QDate a, QDate b) {
        return a.year() == b.year() + 1 && a.month() + 12 > b.month() + 3;
    };
    const bool year = date.year() != today.year()
        && (std::abs(date.year() - today.year()) > 1 || greater(date, today) || greater(today, date));
    const auto month_key = QString("lng_month%1_small").arg(date.month()).toUtf8();
    std::map<std::string, std::string> arguments{
        {"month", business_format(month_key.constData()).toUtf8().toStdString()},
        {"day", QString::number(date.day()).toStdString()}};
    if (year) {
        arguments.emplace("year", QString::number(date.year()).toStdString());
    }
    const auto text = business_format(year ? "lng_month_day_year" : "lng_month_day", arguments);
    return business_format("lng_mediaview_date_time", {{"date", text.toUtf8().toStdString()},
        {"time", QLocale().toString(value.time(), QLocale::ShortFormat).toUtf8().toStdString()}});
}

namespace {
QFont captionFont(){QFont result("Open Sans");result.setPixelSize(13);return result;}
class BusinessCaption final:public QWidget {
public:
    BusinessCaption(QString text,QMargins padding,bool centered,QWidget* parent):QWidget(parent),text_(std::move(text)),padding_(padding),centered_(centered){auto policy=QSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);policy.setHeightForWidth(true);setSizePolicy(policy);setAccessibleName(text_);}
    bool hasHeightForWidth()const override{return true;}
    int heightForWidth(int width)const override{return measure(std::max(1,width-padding_.left()-padding_.right()))+padding_.top()+padding_.bottom();}
    QSize sizeHint()const override{return{200+padding_.left()+padding_.right(),heightForWidth(392)};}
protected:
    void paintEvent(QPaintEvent*)override{const int available=std::max(1,width()-padding_.left()-padding_.right());int use=available;if(centered_&&QFontMetrics(captionFont()).horizontalAdvance(text_)>available){int small=std::min(available,std::max(available/2,200)),large=available;const int height=measure(large);while(large-small>1){const int mid=(large+small)/2;if(measure(mid)>height)small=mid;else large=mid;}use=large;}QPainter p(this);p.setPen(businessColor("windowSubTextFg",true));auto layout=makeLayout(use);layout->draw(&p,QPointF(padding_.left()+(available-use)/2.,padding_.top()));}
private:
    std::unique_ptr<QTextLayout> makeLayout(int width)const{auto layout=std::make_unique<QTextLayout>(text_,captionFont());QTextOption option;option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);option.setAlignment(centered_?Qt::AlignHCenter:Qt::AlignLeft);layout->setTextOption(option);layout->beginLayout();qreal top=0;for(;;){auto line=layout->createLine();if(!line.isValid())break;line.setLineWidth(width);line.setPosition(QPointF(0,top));top+=QFontMetrics(captionFont()).height();}layout->endLayout();return layout;}
    int measure(int width)const{return makeLayout(width)->lineCount()*QFontMetrics(captionFont()).height();}
    QString text_;QMargins padding_;bool centered_;
};
class BusinessRemove final:public QPushButton {
public:explicit BusinessRemove(QWidget* parent):QPushButton(parent),ripple_(this){setFixedSize(30,30);setFlat(true);setAutoDefault(false);setAccessibleName("Remove");setCursor(Qt::PointingHandCursor);}
protected:
    void paintEvent(QPaintEvent*)override{QPainter p(this);ripple_.paint(p,native_theme_color("windowBgRipple",QColor(0,0,0,28)));nativeBusinessActionIcon("close",native_theme_color(underMouse()?"smallCloseIconFgOver":"smallCloseIconFg",QColor("#999999")),devicePixelRatioF()).paint(&p,QRect(10,10,10,10));}
    void mousePressEvent(QMouseEvent* e)override{if(e->button()==Qt::LeftButton)ripple_.start(e->position(),QRect(5,5,20,20));QPushButton::mousePressEvent(e);}
    void mouseReleaseEvent(QMouseEvent* e)override{ripple_.stop();QPushButton::mouseReleaseEvent(e);}
    void hideEvent(QHideEvent* e)override{ripple_.clear();QPushButton::hideEvent(e);}
private:NativeRippleAnimation ripple_;
};
class BusinessPanelSizer final:public QObject {
public:explicit BusinessPanelSizer(QWidget* panel):QObject(panel),panel_(panel){panel->installEventFilter(this);}
protected:bool eventFilter(QObject*,QEvent* event)override{if(!updating_&&(event->type()==QEvent::Resize||event->type()==QEvent::LayoutRequest)&&panel_->layout()){updating_=true;auto* layout=panel_->layout();const int height=layout->hasHeightForWidth()?layout->totalHeightForWidth(panel_->width()):layout->sizeHint().height();if(height>=0&&panel_->minimumHeight()!=height){panel_->setFixedHeight(height);panel_->updateGeometry();}updating_=false;}return false;}
private:QWidget* panel_;bool updating_=false;
};
}
QSize NativeBusinessContent::sizeHint()const{auto size=QWidget::sizeHint();if(layout()&&layout()->hasHeightForWidth())size.setHeight(layout()->totalHeightForWidth(width()));return size;}
QWidget* nativeBusinessPanel(QWidget* parent,bool bottomShadow){auto* result=createNativePromoDivider(parent,bottomShadow);result->setStyleSheet("QWidget {background:transparent;}");result->setMinimumHeight(0);result->setMaximumHeight(QWIDGETSIZE_MAX);result->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);new BusinessPanelSizer(result);return result;}
QWidget* nativeBusinessCover(const QString& illustration,const QString& text,QWidget* parent){auto* panel=nativeBusinessPanel(parent);auto* body=new QVBoxLayout(panel);body->setContentsMargins(0,15,0,0);body->setSpacing(5);auto* image=illustration=="hours"?static_cast<NativeBusinessIllustration*>(new NativeBusinessHoursIllustration(panel)):new NativeBusinessIllustration(illustration,panel);body->addWidget(image,0,Qt::AlignHCenter);auto* caption=new BusinessCaption(text,QMargins(22,0,22,17),true,panel);caption->setObjectName("businessCoverCaption");body->addWidget(caption);return panel;}
QWidget* nativeBusinessAbout(const QString& text,QMargins padding,bool bottomShadow,QWidget* parent){auto* panel=nativeBusinessPanel(parent,bottomShadow);auto* body=new QVBoxLayout(panel);body->setContentsMargins(0,0,0,0);body->setSpacing(0);body->addWidget(new BusinessCaption(text,padding,false,panel));return panel;}
NativeBusinessRecipientRow::NativeBusinessRecipientRow(QString name,QPixmap avatar,QWidget* parent):QWidget(parent),name_(std::move(name)),avatar_(std::move(avatar)),remove_(new BusinessRemove(this)){setFixedHeight(44);setAccessibleName(name_);connect(remove_,&QAbstractButton::clicked,this,[this]{if(removeRequested)removeRequested();});}
void NativeBusinessRecipientRow::resizeEvent(QResizeEvent* e){QWidget::resizeEvent(e);remove_->move(width()-40,7);}
void NativeBusinessRecipientRow::paintEvent(QPaintEvent*){QPainter p(this);p.setRenderHint(QPainter::SmoothPixmapTransform);p.drawPixmap(QRect(13,5,34,34),avatar_);auto font=captionFont();font.setWeight(QFont::DemiBold);p.setFont(font);p.setPen(businessColor("contactsNameFg"));p.drawText(QPointF(59,14+QFontMetricsF(font).ascent()),QFontMetrics(font).elidedText(name_,Qt::ElideRight,std::max(0,width()-109)));}

NativeBusinessWeekRow::NativeBusinessWeekRow(QString day,QAbstractButton* toggle,QWidget* parent):QPushButton(std::move(day),parent),toggle_(toggle),toggleArea_(new QPushButton(this)),ripple_(this){
    setFixedHeight(48);setFlat(true);setAutoDefault(false);setFocusPolicy(Qt::StrongFocus);setCursor(Qt::PointingHandCursor);setMouseTracking(true);
    toggle_->setParent(toggleArea_);toggle_->setAttribute(Qt::WA_TransparentForMouseEvents);toggle_->setFocusPolicy(Qt::NoFocus);toggle_->setAccessibleName(text());
    auto* area=static_cast<QPushButton*>(toggleArea_);area->setFlat(true);area->setAutoDefault(false);area->setStyleSheet("background:transparent;border:none;");area->setAccessibleName(text()+" enabled");connect(area,&QPushButton::clicked,toggle_,&QAbstractButton::click);setIntervals({});
}
void NativeBusinessWeekRow::setIntervals(const NativeBusinessIntervals& values){status_=nativeBusinessDayStatus(values);const QSignalBlocker blocked(toggle_);toggle_->setChecked(!values.empty());setAccessibleDescription(status_);update();}
void NativeBusinessWeekRow::resizeEvent(QResizeEvent* e){QPushButton::resizeEvent(e);toggleArea_->setGeometry(width()-70,0,70,height());toggle_->move(70-20-toggle_->width(),(height()-toggle_->height())/2);}
void NativeBusinessWeekRow::paintEvent(QPaintEvent*){
    QPainter p(this);p.fillRect(rect(),native_theme_color("boxBg",QColor(design::active_theme().surface)));if(underMouse()||hasFocus())p.fillRect(rect(),native_theme_color("windowBgOver",QColor(0,0,0,12)));ripple_.paint(p,native_theme_color("windowBgRipple",QColor(0,0,0,28)));
    p.fillRect(width()-71,6,1,36,native_theme_color("windowBgOver",QColor(0,0,0,12)));QFont f("Open Sans");f.setPixelSize(14);p.setFont(f);p.setPen(businessColor("windowFg"));p.drawText(QPointF(22,4+qRound(QFontMetricsF(f).ascent())),QFontMetrics(f).elidedText(text(),Qt::ElideRight,std::max(0,width()-103)));f.setPixelSize(13);p.setFont(f);p.setPen(businessColor("windowSubTextFg",true));const int top=44-QFontMetrics(f).height();p.drawText(QPointF(22,top+qRound(QFontMetricsF(f).ascent())),QFontMetrics(f).elidedText(status_,Qt::ElideRight,std::max(0,width()-103)));
}
void NativeBusinessWeekRow::mousePressEvent(QMouseEvent* e){if(e->button()==Qt::LeftButton)ripple_.start(e->position(),rect());QPushButton::mousePressEvent(e);}
void NativeBusinessWeekRow::mouseReleaseEvent(QMouseEvent* e){ripple_.stop();QPushButton::mouseReleaseEvent(e);}
void NativeBusinessWeekRow::hideEvent(QHideEvent* e){ripple_.clear();QPushButton::hideEvent(e);}

NativeBusinessIllustration::NativeBusinessIllustration(QString key,QWidget* parent):QWidget(parent),key_(std::move(key)){
    setFixedSize(100,100);setObjectName("businessIllustration_"+key_);frames_=std::max(1,businessCatalog()["animations"].toObject()[key_].toObject()["frames"].toInt());timer_.setInterval(16);connect(&timer_,&QTimer::timeout,this,[this]{frame_=std::min(frames_-1,int(elapsed_.elapsed()*60/1000));update();if(frame_==frames_-1)timer_.stop();});native_animation_watch(this,[this]{if(!native_animation_allowed(NativeAnimationCategory::Interface))finish();});
}
void NativeBusinessIllustration::finish(){timer_.stop();frame_=frames_-1;update();}
void NativeBusinessIllustration::showEvent(QShowEvent* e){QWidget::showEvent(e);frame_=0;elapsed_.restart();if(native_animation_allowed(NativeAnimationCategory::Interface))timer_.start();else finish();}
void NativeBusinessIllustration::hideEvent(QHideEvent* e){timer_.stop();atlas_=QImage();scale_=0;QWidget::hideEvent(e);}
void NativeBusinessIllustration::paintEvent(QPaintEvent*){const int scale=std::clamp(qCeil(devicePixelRatioF()),1,3);if(scale!=scale_){scale_=scale;atlas_=QImage(QString(":/business/%1@%2x.png").arg(key_).arg(scale));}const int f=std::clamp(property("nativeBusinessFrameOverride").isValid()?property("nativeBusinessFrameOverride").toInt():frame_,0,frames_-1),side=100*scale;QPainter p(this);p.setRenderHint(QPainter::SmoothPixmapTransform);p.drawImage(rect(),atlas_,QRect((f%20)*side,(f/20)*side,side,side));}
void NativeBusinessTimeFrame::paintEvent(QPaintEvent*){QPainter p(this);p.fillRect(0,80,width(),2,native_theme_color("activeLineFg",QColor(design::active_theme().primary)));p.fillRect(0,120,width(),2,native_theme_color("activeLineFg",QColor(design::active_theme().primary)));QFont f("Open Sans");f.setPixelSize(14);p.setFont(f);p.setPen(businessColor("boxTextFg"));p.drawText(rect(),Qt::AlignCenter,":");}
} // namespace telegram_like::client::app_desktop
