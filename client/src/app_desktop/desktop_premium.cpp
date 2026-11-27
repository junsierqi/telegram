#include "app_desktop/desktop_premium.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/design_tokens.h"
#include <QApplication>
#include <QAbstractButton>
#include <QScrollArea>
#include <QToolButton>
#include <QtMath>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QShortcut>
#include <QHBoxLayout>
#include <QSvgRenderer>
#include <QTextLayout>
#include <QTextCharFormat>
#include <QVBoxLayout>
#include <algorithm>

namespace telegram_like::client::app_desktop {
namespace {
QJsonObject catalog() {
    static const auto value=[] {
        QFile file(":/premium/catalog.json");
        if(!file.open(QIODevice::ReadOnly)) return QJsonObject();
        return QJsonDocument::fromJson(file.readAll()).object();
    }();
    return value;
}
QColor ink(bool secondary=false) {
    const auto& theme=design::active_theme();
    return native_theme_color(secondary ? "windowSubTextFg" : "windowFg",QColor(secondary ? theme.text_secondary : theme.text_primary));
}
QFont textFont(int size,bool bold=false) {
    QFont result("Open Sans"); result.setPixelSize(size);
    result.setWeight(bold ? QFont::DemiBold : QFont::Normal); return result;
}
std::unique_ptr<QTextLayout> coverAbout(int width) {
    const auto parts=catalog()["labels"].toObject()["lng_premium_summary_top_about"].toString().split("**");
    QString text;QList<QTextLayout::FormatRange> formats;
    for(int i=0;i<parts.size();++i){if(i%2){QTextLayout::FormatRange range;range.start=text.size();range.length=parts[i].size();range.format.setFontWeight(QFont::DemiBold);formats.push_back(range);}text+=parts[i];}
    auto layout=std::make_unique<QTextLayout>(text,textFont(12));layout->setFormats(formats);
    QTextOption option;option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);layout->setTextOption(option);
    layout->beginLayout();for(int i=0;;++i){auto line=layout->createLine();if(!line.isValid())break;line.setLineWidth(std::max(1,width-48));line.setPosition(QPointF(0,i*18));}layout->endLayout();return layout;
}
QGradientStops buttonStops() { return {{0,native_theme_color("premiumButtonBg1",QColor("#55a5ff"))},{.6,native_theme_color("premiumButtonBg2",QColor("#a767ff"))},{1,native_theme_color("premiumButtonBg3",QColor("#db5c9d"))}}; }
QGradientStops iconStops() { const auto buttons=buttonStops();return {{0,native_theme_color("premiumIconBg1",QColor("#f38926"))},{.28,native_theme_color("premiumIconBg2",QColor("#e44456"))},{.55,buttons[1].second},{.75,buttons[0].second},{1,native_theme_color("premiumIconBg3",QColor("#4acd43"))}}; }
QColor gradientAt(const QGradientStops& stops,qreal position) {
    position=std::clamp(position,qreal(0),qreal(1));
    for(int i=1;i<stops.size();++i) if(position<=stops[i].first) {
        const auto t=(position-stops[i-1].first)/(stops[i].first-stops[i-1].first);
        const auto a=stops[i-1].second,b=stops[i].second;
        return QColor::fromRgbF(a.redF()+(b.redF()-a.redF())*t,a.greenF()+(b.greenF()-a.greenF())*t,a.blueF()+(b.blueF()-a.blueF())*t);
    }
    return stops.back().second;
}
QImage premiumMask(const QJsonObject& layer,qreal dpr) {
    const auto side=layer.value("size").toInt(24);
    QImage result;
    if(layer.contains("svg")) {
        result=QImage(QSize(side,side)*dpr,QImage::Format_ARGB32_Premultiplied); result.fill(Qt::transparent); result.setDevicePixelRatio(dpr);
        QPainter painter(&result); QSvgRenderer svg(QByteArray::fromBase64(layer.value("svg").toString().toLatin1())); svg.render(&painter,QRectF(0,0,side,side));
    } else {
        const auto images=layer.value("png").toArray(); const int scale=std::clamp(qCeil(dpr),1,3);
        result.loadFromData(QByteArray::fromBase64(images.at(scale-1).toString().toLatin1())); result.setDevicePixelRatio(scale);
        result=desktop_assets::native_grayscale_mask(result,Qt::white);result.setDevicePixelRatio(scale);return result;
    }
    if(!result.isNull()) { QPainter painter(&result); painter.setCompositionMode(QPainter::CompositionMode_SourceIn); painter.fillRect(result.rect(),Qt::white); }
    return result;
}

class FeatureRow final : public NativeSettingsRow {
public:
    FeatureRow(QJsonObject value,int index,int count,QWidget* parent):NativeSettingsRow({}, {}, {},parent),value_(std::move(value)),index_(index),count_(count) {
        setObjectName("premiumFeature_"+value_["id"].toString()); setAccessibleName(value_["title"].toString()); setAccessibleDescription(value_["about"].toString());
        setFocusPolicy(Qt::StrongFocus);setCursor(Qt::PointingHandCursor);setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        title_=new QLabel(value_["title"].toString(),this);title_->setFont(textFont(13,true));title_->setWordWrap(true);
        about_=new QLabel(value_["about"].toString(),this);about_->setFont(textFont(13));about_->setWordWrap(true);
        for(auto* label:{title_,about_}) {label->setTextFormat(Qt::PlainText);label->setAttribute(Qt::WA_TransparentForMouseEvents);}
        title_->setStyleSheet("color:"+ink().name()+";background:transparent");about_->setStyleSheet("color:"+ink(true).name()+";background:transparent");
        if(value_["new_badge"].toBool()){badge_=new QLabel("NEW",this);badge_->setObjectName("premiumNewBadge");badge_->setFont(textFont(10,true));badge_->setAttribute(Qt::WA_TransparentForMouseEvents);badge_->setStyleSheet("color:white;background:"+native_theme_color("windowBgActive",QColor(design::active_theme().primary)).name()+";border-radius:4px;padding:1px 4px");badge_->adjustSize();}
    }
    QSize sizeHint() const override {return QSize(392,heightForWidth(width()>105?width():392));}
    int heightForWidth(int width) const override {const int available=std::max(1,width-105);return 5+title_->heightForWidth(available)+1+about_->heightForWidth(available)+6;}
    bool hasHeightForWidth()const override{return true;}
protected:
    void resizeEvent(QResizeEvent* event) override {
        const int available=std::max(1,width()-105),h=title_->heightForWidth(available);
        title_->setGeometry(59,5,available,h);about_->setGeometry(59,6+h,available,about_->heightForWidth(available));
        if(badge_)badge_->move(std::min(width()-46-badge_->width(),59+title_->fontMetrics().horizontalAdvance(title_->text())+4),6);
        const int needed=heightForWidth(width());if(height()!=needed)setFixedHeight(needed);
        QAbstractButton::resizeEvent(event);
    }
    void paintEvent(QPaintEvent*)override {
        NativeSettingsRow::paintEvent(nullptr);
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        // settingsIconRadius6,24px source icon at settingsButton.iconLeft20.
        const QRect icon(20,5+title_->height()-QFontMetrics(textFont(13)).ascent(),24,24);QLinearGradient gradient(icon.topLeft(),icon.bottomLeft());
        int from=y()+icon.top(),to=from+24;
        if(parentWidget())for(auto* child:parentWidget()->children())if(const auto* row=dynamic_cast<const FeatureRow*>(child)){
            const int top=row->y()+5+row->title_->height()-QFontMetrics(textFont(13)).ascent();
            if(row->index_==0)from=top;if(row->index_==count_-1)to=top+24;
        }
        const auto top=qreal(y()+icon.top()-from)/std::max(1,to-from),bottom=qreal(y()+icon.bottom()+1-from)/std::max(1,to-from);
        gradient.setColorAt(0,gradientAt(iconStops(),top));gradient.setColorAt(.1,gradientAt(iconStops(),bottom));p.setPen(Qt::NoPen);p.setBrush(gradient);p.drawRoundedRect(icon,6,6);
        const auto layers=catalog()["masks"].toObject()[value_["icon"].toString()].toArray();
        for(const auto& item:layers){const auto layer=item.toObject();const auto offset=layer["offset"].toArray();p.drawImage(icon.topLeft()+QPoint(offset[0].toInt(),offset[1].toInt()),premiumMask(layer,devicePixelRatioF()));}
        const auto arrows=catalog()["arrow"].toArray();const int scale=std::clamp(qCeil(devicePixelRatioF()),1,3);QImage arrow;arrow.loadFromData(QByteArray::fromBase64(arrows.at(scale-1).toString().toLatin1()));arrow.setDevicePixelRatio(scale);
        if(!arrow.isNull()){arrow=desktop_assets::native_grayscale_mask(arrow,native_theme_color(underMouse()?"menuIconFgOver":"menuIconFg",ink(true)));arrow.setDevicePixelRatio(scale);const auto logical=arrow.deviceIndependentSize();p.drawImage(QPointF(width()-20-logical.width(),(height()-logical.height())/2.-1),arrow);}
    }
private:
    QJsonObject value_;int index_,count_;QLabel* title_;QLabel* about_;QLabel* badge_=nullptr;
};

class Cover final : public QWidget {
public:
    Cover(QWidget* parent):QWidget(parent){setObjectName("premiumCover");}
    bool subscribed=false;int expandedHeight=238;
    int naturalHeight(int width)const {
        return subscribed ? 202 : 202+std::max(0,coverAbout(width)->lineCount()*18-18);
    }
protected:
    void paintEvent(QPaintEvent*)override {
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);QLinearGradient gradient(QPointF(0,height()*2./3),QPointF(width(),height()/3.));gradient.setStops(buttonStops());
        const bool dark=design::is_dark_theme();if(dark){p.fillRect(rect(),native_theme_color("boxBg",QColor(design::active_theme().surface)));p.fillRect(rect(),native_theme_color("shadowFg",QColor(0,0,0,24)));p.fillRect(rect(),native_theme_color("shadowFg",QColor(0,0,0,24)));}else p.fillRect(rect(),gradient);
        const qreal progress=std::clamp(qreal(height()-56)/std::max(1,expandedHeight-56),qreal(0),qreal(1));
        const qreal body=1.-std::clamp((1.-progress)/.90,qreal(0),qreal(1));
        if(body>0){p.save();p.setOpacity(body);auto bytes=QByteArray::fromBase64(catalog()["star_svg"].toString().toLatin1());if(dark){QByteArray stops;for(const auto& stop:buttonStops())stops+="<stop offset='"+QByteArray::number(stop.first)+"' stop-color='"+stop.second.name().toLatin1()+"'/>";bytes.replace("gradientPlaceholder","<linearGradient id='Gradient2' x1='0' x2='1' y1='1' y2='0'>"+stops+"</linearGradient>");bytes.replace("#fff","url(#Gradient2)");}QSvgRenderer svg(bytes);svg.render(&p,QRectF((width()-84*body)/2.,37*body,84*body,81*body));p.restore();}
        const auto labels=catalog()["labels"].toObject();const auto title=labels[subscribed?"lng_premium_summary_title_subscribed":"lng_premium_summary_title"].toString();
        const auto titleFont=textFont(16,true);QPainterPath path;path.addText(0,QFontMetrics(titleFont).ascent(),titleFont,title);const auto bounds=path.boundingRect();
        p.save();p.translate(56+((width()-bounds.width())/2.-56)*progress,20+(136-20)*progress);p.translate(bounds.center());p.scale(1.+.15*progress,1.+.15*progress);p.translate(-bounds.center());p.fillPath(path,Qt::white);p.restore();
        if(body>0&&!subscribed){auto about=coverAbout(width());p.save();p.setOpacity(body);p.setPen(Qt::white);about->draw(&p,QPointF(24,37*body+81*body+18+bounds.height()+11));p.restore();}
    }
};

