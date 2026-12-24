#include "app_desktop/desktop_premium.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/localization/language_resources.h"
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
#include <QVariantAnimation>
#include <QKeyEvent>
#include <QMouseEvent>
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
std::unique_ptr<QTextLayout> coverAbout(int width,bool stars=false,bool business=false,bool subscribed=false) {
    const auto key=business?(subscribed?"lng_business_unlocked":"lng_business_about"):stars?"lng_credits_summary_about":"lng_premium_summary_top_about";
    const auto parts=nativePromoSourceLabel(key).split("**");
    QString text;QList<QTextLayout::FormatRange> formats;
    for(int i=0;i<parts.size();++i){if(i%2){QTextLayout::FormatRange range;range.start=text.size();range.length=parts[i].size();range.format.setFontWeight(QFont::DemiBold);formats.push_back(range);}text+=parts[i];}
    auto layout=std::make_unique<QTextLayout>(text,textFont(12));layout->setFormats(formats);
    QTextOption option;option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);layout->setTextOption(option);
    layout->beginLayout();for(int i=0;;++i){auto line=layout->createLine();if(!line.isValid())break;line.setLineWidth(std::max(1,stars?std::min(width-48,catalog()["layout"].toObject()["credits"].toObject()["about_max_width"].toInt()):width-48));line.setPosition(QPointF(0,i*18));}layout->endLayout();return layout;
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
QImage premiumMask(const QJsonObject& layer,qreal dpr,QColor color=Qt::white) {
    const auto side=layer.value("size").toInt(24);
    QImage result;
    if(layer.contains("svg")) {
        result=QImage(QSize(side,side)*dpr,QImage::Format_ARGB32_Premultiplied); result.fill(Qt::transparent); result.setDevicePixelRatio(dpr);
        QPainter painter(&result); QSvgRenderer svg(QByteArray::fromBase64(layer.value("svg").toString().toLatin1())); svg.render(&painter,QRectF(0,0,side,side));
    } else {
        const auto images=layer.value("png").toArray(); const int scale=std::clamp(qCeil(dpr),1,3);
        result.loadFromData(QByteArray::fromBase64(images.at(scale-1).toString().toLatin1())); result.setDevicePixelRatio(scale);
        result=desktop_assets::native_grayscale_mask(result,color);result.setDevicePixelRatio(scale);return result;
    }
    if(!result.isNull()) { QPainter painter(&result); painter.setCompositionMode(QPainter::CompositionMode_SourceIn); painter.fillRect(result.rect(),color); }
    return result;
}

QJsonObject localized_feature(QJsonObject value) {
    for (const auto* field : {"title", "about"}) {
        const auto key = value[QString::fromLatin1(field)+"_key"].toString().toLatin1();
        if (!key.isEmpty()) {
            value[QLatin1String(field)] = native_language_text(key.constData(), value[QLatin1String(field)].toString());
        }
    }
    return value;
}

class FeatureRow final : public NativeSettingsRow {
public:
    FeatureRow(QJsonObject value,int index,int count,QWidget* parent):NativeSettingsRow({}, {}, {},parent),value_(localized_feature(std::move(value))),index_(index),count_(count) {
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

class FeatureDot final : public NativeSettingsRow {
public:
    FeatureDot(int index,int count,QWidget* parent):NativeSettingsRow({}, {}, {},parent),index_(index),count_(count){setFixedSize(14,14);setFocusPolicy(Qt::StrongFocus);setCursor(Qt::PointingHandCursor);}
    bool selected=false;
protected:
    void paintEvent(QPaintEvent*)override{QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);p.setBrush(selected ? gradientAt(buttonStops(),qreal(index_)/std::max(1,count_-1)) : native_theme_color("windowBgRipple",QColor(design::active_theme().border)));p.drawEllipse(QRect(4,4,6,6));if(hasFocus()){p.setBrush(Qt::NoBrush);p.setPen(QPen(QColor(design::active_theme().primary),1));p.drawEllipse(QRect(1,1,12,12));}}
private:int index_,count_;
};
}

