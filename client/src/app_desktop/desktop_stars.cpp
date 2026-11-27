#include "app_desktop/desktop_stars.h"
#include "app_desktop/desktop_premium.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/design_tokens.h"
#include <QAbstractButton>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QLabel>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QSvgRenderer>
#include <QPainter>
#include <QLocale>
#include <QtMath>
#include <algorithm>

namespace telegram_like::client::app_desktop {
namespace {
QJsonObject starsCatalog(){
    static const auto value=[] {QFile f(":/premium/catalog.json");return f.open(QIODevice::ReadOnly)?QJsonDocument::fromJson(f.readAll()).object():QJsonObject();}();
    return value;
}
QJsonObject starsStyle(){return starsCatalog()["layout"].toObject()["credits"].toObject();}
QString starsText(const char* key){return starsCatalog()["labels"].toObject()[key].toString();}
QFont starsFont(int size,bool bold=false){QFont f("Open Sans");f.setPixelSize(size);f.setWeight(bold?QFont::DemiBold:QFont::Normal);return f;}
QString starsShortBalance(qint64 value){
    qint64 divider=0;QChar suffix;
    if(value>=1000000000){divider=1000000000;suffix='B';}
    else if(value>=1000000){divider=1000000;suffix='M';}
    else if(value>=10000){divider=1000;suffix='K';}
    if(!divider)return QLocale().toString(value);
    const auto tenths=value/(divider/10);auto text=QString::number(tenths/10);
    if(tenths%10)text+='.'+QString::number(tenths%10);return text+suffix;
}
QIcon starsActionIcon(const char* name,qreal dpr){
    QImage frame(QSize(qCeil(24*dpr),qCeil(24*dpr)),QImage::Format_ARGB32_Premultiplied);frame.setDevicePixelRatio(dpr);frame.fill(Qt::transparent);QPainter p(&frame);
    const auto symbol=starsStyle()["icons"].toObject()[name].toString();const auto color=native_theme_color("menuIconFg",QColor(design::active_theme().text_secondary));
    for(const auto& raw:starsCatalog()["masks"].toObject()[symbol].toArray()){
        const auto layer=raw.toObject();const auto offset=layer["offset"].toArray();QImage image;
        if(layer.contains("png")){const int scale=std::clamp(qCeil(dpr),1,3);image.loadFromData(QByteArray::fromBase64(layer["png"].toArray()[scale-1].toString().toLatin1()));image=desktop_assets::native_grayscale_mask(image,color);image.setDevicePixelRatio(scale);}
        else {image=QImage(frame.size(),QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(dpr);image.fill(Qt::transparent);QPainter q(&image);QSvgRenderer svg(QByteArray::fromBase64(layer["svg"].toString().toLatin1()));svg.render(&q,QRectF(0,0,24,24));q.setCompositionMode(QPainter::CompositionMode_SourceIn);q.fillRect(image.rect(),color);}
        p.drawImage(QPointF(offset[0].toInt(),offset[1].toInt()),image);
    }
    p.end();return QIcon(QPixmap::fromImage(frame));
}
class StarsCompactBalance final:public QWidget {
public:
    explicit StarsCompactBalance(QWidget* parent):QWidget(parent){setAttribute(Qt::WA_TransparentForMouseEvents);setObjectName("starsCompactBalance");}
    void setText(QString text){text_=std::move(text);setAccessibleName(starsText("lng_credits_summary_balance")+" "+text_);resize(sizeHint());update();}
    void setShownOpacity(qreal value){setProperty("starsCompactOpacity",value);if(value!=opacity_){opacity_=value;update();}}
    QSize sizeHint()const override{
        const QFontMetrics normal(starsFont(13)),bold(starsFont(13,true));
        return QSize(std::max(normal.horizontalAdvance(starsText("lng_credits_summary_balance")),normal.height()+normal.horizontalAdvance(" ")+bold.horizontalAdvance(text_)),normal.height()+bold.height());
    }
protected:
    void paintEvent(QPaintEvent*)override{
        if(opacity_<=0)return;QPainter p(this);p.setOpacity(opacity_);
        p.setFont(starsFont(13));p.setPen(native_theme_color("boxTextFg",QColor(design::active_theme().text_primary)));
        const QFontMetrics normal(p.font());p.drawText(QRect(0,0,width(),normal.height()),Qt::AlignRight|Qt::AlignTop,starsText("lng_credits_summary_balance"));
        p.setFont(starsFont(13,true));const int countWidth=p.fontMetrics().horizontalAdvance(text_),iconHeight=normal.height(),space=normal.horizontalAdvance(" "),left=width()-countWidth-iconHeight-space;
        p.drawImage(QPointF(left,normal.height()),nativePromoCreditStar(iconHeight,devicePixelRatioF()));
        p.drawText(QRect(left+iconHeight+space,normal.height(),countWidth,p.fontMetrics().height()),Qt::AlignLeft|Qt::AlignTop,text_);
    }
private:QString text_;qreal opacity_=0;
};
}
QString nativeStarsShortBalance(qint64 value){return value>=0?starsShortBalance(value):QString();}

struct NativeStarsPage::Impl {
    QScrollArea* scroll=nullptr;QWidget* body=nullptr;QWidget* spacer=nullptr;NativePromoCover* cover=nullptr;
    QToolButton* back=nullptr;QToolButton* close=nullptr;QAbstractButton* topUp=nullptr;
    QLabel* amount=nullptr;StarsCompactBalance* compact=nullptr;
    NativeSettingsRow* stats=nullptr;NativeSettingsRow* earn=nullptr;
    std::optional<qint64> balance;
    void layout(NativeStarsPage* page){
        const int oldHeight=cover->expandedHeight,oldScroll=scroll->verticalScrollBar()->value();
        cover->expandedHeight=cover->naturalHeight(page->width());spacer->setFixedHeight(cover->expandedHeight);
        if(oldScroll>0)scroll->verticalScrollBar()->setValue(std::max(0,oldScroll+cover->expandedHeight-oldHeight));
        topUp->setFixedWidth(std::max(1,std::min(starsStyle()["button_width"].toInt(),page->width()-48)));
        updateCover(page);
    }
    void updateCover(NativeStarsPage* page){
        const int h=std::max(56,cover->expandedHeight-scroll->verticalScrollBar()->value());cover->setGeometry(0,0,page->width(),h);
        back->move(0,0);close->move(page->width()-48,0);back->raise();close->raise();
        compact->adjustSize();compact->move(std::max(56,page->width()-58-compact->width()),10);
        const qreal ratio=qreal(h-56)/std::max(1,cover->expandedHeight-56);
        compact->setShownOpacity(balance?std::clamp(1.-ratio/.35,qreal(0),qreal(1)):0);
    }
};
NativeStarsPage::NativeStarsPage(QWidget* parent,QScrollArea* scroll,QToolButton* back,QToolButton* close):QWidget(parent),impl_(std::make_unique<Impl>()){
    setObjectName("starsPage");setAccessibleName(starsText("lng_credits_summary_title"));setAutoFillBackground(true);
    auto colors=palette();colors.setColor(QPalette::Window,native_theme_color("boxBg",QColor(design::active_theme().surface)));setPalette(colors);
    auto& s=*impl_;auto* root=new QVBoxLayout(this);root->setContentsMargins(0,0,0,0);root->setSpacing(0);
    s.scroll=scroll?scroll:new QScrollArea(this);s.scroll->setObjectName("starsScroll");s.scroll->setFrameShape(QFrame::NoFrame);s.scroll->setWidgetResizable(true);s.scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);if(!scroll)s.scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);root->addWidget(s.scroll);
    s.body=new QWidget();s.body->setObjectName("starsContent");s.body->setAutoFillBackground(true);s.body->setPalette(colors);
    auto* rows=new QVBoxLayout(s.body);rows->setContentsMargins(0,0,0,0);rows->setSpacing(0);
    s.spacer=new QWidget(s.body);rows->addWidget(s.spacer);
    auto* topUp=new QWidget(s.body);auto* topUpLayout=new QHBoxLayout(topUp);topUpLayout->setContentsMargins(24,0,24,0);topUpLayout->setSpacing(0);
    s.topUp=createNativeStarsTopUpButton(topUp);const auto label=starsText("lng_credits_topup_button").replace("{emoji}","").trimmed();s.topUp->setText(label);s.topUp->setAccessibleName(label);
    topUpLayout->addWidget(s.topUp,0,Qt::AlignHCenter);topUp->setFixedHeight(starsStyle()["button_height"].toInt());rows->addWidget(topUp);
    const int skip=starsStyle()["vertical_skip"].toInt();rows->addSpacing(skip*2+1);
    auto* balance=new QWidget(s.body);auto* balanceLayout=new QHBoxLayout(balance);balanceLayout->setContentsMargins(0,0,0,0);balanceLayout->setSpacing(4);balanceLayout->addStretch();
    const auto phrase=starsText("lng_credits_balance_me_count");const auto before=phrase.left(phrase.indexOf("{emoji}")).trimmed();
    auto* prefix=new QLabel(before,balance);prefix->setFont(starsFont(12));prefix->setStyleSheet("color:"+native_theme_color("boxTitleFg",QColor(design::active_theme().text_primary)).name());balanceLayout->addWidget(prefix);
    auto* icon=new QLabel(balance);icon->setObjectName("starsBalanceIcon");icon->setPixmap(QPixmap::fromImage(nativePromoCreditStar(QFontMetrics(starsFont(12)).height(),devicePixelRatioF())));balanceLayout->addWidget(icon);
    s.amount=new QLabel(balance);s.amount->setObjectName("starsBalance");s.amount->setFont(starsFont(12,true));s.amount->setStyleSheet(prefix->styleSheet());balanceLayout->addWidget(s.amount);balanceLayout->addStretch();rows->addWidget(balance);
    rows->addSpacing(skip*2+2);auto* divider=createNativePromoDivider(s.body);divider->setObjectName("starsDivider");rows->addWidget(divider);rows->addSpacing(4);
    const auto padding=starsStyle()["action_padding"].toArray();
    auto action=[&](const char* id,const char* key,std::function<void()> NativeStarsPage::* callback){
        auto* row=new NativeSettingsRow(starsText(key),{},starsActionIcon(id,devicePixelRatioF()),s.body);row->setObjectName(QString("starsAction_")+id);
        row->setProperty("nativeSettingsTextLeft",padding[0].toInt());row->setProperty("nativeSettingsTextTop",padding[1].toInt());row->setProperty("nativeSettingsRightPadding",padding[2].toInt());
        row->setFixedHeight(padding[1].toInt()+QFontMetrics(starsFont(14)).height()+padding[3].toInt());row->setFocusPolicy(Qt::StrongFocus);row->setAccessibleName(starsText(key));rows->addWidget(row);
        connect(row,&QAbstractButton::clicked,this,[this,callback]{if(this->*callback)(this->*callback)();});return row;
    };
    s.stats=action("stats","lng_credits_stats_button",&NativeStarsPage::statisticsRequested);action("gift","lng_credits_gift_button",&NativeStarsPage::giftRequested);s.earn=action("earn","lng_credits_earn_button",&NativeStarsPage::earnRequested);s.stats->hide();s.earn->hide();
    rows->addSpacing(4);auto* historyDivider=createNativePromoDivider(s.body);historyDivider->setObjectName("starsHistoryDivider");rows->addWidget(historyDivider);rows->addSpacing(skip);rows->addStretch();s.scroll->setWidget(s.body);
    s.cover=new NativePromoCover(NativePromoCover::Kind::Stars,this);
    auto control=[&](QToolButton* supplied,const QString& kind,const QString& label){auto* button=supplied?supplied:new QToolButton(this);button->setParent(this);button->setObjectName("stars"+label);button->setAccessibleName(label);button->setFixedSize(48,56);button->setAutoRaise(true);button->setIcon(desktop_assets::application_grayscale_icon(kind=="back"?":/native/icons/info/info_back":":/native/icons/info/info_close",native_theme_color("menuIconFg",QColor(design::active_theme().text_secondary))));button->setIconSize(QSize(24,24));return button;};
    s.back=control(back,"back","Back");s.close=control(close,"close","Close");
    connect(s.back,&QAbstractButton::clicked,this,[this]{if(backRequested)backRequested();});connect(s.close,&QAbstractButton::clicked,this,[this]{if(closeRequested)closeRequested();});
    connect(s.topUp,&QAbstractButton::clicked,this,[this]{if(topUpRequested)topUpRequested();});
    s.compact=new StarsCompactBalance(s.cover);
    connect(s.scroll->verticalScrollBar(),&QScrollBar::valueChanged,this,[this]{impl_->updateCover(this);});setBalance(std::nullopt);
}
NativeStarsPage::~NativeStarsPage()=default;
bool NativeStarsPage::setBalance(std::optional<qint64> value){
    const bool valid=!value||*value>=0;impl_->balance=valid?value:std::nullopt;
    const auto text=impl_->balance?QLocale(QLocale::English,QLocale::UnitedStates).toString(*impl_->balance):QString::fromUtf8("\xe2\x80\x94");
    impl_->amount->setText(text);impl_->amount->setAccessibleName(starsText("lng_credits_balance_me_count").replace("{emoji}","Stars").replace("{amount}",text));impl_->compact->setText(impl_->balance?starsShortBalance(*impl_->balance):text);
    setProperty("starsBalanceKnown",impl_->balance.has_value());if(impl_->cover&&impl_->back)impl_->updateCover(this);return valid;
}
std::optional<qint64> NativeStarsPage::balance()const{return impl_->balance;}
void NativeStarsPage::setCapabilities(bool statistics,bool earn){impl_->stats->setVisible(statistics);impl_->earn->setVisible(earn);}
void NativeStarsPage::resizeEvent(QResizeEvent* e){impl_->layout(this);QWidget::resizeEvent(e);}
} // namespace telegram_like::client::app_desktop