class FeatureDot final : public NativeSettingsRow {
public:
    FeatureDot(int index,int count,QWidget* parent):NativeSettingsRow({}, {}, {},parent),index_(index),count_(count){setFixedSize(14,14);setFocusPolicy(Qt::StrongFocus);setCursor(Qt::PointingHandCursor);}
    bool selected=false;
protected:
    void paintEvent(QPaintEvent*)override{QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);p.setBrush(selected ? gradientAt(buttonStops(),qreal(index_)/std::max(1,count_-1)) : native_theme_color("windowBgRipple",QColor(design::active_theme().border)));p.drawEllipse(QRect(4,4,6,6));if(hasFocus()){p.setBrush(Qt::NoBrush);p.setPen(QPen(QColor(design::active_theme().primary),1));p.drawEllipse(QRect(1,1,12,12));}}
private:int index_,count_;
};
}

struct NativePremiumPage::Impl {
    QScrollArea* scroll=nullptr;Cover* cover=nullptr;QWidget* body=nullptr;QWidget* spacer=nullptr;
    QToolButton* back=nullptr;QToolButton* close=nullptr;QStringList ids;
    void layout(NativePremiumPage* page) {
        const int oldHeight=cover->expandedHeight,oldScroll=scroll->verticalScrollBar()->value();
        cover->expandedHeight=cover->naturalHeight(page->width());spacer->setFixedHeight(cover->expandedHeight);
        if(oldScroll>0)scroll->verticalScrollBar()->setValue(std::max(0,oldScroll+cover->expandedHeight-oldHeight));
        cover->setGeometry(0,0,page->width(),std::max(56,cover->expandedHeight-scroll->verticalScrollBar()->value()));
        back->move(0,0);close->move(page->width()-48,0);back->raise();close->raise();
    }
};
NativePremiumPage::NativePremiumPage(QWidget* parent,QScrollArea* scroll,QToolButton* back,QToolButton* close):QWidget(parent),impl_(std::make_unique<Impl>()) {
    setObjectName("premiumPage");auto& s=*impl_;auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);layout->setSpacing(0);
    s.scroll=scroll ? scroll : new QScrollArea(this);s.scroll->setObjectName("premiumScroll");s.scroll->setFrameShape(QFrame::NoFrame);s.scroll->setWidgetResizable(true);s.scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);layout->addWidget(s.scroll);
    s.body=new QWidget();s.body->setAutoFillBackground(true);auto palette=s.body->palette();palette.setColor(QPalette::Window,QColor(design::active_theme().surface));s.body->setPalette(palette);
    auto* rows=new QVBoxLayout(s.body);rows->setContentsMargins(0,0,0,6);rows->setSpacing(0);s.spacer=new QWidget();rows->addWidget(s.spacer);rows->addSpacing(14);
    const auto features=catalog()["features"].toArray();
    for(int i=0;i<features.size();++i){const auto feature=features[i].toObject();const auto id=feature["id"].toString();s.ids.push_back(id);auto* row=new FeatureRow(feature,i,features.size(),s.body);rows->addWidget(row);connect(row,&QAbstractButton::clicked,this,[this,id]{if(featureRequested)featureRequested(id);});}
    rows->addStretch();s.scroll->setWidget(s.body);s.cover=new Cover(this);
    auto button=[&](QToolButton* supplied,const QString& kind,const QString& label){auto* result=supplied ? supplied : new QToolButton(this);result->setParent(this);result->setProperty("nativePhotoPreviewControl",true);result->setObjectName("premium"+label);result->setAccessibleName(label);result->setFixedSize(48,56);result->setIcon(desktop_assets::application_grayscale_icon(kind=="back"?":/native/icons/info/info_back":":/native/icons/info/info_close",Qt::white));result->setIconSize(QSize(24,24));result->setAutoRaise(true);return result;};
    s.back=button(back,"back","Back");s.close=button(close,"close","Close");
    connect(s.back,&QToolButton::clicked,this,[this]{if(backRequested)backRequested();else if(closeRequested)closeRequested();});connect(s.close,&QToolButton::clicked,this,[this]{if(closeRequested)closeRequested();});
    connect(s.scroll->verticalScrollBar(),&QScrollBar::valueChanged,this,[this](int value){auto& state=*impl_;state.cover->setGeometry(0,0,width(),std::max(56,state.cover->expandedHeight-value));state.back->raise();state.close->raise();});
}
NativePremiumPage::~NativePremiumPage()=default;
void NativePremiumPage::setSubscribed(bool subscribed){if(impl_->cover->subscribed==subscribed)return;impl_->cover->subscribed=subscribed;impl_->layout(this);impl_->cover->update();}
QStringList NativePremiumPage::featureIds()const{return impl_->ids;}
void NativePremiumPage::resizeEvent(QResizeEvent* event){impl_->layout(this);QWidget::resizeEvent(event);}