NativePromoCover::NativePromoCover(Kind kind,QWidget* parent):QWidget(parent),kind_(kind){setObjectName(kind==Kind::Business?"businessCover":kind==Kind::Stars?"starsCover":"premiumCover");}
    int NativePromoCover::naturalHeight(int width)const {
        if(kind_==Kind::Business)return catalog()["business"].toObject()["cover_height"].toInt();
        return subscribed ? 202 : 202+std::max(0,coverAbout(width,kind_==Kind::Stars)->lineCount()*18-18);
    }
    void NativePromoCover::paintEvent(QPaintEvent*) {
        const bool stars=kind_==Kind::Stars,business=kind_==Kind::Business;const auto credits=catalog()["layout"].toObject()["credits"].toObject();const int starTop=stars?credits["star_top"].toInt():37;
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);QLinearGradient gradient(QPointF(0,height()*2./3),QPointF(width(),height()/3.));gradient.setStops(buttonStops());
        const bool dark=design::is_dark_theme();if(stars){p.fillRect(rect(),native_theme_color("boxBg",QColor(design::active_theme().surface)));}else if(dark){p.fillRect(rect(),native_theme_color("boxBg",QColor(design::active_theme().surface)));p.fillRect(rect(),native_theme_color("shadowFg",QColor(0,0,0,24)));p.fillRect(rect(),native_theme_color("shadowFg",QColor(0,0,0,24)));}else p.fillRect(rect(),gradient);
        const qreal progress=std::clamp(qreal(height()-56)/std::max(1,expandedHeight-56),qreal(0),qreal(1));
        const qreal body=1.-std::clamp((1.-progress)/.90,qreal(0),qreal(1));
        if(body>0){p.save();p.setOpacity(body);const QRectF target((width()-84*body)/2.,starTop*body,84*body,81*body);
            if(business){static const auto logo=[] {QImage image;image.loadFromData(QByteArray::fromBase64(catalog()["business"].toObject()["logo_png"].toString().toLatin1()));return image;}();p.setRenderHint(QPainter::SmoothPixmapTransform);p.drawImage(target,logo);}
            else {auto bytes=QByteArray::fromBase64(catalog()["star_svg"].toString().toLatin1());if(dark||stars){QByteArray stops;const auto colors=stars?QGradientStops{{0,native_theme_color("creditsBg1",QColor("#f8b532"))},{1,native_theme_color("creditsBg2",QColor("#f19d18"))}}:buttonStops();for(const auto& stop:colors)stops+="<stop offset='"+QByteArray::number(stop.first)+"' stop-color='"+stop.second.name().toLatin1()+"'/>";bytes.replace("gradientPlaceholder","<linearGradient id='Gradient2' x1='0' x2='1' y1='1' y2='0'>"+stops+"</linearGradient>");bytes.replace("#fff","url(#Gradient2)");}QSvgRenderer svg(bytes);svg.render(&p,target);}p.restore();}
        const auto labels=catalog()["labels"].toObject();const auto title=labels[business?"lng_business_title":stars?"lng_credits_summary_title":subscribed?"lng_premium_summary_title_subscribed":"lng_premium_summary_title"].toString();
        const auto titleFont=textFont(stars?credits["title_font"].toInt():16,true);QPainterPath path;path.addText(0,QFontMetrics(titleFont).ascent(),titleFont,title);const auto bounds=path.boundingRect();
        p.save();p.translate(56+((width()-bounds.width())/2.-56)*progress,20+(starTop+81+18-20)*progress);p.translate(bounds.center());p.scale(1.+.15*progress,1.+.15*progress);p.translate(-bounds.center());p.fillPath(path,stars?native_theme_color("windowBoldFg",ink()):QColor(Qt::white));p.restore();
        if(body>0&&(!subscribed||business)){auto about=coverAbout(width(),stars,business,subscribed);p.save();p.setOpacity(body);p.setPen(stars?native_theme_color("boxTitleFg",ink()):QColor(Qt::white));about->draw(&p,QPointF(stars?(width()-std::min(width()-48,credits["about_max_width"].toInt()))/2.:24,starTop*body+81*body+18+bounds.height()+11));p.restore();}
    }

QJsonObject subscriptionLayout(){return catalog()["layout"].toObject()["subscription"].toObject();}
QMargins subscriptionMargins(const char* name) {
    const auto a=subscriptionLayout()[name].toArray();return QMargins(a[0].toInt(),a[1].toInt(),a[2].toInt(),a[3].toInt());
}
QString subscriptionLabel(const char* key,const QString& cost={}) {
    return catalog()["labels"].toObject()[key].toString().replace("{cost}",cost);
}
QString subscriptionDuration(int months) {
    const auto labels=catalog()["labels"].toObject();const QString key="lng_premium_subscribe_months_"+QString::number(months);
    return labels.contains(key)?labels[key].toString():labels[months==1?"lng_months#one":"lng_months#other"].toString().replace("{count}",QString::number(months));
}
class SubscriptionRow final:public NativeSettingsRow {
public:
    NativePremiumSubscriptionOption option;
    std::function<void(int)> navigate;
    SubscriptionRow(NativePremiumSubscriptionOption value,int index,int count,QWidget* parent)
    :NativeSettingsRow({},{},{},parent),option(std::move(value)),index_(index),count_(count) {
        setObjectName("premiumSubscription_"+option.id);setCheckable(true);setAutoExclusive(true);
        setAccessibleName(subscriptionDuration(option.months));
        setAccessibleDescription(option.monthlyCost+"; "+option.totalCost+"; "+option.discount);
        setFocusPolicy(Qt::StrongFocus);setCursor(Qt::PointingHandCursor);
        setFixedHeight(subscriptionLayout()["row_height"].toInt());
        animation_.setDuration(subscriptionLayout()["animation_duration"].toInt());
        connect(this,&QAbstractButton::toggled,this,[this](bool checked){
            animation_.stop();animation_.setStartValue(progress_);animation_.setEndValue(checked?1.:0.);animation_.start();
        });
        connect(&animation_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){progress_=value.toReal();update();});
    }
    void finishAnimation(){animation_.stop();progress_=isChecked()?1.:0.;update();}
protected:
    void keyPressEvent(QKeyEvent* event)override {
        if(event->key()==Qt::Key_Up||event->key()==Qt::Key_Left||event->key()==Qt::Key_Down||event->key()==Qt::Key_Right){
            if(navigate&&!event->isAutoRepeat())navigate(event->key()==Qt::Key_Up||event->key()==Qt::Key_Left?-1:1);
            event->accept();return;
        }
        NativeSettingsRow::keyPressEvent(event);
    }
    void paintEvent(QPaintEvent* event)override {
        NativeSettingsRow::paintEvent(event);QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        const auto st=subscriptionLayout(),radio=st["radio"].toObject();const auto margins=subscriptionMargins("row_margins");
        const qreal diameter=radio["diameter"].toDouble(),thickness=radio["thickness"].toDouble();
        const qreal x=margins.left(),y=(height()-diameter)/2.;
        auto* root=parentWidget()->parentWidget();const int origin=mapTo(root,QPoint()).y();
        int from=origin-index_*height(),to=origin+(count_-index_)*height();
        for(auto* widget:root->findChildren<QWidget*>())if(const auto* row=dynamic_cast<const SubscriptionRow*>(widget)){
            const int top=row->mapTo(root,QPoint()).y();if(row->index_==0)from=top;if(row->index_==count_-1)to=top+row->height();
        }
        QLinearGradient gradient(0,from-origin,0,to-origin);
        gradient.setColorAt(0,buttonStops()[0].second);gradient.setColorAt(1,buttonStops()[1].second);
        const qreal skip=radio["outerSkip"].toDouble()/10.+thickness/2;
        const QRectF outer(x+skip,y+skip,diameter-2*skip,diameter-2*skip);
        p.setBrush(Qt::NoBrush);p.setPen(QPen(native_theme_color("checkboxFg",ink(true)),thickness));p.drawEllipse(outer);
        if(progress_>0){
            p.save();p.setOpacity(progress_);p.setPen(QPen(QBrush(gradient),thickness));p.drawEllipse(outer);p.setPen(Qt::NoPen);p.setBrush(gradient);
            const qreal inner=diameter/2.*(1.-progress_)+radio["skip"].toDouble()/10.*progress_;
            p.drawEllipse(QRectF(x+inner,y+inner,diameter-2*inner,diameter-2*inner));p.restore();
        }
        const int left=st["text_left"].toInt(),right=width()-margins.right(),top=st["subtitle_top"].toInt();
        const auto title=subscriptionDuration(option.months);
        const auto rightText=subscriptionLabel("lng_premium_gift_per",option.monthlyCost);
        p.setFont(textFont(13));const int priceWidth=std::min(right-left,QFontMetrics(p.font()).horizontalAdvance(rightText));
        p.setPen(ink());p.drawText(QRect(left,0,std::max(0,right-left),height()),Qt::AlignRight|Qt::AlignVCenter,p.fontMetrics().elidedText(rightText,Qt::ElideRight,std::max(0,right-left)));
        const int available=std::max(0,right-priceWidth-12-left);
        p.setFont(textFont(13,true));const auto titleFont=p.font();
        if(option.months==1&&option.discount.isEmpty())p.drawText(QRect(left,0,available,height()),Qt::AlignLeft|Qt::AlignVCenter,p.fontMetrics().elidedText(title,Qt::ElideRight,available));
        else {
            p.drawText(left,top+p.fontMetrics().ascent(),p.fontMetrics().elidedText(title,Qt::ElideRight,available));
            if(!option.discount.isEmpty()){
                const auto pad=subscriptionMargins("badge_margins");const auto shift=st["badge_shift"].toArray();
                p.setFont(textFont(st["badge_font"].toInt(),true));const int badgeWidth=p.fontMetrics().horizontalAdvance(option.discount)+pad.left()+pad.right(),badgeHeight=st["badge_height"].toInt();
                const int badgeX=left+QFontMetrics(titleFont).horizontalAdvance(title)+shift[0].toInt();
                const int badgeY=top+(QFontMetrics(titleFont).height()-badgeHeight)/2+shift[1].toInt();
                if(badgeX+badgeWidth<=right-priceWidth-12){
                    const QRect badge(badgeX,badgeY,badgeWidth,badgeHeight);p.setPen(Qt::NoPen);p.setBrush(gradient);p.drawRoundedRect(badge,st["badge_radius"].toInt(),st["badge_radius"].toInt());
                    p.setPen(native_theme_color("premiumButtonFg",Qt::white));p.drawText(badge,Qt::AlignCenter,option.discount);
                }
            }
            if(option.months!=1){
                p.save();p.setClipRect(QRect(left,height()/2,available,height()-height()/2));
                p.setPen(ink(true));p.setFont(textFont(st["subtitle_font"].toInt()));int start=left;
                if(!option.previousTotal.isEmpty()){auto font=p.font();font.setStrikeOut(true);p.setFont(font);p.drawText(start,height()/2+1+p.fontMetrics().ascent(),option.previousTotal);start+=p.fontMetrics().horizontalAdvance(option.previousTotal+" ");font.setStrikeOut(false);p.setFont(font);}
                p.drawText(start,height()/2+1+p.fontMetrics().ascent(),p.fontMetrics().elidedText(subscriptionLabel("lng_premium_subscribe_total",option.totalCost),Qt::ElideRight,std::max(0,left+available-start)));p.restore();
            }
        }
    }
private:
    int index_,count_;qreal progress_=0;QVariantAnimation animation_;
};
class SubscriptionButton final:public NativeSettingsRow {
public:
    explicit SubscriptionButton(QWidget* parent,bool stars=false):NativeSettingsRow({},{},{},parent),ripple_(this),stars_(stars){
        setObjectName(stars?"starsTopUp":"premiumSubscribe");setFocusPolicy(Qt::StrongFocus);setCursor(Qt::PointingHandCursor);setFixedHeight(style()["button_height"].toInt());
    }
protected:
    void paintEvent(QPaintEvent*)override {
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);QPainterPath clip;const int radius=subscriptionLayout()["button_radius"].toInt();clip.addRoundedRect(rect(),radius,radius);p.setClipPath(clip);
        QLinearGradient gradient(rect().topLeft(),rect().bottomRight());gradient.setStops(buttonStops());
        const auto active=native_theme_color("activeButtonBg",QColor(design::active_theme().primary));
        if(stars_)p.fillRect(rect(),native_theme_color(underMouse()?"activeButtonBgOver":"activeButtonBg",active));else p.fillRect(rect(),gradient);ripple_.paint(p,QColor(0,0,0,36));
        if(hasFocus()){p.setPen(QPen(native_theme_color("premiumButtonFg",Qt::white),1));p.setBrush(Qt::NoBrush);p.drawRoundedRect(rect().adjusted(2,2,-2,-2),radius,radius);}
        p.setFont(textFont(13,true));p.setPen(native_theme_color("premiumButtonFg",Qt::white));
        if(stars_){
            const auto label=p.fontMetrics().elidedText(text(),Qt::ElideRight,std::max(1,width()-48));
            const int start=(width()-24-p.fontMetrics().horizontalAdvance(" "+label))/2,top=(height()-20)/2;
            p.setPen(Qt::NoPen);p.setBrush(native_theme_color("activeButtonFg",Qt::white));p.drawEllipse(QRectF(start+2,top+2,16,16));
            const auto symbol=catalog()["layout"].toObject()["credits"].toObject()["icons"].toObject()["add"].toString();
            for(const auto& raw:catalog()["masks"].toObject()[symbol].toArray())p.drawImage(QPointF(start,top),premiumMask(raw.toObject(),devicePixelRatioF(),active));
            p.setPen(native_theme_color("activeButtonFg",Qt::white));p.drawText(QRect(start+24,style()["button_text_top"].toInt(),width()-start-24,height()),Qt::AlignLeft|Qt::AlignTop," "+label);
        }else p.drawText(QRect(8,style()["button_text_top"].toInt(),std::max(1,width()-16),height()),Qt::AlignHCenter|Qt::AlignTop,p.fontMetrics().elidedText(text(),Qt::ElideRight,std::max(1,width()-16)));
    }
    void mousePressEvent(QMouseEvent* e)override{if(isEnabled()&&e->button()==Qt::LeftButton)ripple_.start(e->position(),rect());NativeSettingsRow::mousePressEvent(e);}
    void mouseReleaseEvent(QMouseEvent* e)override{ripple_.stop();NativeSettingsRow::mouseReleaseEvent(e);}
    void keyPressEvent(QKeyEvent* e)override{if(!e->isAutoRepeat()&&(e->key()==Qt::Key_Return||e->key()==Qt::Key_Enter||e->key()==Qt::Key_Space))ripple_.start(rect().center(),rect());NativeSettingsRow::keyPressEvent(e);}
    void keyReleaseEvent(QKeyEvent* e)override{ripple_.stop();NativeSettingsRow::keyReleaseEvent(e);}
    void hideEvent(QHideEvent* e)override{ripple_.clear();NativeSettingsRow::hideEvent(e);}
    void focusOutEvent(QFocusEvent* e)override{ripple_.clear();NativeSettingsRow::focusOutEvent(e);}
    void changeEvent(QEvent* e)override{if(e->type()==QEvent::EnabledChange&&!isEnabled())ripple_.clear();NativeSettingsRow::changeEvent(e);}