struct NativePremiumFeaturePreview::Impl {
    QJsonArray features;int current=0;QLabel* title=nullptr;QLabel* about=nullptr;QVector<FeatureDot*> dots;
};
NativePremiumFeaturePreview::NativePremiumFeaturePreview(QString feature,QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>()) {
    setObjectName("premiumFeaturePreview");auto& s=*impl_;s.features=catalog()["features"].toArray();
    setAutoFillBackground(true);auto colors=palette();colors.setColor(QPalette::Window,QColor(design::active_theme().surface));setPalette(colors);
    auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);layout->setSpacing(0);
    auto* media=new QWidget(this);media->setObjectName("premiumFeatureMedia");media->setFixedHeight(312);
    auto* mediaLayout=new QVBoxLayout(media);auto* unavailable=new QLabel("Preview unavailable",media);unavailable->setObjectName("premiumFeatureMediaUnavailable");unavailable->setAlignment(Qt::AlignCenter);unavailable->setFont(textFont(12));unavailable->setStyleSheet("color:"+ink(true).name()+";background:transparent");mediaLayout->addWidget(unavailable);layout->addWidget(media);
    s.title=new QLabel(this);s.title->setObjectName("premiumFeatureTitle");s.title->setFont(textFont(17,true));s.title->setWordWrap(true);s.title->setTextFormat(Qt::PlainText);s.title->setStyleSheet("color:"+native_theme_color("windowBoldFg",ink()).name()+";background:transparent");
    s.about=new QLabel(this);s.about->setObjectName("premiumFeatureAbout");s.about->setFont(textFont(12));s.about->setWordWrap(true);s.about->setTextFormat(Qt::PlainText);s.about->setStyleSheet("color:"+native_theme_color("membersAboutLimitFg",ink(true)).name()+";background:transparent");
    auto* titleWrap=new QWidget();auto* titleLayout=new QVBoxLayout(titleWrap);titleLayout->setContentsMargins(18,19,18,0);titleLayout->addWidget(s.title);layout->addWidget(titleWrap);
    auto* aboutWrap=new QWidget();auto* aboutLayout=new QVBoxLayout(aboutWrap);aboutLayout->setContentsMargins(18,8,18,8);aboutLayout->addWidget(s.about);layout->addWidget(aboutWrap);
    auto* dots=new QWidget();auto* dotLayout=new QHBoxLayout(dots);dotLayout->setContentsMargins(0,5,0,6);dotLayout->setSpacing(0);dotLayout->addStretch();
    for(int i=0;i<s.features.size();++i){auto* dot=new FeatureDot(i,s.features.size(),dots);const auto row=s.features.at(i).toObject();dot->setObjectName("premiumFeatureDot_"+row["id"].toString());dot->setAccessibleName(row["title"].toString());s.dots.push_back(dot);dotLayout->addWidget(dot);connect(dot,&QAbstractButton::clicked,this,[this,id=row["id"].toString()]{setFeature(id);});}
    dotLayout->addStretch();layout->addWidget(dots);
    for(const auto direction:{-1,1}){auto* shortcut=new QShortcut(QKeySequence(direction<0?Qt::Key_Left:Qt::Key_Right),this);shortcut->setContext(Qt::WidgetWithChildrenShortcut);connect(shortcut,&QShortcut::activated,this,[this,direction]{auto& state=*impl_;if(state.features.isEmpty())return;const int index=(state.current+state.features.size()+direction)%state.features.size();setFeature(state.features.at(index).toObject()["id"].toString());});}
    setFeature(feature);
}
NativePremiumFeaturePreview::~NativePremiumFeaturePreview()=default;
bool NativePremiumFeaturePreview::setFeature(const QString& feature){auto& s=*impl_;for(int i=0;i<s.features.size();++i){const auto row=s.features.at(i).toObject();if(row["id"].toString()!=feature)continue;s.current=i;s.title->setText(row["title"].toString());s.about->setText(row["about"].toString());setAccessibleName(row["title"].toString());for(int j=0;j<s.dots.size();++j){s.dots[j]->selected=i==j;s.dots[j]->setAccessibleDescription(i==j?"Selected":QString());s.dots[j]->update();}return true;}return false;}
QString NativePremiumFeaturePreview::featureId()const{return impl_->features.at(impl_->current).toObject()["id"].toString();}
} // namespace telegram_like::client::app_desktop