private:
    QJsonObject style()const{return stars_?catalog()["layout"].toObject()["credits"].toObject():subscriptionLayout();}
    NativeRippleAnimation ripple_;bool stars_;
};
QAbstractButton* createNativeStarsTopUpButton(QWidget* parent){return new SubscriptionButton(parent,true);}
QString nativePromoSourceLabel(const char* key){return native_language_text(key,catalog()["labels"].toObject()[key].toString());}
QImage nativeBusinessMoreArrow(qreal dpr,const QColor& color){
    const int scale=std::clamp(qCeil(dpr),1,3);QImage image;
    image.loadFromData(QByteArray::fromBase64(catalog()["business"].toObject()["more_arrow"].toArray()[scale-1].toString().toLatin1()));
    image=desktop_assets::native_grayscale_mask(image,color);image.setDevicePixelRatio(scale);return image;
}
QIcon nativePromoSourceIcon(const QString& symbol,const QColor& color){
    QIcon result;const auto layers=catalog()["masks"].toObject()[symbol].toArray();
    if(layers.isEmpty())return result;
    for(const int scale:{1,2,3}){
        QImage frame(QSize(24,24)*scale,QImage::Format_ARGB32_Premultiplied);frame.setDevicePixelRatio(scale);frame.fill(Qt::transparent);
        QPainter p(&frame);for(const auto& raw:layers){const auto layer=raw.toObject();const auto offset=layer["offset"].toArray();p.drawImage(QPoint(offset[0].toInt(),offset[1].toInt()),premiumMask(layer,scale,color));}
        p.end();result.addPixmap(QPixmap::fromImage(frame));
    }
    return result;
}
QImage nativePromoCreditStar(int height,qreal dpr) {
    auto bytes=QByteArray::fromBase64(catalog()["star_svg"].toString().toLatin1());
    const QGradientStops colors={{0,native_theme_color("creditsBg1",QColor("#f8b532"))},{1,native_theme_color("creditsBg2",QColor("#f19d18"))}};
    QByteArray stops;for(const auto& stop:colors)stops+="<stop offset='"+QByteArray::number(stop.first)+"' stop-color='"+stop.second.name().toLatin1()+"'/>";
    bytes.replace("gradientPlaceholder","<linearGradient id='Gradient2' x1='0' x2='1' y1='1' y2='0'>"+stops+"</linearGradient>");bytes.replace("#fff","url(#Gradient2)");
    bytes.replace("stroke=\"none\"","stroke=\""+native_theme_color("creditsStroke",QColor("#de971b")).name().toLatin1()+"\"");bytes.replace("stroke-width=\"1\"","stroke-width=\"3\"");
    QSvgRenderer svg(bytes);svg.setViewBox(svg.viewBoxF().adjusted(-3,-3,3,3));
    QImage result(QSize(qCeil(height*dpr),qCeil(height*dpr)),QImage::Format_ARGB32_Premultiplied);result.setDevicePixelRatio(dpr);result.fill(Qt::transparent);
    QPainter p(&result);svg.render(&p,QRectF(.6,.6,height-1.2,height-1.2));return result;
}
void paintPremiumDivider(QWidget* widget,QPainter& p) {
    p.fillRect(widget->rect(),native_theme_color("boxDividerBg",QColor(design::active_theme().surface_muted)));
    const int scale=std::clamp(qCeil(widget->devicePixelRatioF()),1,3);
    for(const auto& kind:{QString("top"),QString("bottom")}){
        if(kind=="bottom"&&widget->property("nativeDividerBottomShadow").isValid()&&!widget->property("nativeDividerBottomShadow").toBool())continue;
        const auto bytes=catalog()["dividers"].toObject()[kind].toArray();QImage image;
        image.loadFromData(QByteArray::fromBase64(bytes.at(scale-1).toString().toLatin1()));
        image=desktop_assets::native_grayscale_mask(image,native_theme_color("boxDividerFg",QColor(0,0,0,24)));image.setDevicePixelRatio(scale);
        const qreal h=image.deviceIndependentSize().height();p.drawImage(QRectF(0,kind=="top"?0:widget->height()-h,widget->width(),h),image);
    }
}
class SubscriptionDivider final:public QWidget {
public:explicit SubscriptionDivider(QWidget* parent):QWidget(parent){setObjectName("premiumSubscriptionDivider");setFixedHeight(subscriptionLayout()["divider_height"].toInt());}
protected:void paintEvent(QPaintEvent*)override{QPainter p(this);paintPremiumDivider(this,p);}
};
QWidget* createNativePromoDivider(QWidget* parent){return new SubscriptionDivider(parent);}
QWidget* createNativePromoDivider(QWidget* parent,bool bottomShadow){auto* result=createNativePromoDivider(parent);result->setProperty("nativeDividerBottomShadow",bottomShadow);return result;}

struct NativePremiumPage::Impl {
    QScrollArea* scroll=nullptr;NativePromoCover* cover=nullptr;QWidget* body=nullptr;QWidget* spacer=nullptr;
    QToolButton* back=nullptr;QToolButton* close=nullptr;QStringList ids;
    QWidget* options=nullptr;QWidget* footer=nullptr;SubscriptionButton* subscribe=nullptr;
    QVector<NativePremiumSubscriptionOption> offers;QVector<SubscriptionRow*> offerRows;
    QString selected;bool purchaseAvailable=false;
    Mode mode=Mode::Premium;QPointer<QWidget> extra;QWidget* headerSpace=nullptr;
    void refreshOfferVisibility() {
        options->setVisible(mode==Mode::Premium&&!cover->subscribed&&offers.size()>1);
        footer->setVisible(!cover->subscribed&&purchaseAvailable&&!offers.isEmpty());
    }
    void select(NativePremiumPage* page,int index,bool notify) {
        if(index<0||index>=offers.size())return;
        selected=offers[index].id;
        for(int i=0;i<offerRows.size();++i)offerRows[i]->setChecked(i==index);
        const auto label=subscriptionLabel("lng_premium_subscribe_button",offers[index].monthlyCost);
        subscribe->setText(label);subscribe->setAccessibleName(label);
        if(notify&&page->subscriptionSelected)page->subscriptionSelected(selected);
    }
    void rebuildOffers(NativePremiumPage* page) {
        auto* rows=qobject_cast<QVBoxLayout*>(options->layout());
        while(auto* item=rows->takeAt(0)){delete item->widget();delete item;}
        offerRows.clear();
        const auto pad=subscriptionMargins("options_padding");rows->setContentsMargins(0,pad.top(),0,pad.bottom());rows->setSpacing(0);
        const auto rowPad=subscriptionMargins("row_padding");
        for(int i=0;i<offers.size();++i){
            auto* wrap=new QWidget(options);auto* line=new QVBoxLayout(wrap);line->setContentsMargins(rowPad);line->setSpacing(0);
            auto* row=new SubscriptionRow(offers[i],i,offers.size(),wrap);line->addWidget(row);rows->addWidget(wrap);offerRows.push_back(row);
            // Rows have separate source-padding wrappers, so selection is owned here.
            row->setAutoExclusive(false);
            QObject::connect(row,&QAbstractButton::clicked,page,[this,page,i]{select(page,i,true);});
            row->navigate=[this,page,i](int direction){const int next=(i+offers.size()+direction)%offers.size();offerRows[next]->setFocus();select(page,next,true);};
        }
        rows->addWidget(new SubscriptionDivider(options));
        int selectedIndex=0;for(int i=0;i<offers.size();++i)if(offers[i].id==selected)selectedIndex=i;
        if(!offers.isEmpty())select(page,selectedIndex,false);else{selected.clear();subscribe->setText({});subscribe->setAccessibleName({});}
        for(auto* row:offerRows)row->finishAnimation();
        refreshOfferVisibility();
    }
    void layout(NativePremiumPage* page) {
        const int oldHeight=cover->expandedHeight,oldScroll=scroll->verticalScrollBar()->value();
        cover->expandedHeight=cover->naturalHeight(page->width());
        if(headerSpace)headerSpace->setFixedHeight(cover->expandedHeight);
        spacer->setFixedHeight(mode==Mode::Business?0:cover->expandedHeight);
        if(oldScroll>0)scroll->verticalScrollBar()->setValue(std::max(0,oldScroll+cover->expandedHeight-oldHeight));
        cover->setGeometry(0,0,page->width(),mode==Mode::Business?cover->expandedHeight:std::max(56,cover->expandedHeight-scroll->verticalScrollBar()->value()));
        back->move(0,0);close->move(page->width()-48,0);back->raise();close->raise();
    }
};
NativePremiumPage::NativePremiumPage(QWidget* parent,QScrollArea* scroll,QToolButton* back,QToolButton* close,Mode mode):QWidget(parent),impl_(std::make_unique<Impl>()) {
    setAutoFillBackground(true);auto colors=palette();colors.setColor(QPalette::Window,native_theme_color("boxBg",QColor(design::active_theme().surface)));setPalette(colors);
    setObjectName(mode==Mode::Business?"businessPage":"premiumPage");auto& s=*impl_;s.mode=mode;auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);layout->setSpacing(0);
    if(mode==Mode::Business){s.headerSpace=new QWidget(this);s.headerSpace->setFixedHeight(catalog()["business"].toObject()["cover_height"].toInt());layout->addWidget(s.headerSpace);}
    s.scroll=scroll ? scroll : new QScrollArea(this);s.scroll->setObjectName("premiumScroll");s.scroll->setFrameShape(QFrame::NoFrame);s.scroll->setWidgetResizable(true);s.scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);layout->addWidget(s.scroll);
    s.body=new QWidget();s.body->setAutoFillBackground(true);auto palette=s.body->palette();palette.setColor(QPalette::Window,QColor(design::active_theme().surface));s.body->setPalette(palette);
    auto* rows=new QVBoxLayout(s.body);rows->setContentsMargins(0,0,0,6);rows->setSpacing(0);s.spacer=new QWidget();rows->addWidget(s.spacer);
    s.options=new QWidget(s.body);s.options->setObjectName("premiumSubscriptionOptions");new QVBoxLayout(s.options);s.options->hide();rows->addWidget(s.options);rows->addSpacing(14);
    const auto features=mode==Mode::Business?catalog()["business"].toObject()["features"].toArray():catalog()["features"].toArray();
    for(int i=0;i<features.size();++i){const auto feature=features[i].toObject();const auto id=feature["id"].toString();s.ids.push_back(id);auto* row=new FeatureRow(feature,i,features.size(),s.body);rows->addWidget(row);connect(row,&QAbstractButton::clicked,this,[this,id]{if(featureRequested)featureRequested(id);});}
    rows->addStretch();s.scroll->setWidget(s.body);s.cover=new NativePromoCover(mode==Mode::Business?NativePromoCover::Kind::Business:NativePromoCover::Kind::Premium,this);
    s.footer=new QWidget(this);s.footer->setObjectName("premiumSubscribeFooter");auto* footer=new QVBoxLayout(s.footer);footer->setContentsMargins(subscriptionMargins("button_padding"));footer->setSpacing(0);s.subscribe=new SubscriptionButton(s.footer);footer->addWidget(s.subscribe);s.footer->hide();layout->addWidget(s.footer);
    connect(s.subscribe,&QAbstractButton::clicked,this,[this]{
        auto& state=*impl_;if(state.cover->subscribed||!state.purchaseAvailable)return;
        for(const auto& offer:state.offers)if(offer.id==state.selected){const auto selected=offer;if(subscriptionRequested)subscriptionRequested(selected);return;}
    });
    auto button=[&](QToolButton* supplied,const QString& kind,const QString& label){auto* result=supplied ? supplied : new QToolButton(this);result->setParent(this);result->setProperty("nativePhotoPreviewControl",true);result->setObjectName("premium"+label);result->setAccessibleName(label);result->setFixedSize(48,56);result->setIcon(desktop_assets::application_grayscale_icon(kind=="back"?":/native/icons/info/info_back":":/native/icons/info/info_close",Qt::white));result->setIconSize(QSize(24,24));result->setAutoRaise(true);return result;};
    s.back=button(back,"back","Back");s.close=button(close,"close","Close");
    if(mode==Mode::Business){s.back->setObjectName("businessBack");s.close->setObjectName("businessClose");}
    connect(s.back,&QToolButton::clicked,this,[this]{if(backRequested)backRequested();else if(closeRequested)closeRequested();});connect(s.close,&QToolButton::clicked,this,[this]{if(closeRequested)closeRequested();});
    connect(s.scroll->verticalScrollBar(),&QScrollBar::valueChanged,this,[this](int value){auto& state=*impl_;state.cover->setGeometry(0,0,width(),state.mode==Mode::Business?state.cover->expandedHeight:std::max(56,state.cover->expandedHeight-value));state.back->raise();state.close->raise();});
}
NativePremiumPage::~NativePremiumPage()=default;
void NativePremiumPage::setSubscribed(bool subscribed){if(impl_->cover->subscribed==subscribed)return;impl_->cover->subscribed=subscribed;impl_->refreshOfferVisibility();impl_->layout(this);impl_->cover->update();}
void NativePremiumPage::setSubscriptionOptions(QVector<NativePremiumSubscriptionOption> values,bool purchaseAvailable) {
    auto& state=*impl_;state.offers.clear();QStringList ids;
    for(auto& value:values){
        value.id=value.id.trimmed();
        if(value.id.isEmpty()||ids.contains(value.id)||value.months<=0||value.monthlyCost.trimmed().isEmpty()||(value.months!=1&&value.totalCost.trimmed().isEmpty()))continue;
        ids.push_back(value.id);state.offers.push_back(std::move(value));
    }
    state.purchaseAvailable=purchaseAvailable;state.rebuildOffers(this);
}
QString NativePremiumPage::selectedSubscriptionId()const{return impl_->selected;}
NativePremiumPage::Mode NativePremiumPage::mode()const{return impl_->mode;}
void NativePremiumPage::setExtraSection(QWidget* section){
    auto& state=*impl_;if(state.extra==section||section==this||section==state.body||(section&&section->isAncestorOf(this)))return;
    if(section)section->setParent(state.body);if(state.extra)delete state.extra.data();state.extra=section;
    if(section){auto* rows=qobject_cast<QVBoxLayout*>(state.body->layout());rows->insertWidget(rows->count()-1,section);}
    impl_->layout(this);
}
QStringList NativePremiumPage::featureIds()const{return impl_->ids;}
void NativePremiumPage::resizeEvent(QResizeEvent* event){impl_->layout(this);QWidget::resizeEvent(event);}

struct NativePremiumFeaturePreview::Impl {
    QJsonArray features;int current=0;QLabel* title=nullptr;QLabel* about=nullptr;QVector<FeatureDot*> dots;
};
NativePremiumFeaturePreview::NativePremiumFeaturePreview(QString feature,QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>()) {
    setObjectName("premiumFeaturePreview");auto& s=*impl_;
    const auto business=catalog()["business"].toObject();bool businessFeature=false;for(const auto& id:business["preview_order"].toArray())if(id.toString()==feature){businessFeature=true;break;}
    if(businessFeature)s.features=business["features"].toArray();
    else {const auto all=catalog()["features"].toArray();for(const auto& id:catalog()["preview_order"].toArray())for(const auto& row:all)if(row.toObject()["id"]==id){s.features.append(row);break;}}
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

namespace {
QMargins detailsPadding(const char* name) {
    const auto values=catalog()["layout"].toObject()[name].toArray();
    return values.size()==4 ? QMargins(values[0].toInt(),values[1].toInt(),values[2].toInt(),values[3].toInt()) : QMargins();
}
QString detailsRichText(const QString& value) {
    const auto parts=value.toHtmlEscaped().split("**");QString result;
    for(int i=0;i<parts.size();++i)result+=(i%2 ? "<span style='font-weight:600'>"+parts[i]+"</span>" : parts[i]);
    return result.replace("\n","<br>");
}
QLabel* detailsLabel(const QString& text,bool title,QWidget* parent) {
    auto* result=new QLabel(parent);result->setFont(textFont(catalog()["layout"].toObject()["font_size"].toInt(13),title));
    result->setWordWrap(true);result->setAttribute(Qt::WA_TransparentForMouseEvents);
    result->setTextFormat(title?Qt::PlainText:Qt::RichText);result->setText(title?text:detailsRichText(text));
    result->setStyleSheet("color:"+ink(!title).name()+";background:transparent");
    return result;
}
class PremiumLimitBar final : public QWidget {
public:
    PremiumLimitBar(int left,int right,QString rightText,QWidget* parent):QWidget(parent),left_(left),rightText_(std::move(rightText)) {
        setObjectName("premiumLimitBar");setFixedHeight(catalog()["layout"].toObject()["bar_height"].toInt(28));
        setProperty("nativeLimitLeft",left);setProperty("nativeLimitRight",right);setProperty("nativeLimitRightText",rightText_);
        setAccessibleName(catalog()["labels"].toObject()["lng_premium_free"].toString()+": "+QString::number(left)+", "+catalog()["labels"].toObject()["lng_premium"].toString()+": "+rightText_);
    }
protected:
    void paintEvent(QPaintEvent*)override {
        const auto data=catalog()["layout"].toObject();const int skip=data["bar_text_skip"].toInt(11);
        const int split=qRound(width()*data["bar_ratio"].toDouble(.5));QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        int from=0,to=height(),current=0;
        auto* group=parentWidget()?parentWidget()->parentWidget():nullptr;
        if(group) {
            current=mapTo(group,QPoint()).y();from=current;to=current+height();
            for(auto* widget:group->findChildren<QWidget*>())if(auto* bar=dynamic_cast<PremiumLimitBar*>(widget)) {
                const int top=bar->mapTo(group,QPoint()).y();from=std::min(from,top);to=std::max(to,top+bar->height());
            }
        }
        auto stops=iconStops();for(auto& stop:stops)stop.first=1.-stop.first;std::reverse(stops.begin(),stops.end());
        QLinearGradient gradient(0,from-current,0,to-current);gradient.setStops(stops);
        QPainterPath shape;const int radius=data["bar_radius"].toInt(5);shape.addRoundedRect(QRectF(rect()),radius,radius);
        p.save();p.setClipPath(shape);p.fillRect(rect(),native_theme_color("windowBgOver",QColor(design::active_theme().hover)));
        p.fillRect(QRect(split,0,width()-split,height()),gradient);p.restore();
        p.setFont(textFont(data["font_size"].toInt(13),true));const QFontMetrics metrics(p.font());
        const auto labels=catalog()["labels"].toObject();const QString free=labels["lng_premium_free"].toString(),premium=labels["lng_premium"].toString();
        const QString leftText=left_?QString::number(left_):QString();const int baseline=(height()-metrics.height())/2+metrics.ascent();
        if(split>=metrics.horizontalAdvance(free)+metrics.horizontalAdvance(leftText)+3*skip) {
            p.setPen(native_theme_color("windowFg",ink()));p.drawText(skip,baseline,free);
            p.drawText(split-skip-metrics.horizontalAdvance(leftText),baseline,leftText);
        }
        const int rightWidth=width()-split,countWidth=metrics.horizontalAdvance(rightText_);
        if(rightWidth>=2*countWidth+3*skip) {
            p.setPen(native_theme_color("activeButtonFg",Qt::white));const int available=rightWidth-countWidth-2*skip;
            const QString label=metrics.horizontalAdvance(premium)>available?metrics.elidedText(premium,Qt::ElideRight,available):premium;
            p.drawText(split+skip,baseline,label);p.drawText(width()-skip-countWidth,baseline,rightText_);
        }
    }
private:
    int left_;QString rightText_;
};
class PremiumDetailsRow final : public QWidget {
public:
    PremiumDetailsRow(QJsonObject value,QString about,int index,int count,QWidget* parent):QWidget(parent),value_(localized_feature(std::move(value))),index_(index),count_(count) {
        setObjectName("premiumDetail_"+value_["id"].toString());setAccessibleName(value_["title"].toString());setAccessibleDescription(about);
        title_=detailsLabel(value_["title"].toString(),true,this);title_->setObjectName("premiumDetailTitle_"+value_["id"].toString());
        about_=detailsLabel(about,false,this);about_->setObjectName("premiumDetailAbout_"+value_["id"].toString());
        if(value_.contains("left")) {
            const int left=value_["left"].toInt(),right=value_["right"].toInt();
            const QString rightText=value_.contains("right_text")?value_["right_text"].toString():right?QString::number(right):QString();
            bar_=new PremiumLimitBar(left,right,rightText,this);
        }
        setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
    }
    QSize sizeHint()const override{return QSize(364,heightForWidth(width()>100?width():364));}
    bool hasHeightForWidth()const override{return true;}
    int heightForWidth(int width)const override {
        const auto title=detailsPadding(bar_?"title_padding":"icon_title_padding"),about=detailsPadding(bar_?"about_padding":"icon_about_padding");
        return title.top()+std::max(0,title_->heightForWidth(std::max(1,width-title.left()-title.right())))+title.bottom()
            +about.top()+std::max(0,about_->heightForWidth(std::max(1,width-about.left()-about.right())))+about.bottom()
            +(bar_?detailsPadding("line_padding").top()+bar_->height()+detailsPadding("line_padding").bottom():0);
    }
protected:
    void resizeEvent(QResizeEvent* event)override {
        const auto title=detailsPadding(bar_?"title_padding":"icon_title_padding"),about=detailsPadding(bar_?"about_padding":"icon_about_padding");
        const int titleWidth=std::max(1,width()-title.left()-title.right()),titleHeight=std::max(0,title_->heightForWidth(titleWidth));
        title_->setGeometry(title.left(),title.top(),titleWidth,titleHeight);
        const int aboutWidth=std::max(1,width()-about.left()-about.right()),aboutHeight=std::max(0,about_->heightForWidth(aboutWidth));
        const int aboutTop=title.top()+titleHeight+title.bottom()+about.top();about_->setGeometry(about.left(),aboutTop,aboutWidth,aboutHeight);
        if(bar_){const auto line=detailsPadding("line_padding");bar_->setGeometry(line.left(),aboutTop+aboutHeight+about.bottom()+line.top(),std::max(0,width()-line.left()-line.right()),bar_->height());}
        if(height()!=heightForWidth(width()))setFixedHeight(heightForWidth(width()));QWidget::resizeEvent(event);
    }
    void paintEvent(QPaintEvent*)override {
        if(bar_)return;
        const auto buttons=buttonStops();QGradientStops colors={{0,buttons[0].second},{.33,buttons[1].second},{.66,buttons[2].second},{1,iconStops()[0].second}};
        const QColor color=gradientAt(colors,count_>1?qreal(index_)/(count_-1):0.);
        const auto shift=catalog()["layout"].toObject()["icon_position"].toArray();const QPoint origin(shift[0].toInt(),title_->y()+shift[1].toInt());
        QPainter p(this);for(const auto& value:catalog()["masks"].toObject()[value_["icon"].toString()].toArray()) {
            const auto layer=value.toObject();const auto image=premiumMask(layer,devicePixelRatioF(),color);const auto offset=layer["offset"].toArray();
            p.drawImage(origin+QPoint(offset[0].toInt(),offset[1].toInt()),image);
        }
    }
private:
    QJsonObject value_;int index_,count_;QLabel* title_=nullptr;QLabel* about_=nullptr;PremiumLimitBar* bar_=nullptr;
};
class PremiumDetailsFooter final : public QWidget {
public:
    PremiumDetailsFooter(QString text,QWidget* parent):QWidget(parent) {
        setObjectName("premiumDetailsFooter");auto* layout=new QVBoxLayout(this);const auto margin=detailsPadding("divider_label_padding");
        layout->setContentsMargins(margin);layout->setSpacing(0);layout->addWidget(detailsLabel(text,false,this));
    }
protected:
    void paintEvent(QPaintEvent*)override {
        QPainter p(this);paintPremiumDivider(this,p);
    }
};
}
struct NativePremiumDetailsList::Impl {
    QString feature;QScrollArea* scroll=nullptr;QMap<QString,int> overrides;std::optional<int> accountLimit;int rows=0;
    int preferredHeight(int width)const {
        int height=detailsPadding("line_padding").bottom()*(feature=="double_limits"?2:1);
        if(auto* content=scroll?scroll->widget():nullptr)for(auto* widget:content->findChildren<QWidget*>(QString(),Qt::FindDirectChildrenOnly)) {
            if(auto* row=dynamic_cast<PremiumDetailsRow*>(widget))height+=row->heightForWidth(width);
            else if(auto* footer=dynamic_cast<PremiumDetailsFooter*>(widget))height+=std::max(0,footer->layout()->totalHeightForWidth(width));
        }
        return height;
    }
    void rebuild(NativePremiumDetailsList* page) {
        auto* content=new QWidget();content->setObjectName("premiumDetailsContent");content->setAutoFillBackground(true);
        auto colors=content->palette();colors.setColor(QPalette::Window,native_theme_color("boxBg",QColor(design::active_theme().surface)));content->setPalette(colors);
        auto* layout=new QVBoxLayout(content);layout->setContentsMargins(0,0,0,0);layout->setSpacing(0);
        const auto detail=catalog()["details"].toObject()[feature].toObject();QJsonArray entries;
        for(const auto& raw:detail["rows"].toArray()) {
            auto entry=raw.toObject();
            if(entry.contains("left")) {
                if(entry.contains("left_key")) {
                    const auto left=entry["left_key"].toString(),right=entry["right_key"].toString();
                    if(overrides.contains(left))entry["left"]=overrides[left];if(overrides.contains(right))entry["right"]=overrides[right];
                }
                if(entry["left"].toInt()>=entry["right"].toInt())continue;
                if(entry["account_limit"].toBool()) {
                    const auto domain=catalog()["domain"].toObject();const int first=domain["accounts_default"].toInt(),last=domain["accounts_premium"].toInt();
                    const int available=std::clamp(accountLimit.value_or(first),first,last),next=available+1;
                    entry["right_text"]=next>=last?QString::number(last):QString::number(next)+"+";
                }
            }
            entries.append(entry);
        }
        rows=entries.size();
        for(int i=0;i<entries.size();++i) {
            const auto entry=entries[i].toObject();const auto variants=entry["about"].toObject();const int count=entry["right"].toInt();
            const QString about=variants[count==1?"one":"other"].toString().replace("{count}",QString::number(count));
            layout->addWidget(new PremiumDetailsRow(entry,about,i,entries.size(),content));
        }
        const int skip=detailsPadding("line_padding").bottom();layout->addSpacing(feature=="double_limits"?skip*2:skip);
        if(detail.contains("footer"))layout->addWidget(new PremiumDetailsFooter(detail["footer"].toString(),content));
        layout->addStretch();scroll->setWidget(content);
        page->setAccessibleName(detail["title"].toString());
    }
};
NativePremiumDetailsList::NativePremiumDetailsList(QString feature,QWidget* parent,QScrollArea* scroll):QWidget(parent),impl_(std::make_unique<Impl>()) {
    setObjectName("premiumDetailsList");impl_->feature=std::move(feature);auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);layout->setSpacing(0);
    impl_->scroll=scroll?scroll:new QScrollArea(this);impl_->scroll->setObjectName("premiumDetailsScroll");impl_->scroll->setFrameShape(QFrame::NoFrame);impl_->scroll->setWidgetResizable(true);
    impl_->scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);if(!scroll)impl_->scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(impl_->scroll);impl_->rebuild(this);
}
NativePremiumDetailsList::~NativePremiumDetailsList()=default;
bool NativePremiumDetailsList::supports(const QString& feature){return catalog()["details"].toObject().contains(feature);}
QString NativePremiumDetailsList::featureId()const{return impl_->feature;}
QString NativePremiumDetailsList::title()const{return catalog()["details"].toObject()[impl_->feature].toObject()["title"].toString();}
int NativePremiumDetailsList::rowCount()const{return impl_->rows;}
QSize NativePremiumDetailsList::sizeHint()const{const int width=catalog()["layout"].toObject()["box_width"].toInt(364);return QSize(width,impl_->preferredHeight(width));}
void NativePremiumDetailsList::setLimitOverrides(QMap<QString,int> values,std::optional<int> accountLimit){impl_->overrides=std::move(values);impl_->accountLimit=accountLimit;impl_->rebuild(this);}

} // namespace telegram_like::client::app_desktop
