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
#include <QLineEdit>
#include <QCheckBox>
#include <QRegularExpressionValidator>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QElapsedTimer>
#include <QTimer>
#include <QPointer>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QSvgRenderer>
#include <QPainter>
#include <QPainterPath>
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

QString nativeStarsExactAmount(qint64 whole,int nano,bool showPlus){
    if(nano<0 || nano>=1000000000)return QString::fromUtf8("\xe2\x80\x94");
    const bool negative=whole<0;quint64 integer=0;int fraction=nano;
    if(negative){integer=quint64(-(whole+1));if(nano)fraction=1000000000-nano;else ++integer;}
    else integer=quint64(whole);
    auto result=QLocale(QLocale::English,QLocale::UnitedStates).toString(integer);
    if(fraction){auto digits=QString::number(fraction).rightJustified(9,'0');while(digits.endsWith('0'))digits.chop(1);result+='.'+digits;}
    return (negative?QString::fromUtf8("\xe2\x88\x92"):(showPlus&&(whole||nano)?QString("+"):QString()))+result;
}

namespace {
class StarsExactAmountLabel final:public QLabel {
public:
    explicit StarsExactAmountLabel(QWidget* parent=nullptr):QLabel(parent){setWordWrap(true);auto policy=sizePolicy();policy.setHorizontalPolicy(QSizePolicy::Ignored);policy.setHeightForWidth(true);setSizePolicy(policy);setMinimumWidth(0);}
    int heightForWidth(int width)const override{return QFontMetrics(font()).boundingRect(QRect(0,0,std::max(1,width),100000),Qt::AlignLeft|Qt::AlignTop|Qt::TextWrapAnywhere,text()).height();}
    QSize sizeHint()const override{return QSize(180,heightForWidth(180));}
    QSize minimumSizeHint()const override{return QSize(1,QFontMetrics(font()).height());}
protected:
    void paintEvent(QPaintEvent*)override{QPainter p(this);p.setRenderHint(QPainter::TextAntialiasing);p.setFont(font());p.setPen(palette().color(QPalette::WindowText));p.drawText(contentsRect(),Qt::AlignLeft|Qt::AlignTop|Qt::TextWrapAnywhere,text());}
};
class StarsRevenueActionButton final:public NativeSettingsRow {
public:
    explicit StarsRevenueActionButton(QString text,QWidget* parent=nullptr):NativeSettingsRow(std::move(text),{},{},parent),ripple_(this){setFixedHeight(40);setFocusPolicy(Qt::StrongFocus);setCursor(Qt::PointingHandCursor);}
protected:
    void paintEvent(QPaintEvent*)override{QPainter p(this);p.setRenderHint(QPainter::Antialiasing);QPainterPath clip;clip.addRoundedRect(rect(),4,4);p.setClipPath(clip);p.fillRect(rect(),native_theme_color(!isEnabled()?"windowSubTextFg":underMouse()?"activeButtonBgOver":"activeButtonBg",QColor("#3390ec")));ripple_.paint(p,QColor(0,0,0,36));p.setFont(starsFont(13,true));p.setPen(native_theme_color("activeButtonFg",Qt::white));p.drawText(rect().adjusted(6,0,-6,0),Qt::AlignCenter,p.fontMetrics().elidedText(text(),Qt::ElideRight,std::max(1,width()-12)));if(hasFocus()){p.setBrush(Qt::NoBrush);p.drawRoundedRect(rect().adjusted(2,2,-2,-2),3,3);}}
    void mousePressEvent(QMouseEvent* event)override{if(isEnabled()&&event->button()==Qt::LeftButton)ripple_.start(event->position(),rect());NativeSettingsRow::mousePressEvent(event);}
    void mouseReleaseEvent(QMouseEvent* event)override{ripple_.stop();NativeSettingsRow::mouseReleaseEvent(event);}
    void hideEvent(QHideEvent* event)override{ripple_.clear();NativeSettingsRow::hideEvent(event);}
    void focusOutEvent(QFocusEvent* event)override{ripple_.clear();NativeSettingsRow::focusOutEvent(event);}
private:NativeRippleAnimation ripple_;
};
class StarsRevenueChart final:public QWidget {
public:
    explicit StarsRevenueChart(QWidget* parent):QWidget(parent){setObjectName("starsRevenueChart");setFixedHeight(280);setMouseTracking(true);setFocusPolicy(Qt::StrongFocus);detail_=new QLabel(this);detail_->setObjectName("starsRevenuePointDetails");detail_->setTextFormat(Qt::PlainText);detail_->setMargin(8);detail_->setWordWrap(true);detail_->setStyleSheet("background:"+native_theme_color("boxBg",Qt::white).name()+";color:"+native_theme_color("boxTextFg",Qt::black).name()+";border:1px solid "+native_theme_color("shadowFg",QColor("#dddddd")).name()+";border-radius:4px");detail_->hide();}
    void setData(QVector<qint64> dates,QVector<NativeStarsRevenueSeries> series){bool same=dates==dates_&&series.size()==series_.size();for(int i=0;same&&i<series.size();++i)same=series[i].id==series_[i].id;if(same)for(int i=0;i<series.size();++i)series[i].hidden=series_[i].hidden;dates_=std::move(dates);series_=std::move(series);if(!same){first_=0;last_=std::max(0,int(dates_.size())-1);selected_=-1;detail_->hide();}else if(selected_>=0)select(selected_);publish();update();}
    bool seriesVisible(int index)const{return index>=0&&index<series_.size()&&!series_[index].hidden;}
    void setSeriesVisible(int index,bool visible){if(index<0||index>=series_.size())return;series_[index].hidden=!visible;if(selected_>=0)select(selected_);update();}
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);const auto ink=native_theme_color("windowSubTextFg",QColor("#888888"));p.setFont(starsFont(11));p.setPen(ink);const QRectF plot(24,12,std::max(1,width()-48),height()-84);if(dates_.isEmpty())return;
        qreal maximum=0;for(int i=first_;i<=last_;++i){qreal sum=0;for(const auto& line:series_)if(!line.hidden)sum+=qreal(line.values.value(i));maximum=std::max(maximum,sum);}if(maximum<=0)maximum=1;
        const auto count=last_-first_+1;const qreal step=plot.width()/std::max(1,count);for(int grid=0;grid<=4;++grid){const qreal y=plot.bottom()-plot.height()*grid/4.;p.setPen(native_theme_color("shadowFg",QColor("#e8e8e8")));p.drawLine(QPointF(plot.left(),y),QPointF(plot.right(),y));}
        for(int i=first_;i<=last_;++i){qreal bottom=plot.bottom();for(const auto& line:series_){if(line.hidden)continue;const qreal height=plot.height()*(qreal(line.values.value(i))/maximum);p.fillRect(QRectF(plot.left()+(i-first_)*step+1,bottom-height,std::max(1.,step-2),height),line.color);bottom-=height;}}
        p.setPen(ink);const auto day=[](qint64 seconds){return QLocale().toString(QDateTime::fromSecsSinceEpoch(seconds,Qt::UTC).date(),"MMM d");};p.drawText(QRectF(24,plot.bottom()+5,120,20),Qt::AlignLeft,day(dates_[first_]));p.drawText(QRectF(width()-144,plot.bottom()+5,120,20),Qt::AlignRight,day(dates_[last_]));
        const QRectF footer(24,height()-40,std::max(1,width()-48),28);p.fillRect(footer,native_theme_color("boxBgOver",QColor("#edf4f8")));const int total=std::max(1,int(dates_.size()));qreal footerMax=1;for(int i=0;i<total;++i){qreal sum=0;for(const auto& line:series_)if(!line.hidden)sum+=qreal(line.values.value(i));footerMax=std::max(footerMax,sum);}for(int i=0;i<total;++i){qreal bottom=footer.bottom();for(const auto& line:series_){if(line.hidden)continue;const qreal height=footer.height()*qreal(line.values.value(i))/footerMax;p.fillRect(QRectF(footer.left()+footer.width()*i/total,bottom-height,std::max(1.,footer.width()/total),height),line.color);bottom-=height;}}
        const auto left=footer.left()+footer.width()*first_/total,right=footer.left()+footer.width()*(last_+1)/total;p.setPen(QPen(native_theme_color("windowActiveTextFg",QColor("#3390ec")),2));p.setBrush(Qt::NoBrush);p.drawRect(QRectF(left,footer.top(),std::max(1.,right-left),footer.height()));p.fillRect(QRectF(left,footer.top(),4,footer.height()),native_theme_color("windowActiveTextFg",QColor("#3390ec")));p.fillRect(QRectF(right-4,footer.top(),4,footer.height()),native_theme_color("windowActiveTextFg",QColor("#3390ec")));
        if(selected_>=first_&&selected_<=last_){p.setPen(native_theme_color("boxTextFg",Qt::black));const qreal x=plot.left()+step*(selected_-first_+.5);p.drawLine(QPointF(x,plot.top()),QPointF(x,plot.bottom()));}
    }
    void mousePressEvent(QMouseEvent* event)override{if(event->button()!=Qt::LeftButton||dates_.isEmpty())return;setFocus();if(event->position().y()>=height()-45){const qreal x=(event->position().x()-24)/std::max(1,width()-48);const qreal left=qreal(first_)/dates_.size(),right=qreal(last_+1)/dates_.size();drag_=std::abs(x-left)<std::abs(x-right)?1:2;dragRange(event->position().x());}else select(pointIndex(event->position().x()));event->accept();}
    void mouseMoveEvent(QMouseEvent* event)override{if(drag_){dragRange(event->position().x());return;}if(!dates_.isEmpty()&&event->position().y()<height()-55)select(pointIndex(event->position().x()));}
    void mouseReleaseEvent(QMouseEvent*)override{drag_=0;}
    void leaveEvent(QEvent*)override{if(!drag_)detail_->hide();}
    void keyPressEvent(QKeyEvent* event)override{if(dates_.isEmpty())return;if(event->key()==Qt::Key_Left)select(std::max(first_,selected_<0?last_:selected_-1));else if(event->key()==Qt::Key_Right)select(std::min(last_,selected_<0?first_:selected_+1));else if(event->key()==Qt::Key_Escape){detail_->hide();selected_=-1;publish();update();}else QWidget::keyPressEvent(event);}
private:
    int pointIndex(qreal x)const{return std::clamp(first_+int((x-24)/std::max(1,width()-48)*(last_-first_+1)),first_,last_);}
    void dragRange(qreal x){const int value=std::clamp(int((x-24)/std::max(1,width()-48)*dates_.size()),0,std::max(0,int(dates_.size())-1));if(drag_==1)first_=std::min(value,last_);else last_=std::max(value,first_);if(selected_<first_||selected_>last_){selected_=-1;detail_->hide();}publish();update();}
    void select(int index){selected_=std::clamp(index,first_,last_);QString text=QLocale().toString(QDateTime::fromSecsSinceEpoch(dates_[selected_],Qt::UTC).date(),QLocale::LongFormat);for(const auto& line:series_)if(!line.hidden)text+='\n'+line.name+": "+nativeStarsExactAmount(line.values.value(selected_),0);detail_->setText(text);detail_->setMaximumWidth(std::max(80,std::min(300,width()-48)));detail_->adjustSize();detail_->move(std::max(0,width()-detail_->width()-24),16);detail_->raise();detail_->show();publish();update();}
    void publish(){setProperty("starsChartFirst",first_);setProperty("starsChartLast",last_);setProperty("starsChartSelected",selected_);setProperty("starsChartPointCount",int(dates_.size()));setAccessibleDescription(detail_->text());}
    QVector<qint64> dates_;QVector<NativeStarsRevenueSeries> series_;int first_=0,last_=0,selected_=-1,drag_=0;QLabel* detail_=nullptr;
};
}
struct NativeStarsStatisticsView::Impl {
    QWidget* content=nullptr;QLabel* state=nullptr;QLabel* error=nullptr;QPushButton* retry=nullptr;
    QLabel *available=nullptr,*current=nullptr,*total=nullptr,*availableUsd=nullptr,*currentUsd=nullptr,*totalUsd=nullptr,*balance=nullptr,*balanceUsd=nullptr;
    StarsRevenueChart* chart=nullptr;QWidget* chartWrap=nullptr;QVBoxLayout* legends=nullptr;QWidget* withdrawal=nullptr;QLineEdit* input=nullptr;StarsRevenueActionButton *collect=nullptr,*ads=nullptr;QPushButton* minimum=nullptr;QPushButton* learn=nullptr;
    NativeStarsRevenuePresentation data;bool initialized=false;QElapsedTimer received;
    qint64 limit()const{return std::max<qint64>(0,std::min(data.availableWhole,data.maximum));}
    void updateInput(){bool ok=false;const auto amount=input->text().toLongLong(&ok);const bool locked=data.nextWithdrawalAt.isValid();collect->setEnabled(data.withdrawalEnabled&&!locked&&ok&&amount>0&&amount<=limit());
        QString text;if(locked){const auto seconds=std::max<qint64>(0,data.nextWithdrawalAt.toSecsSinceEpoch()-data.nowSeconds-(received.isValid()?received.elapsed()/1000:0)-1);text=starsText("lng_bot_earn_balance_button_locked")+" "+QString::number(seconds/3600).rightJustified(2,'0')+":"+QString::number(seconds/60%60).rightJustified(2,'0')+":"+QString::number(seconds%60).rightJustified(2,'0');}
        else if(ok && amount>=data.availableWhole)text=starsText("lng_bot_earn_balance_button_all");else text=starsText(amount==1?"lng_bot_earn_balance_button#one":"lng_bot_earn_balance_button#other").replace("{emoji}","").replace("{count}",ok?QLocale(QLocale::English,QLocale::UnitedStates).toString(amount):QString());collect->setText(text.trimmed());minimum->setText(starsText(data.minimum==1?"lng_bot_earn_credits_out_minimal_link#one":"lng_bot_earn_credits_out_minimal_link#other").replace("{count}",QString::number(data.minimum)));}
};
NativeStarsStatisticsView::NativeStarsStatisticsView(QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>()){
    auto& s=*impl_;setObjectName("starsStatisticsView");setMinimumWidth(0);setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);auto* root=new QVBoxLayout(this);root->setContentsMargins(0,0,0,0);root->setSpacing(0);s.state=new QLabel();s.state->setObjectName("starsRevenueState");s.state->setWordWrap(true);s.state->setContentsMargins(24,16,24,16);root->addWidget(s.state);s.retry=new QPushButton(starsText("lng_retry"));s.retry->setObjectName("starsRevenueRetry");root->addWidget(s.retry);connect(s.retry,&QPushButton::clicked,this,[this]{if(retryRequested)retryRequested();});s.content=new QWidget();s.content->setMinimumWidth(0);s.content->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);auto* body=new QVBoxLayout(s.content);body->setContentsMargins(0,0,0,0);body->setSpacing(12);root->addWidget(s.content);
    auto title=[&](QVBoxLayout* where,const char* text){auto* label=new QLabel(starsText(text));label->setFont(starsFont(14,true));label->setContentsMargins(24,12,24,0);where->addWidget(label);};
    s.chartWrap=new QWidget();auto* graph=new QVBoxLayout(s.chartWrap);graph->setContentsMargins(0,0,0,0);title(graph,"lng_bot_earn_chart_revenue");s.chart=new StarsRevenueChart(s.chartWrap);graph->addWidget(s.chart);auto* legend=new QWidget();s.legends=new QVBoxLayout(legend);s.legends->setContentsMargins(24,0,24,0);graph->addWidget(legend);body->addWidget(s.chartWrap);
    title(body,"lng_bot_earn_overview_title");auto value=[&](const char* name,const char* caption,QLabel** usd){auto* row=new QWidget();auto* lines=new QVBoxLayout(row);lines->setContentsMargins(24,0,24,0);lines->setSpacing(3);auto* top=new QWidget();auto* counts=new QHBoxLayout(top);counts->setContentsMargins(0,0,0,0);counts->setSpacing(6);auto* star=new QLabel();star->setPixmap(QPixmap::fromImage(nativePromoCreditStar(20,devicePixelRatioF())));counts->addWidget(star);auto* amount=new StarsExactAmountLabel();amount->setObjectName(name);amount->setTextFormat(Qt::PlainText);amount->setFont(starsFont(20,true));amount->setWordWrap(true);auto amountPolicy=amount->sizePolicy();amountPolicy.setHorizontalPolicy(QSizePolicy::Ignored);amount->setSizePolicy(amountPolicy);amount->setMinimumWidth(0);counts->addWidget(amount,1);*usd=new QLabel();(*usd)->setTextFormat(Qt::PlainText);(*usd)->setFont(starsFont(12));(*usd)->setWordWrap(true);auto usdPolicy=(*usd)->sizePolicy();usdPolicy.setHorizontalPolicy(QSizePolicy::Ignored);(*usd)->setSizePolicy(usdPolicy);(*usd)->setMinimumWidth(0);counts->addWidget(*usd,1);lines->addWidget(top);auto* label=new QLabel(starsText(caption));label->setFont(starsFont(12));lines->addWidget(label);body->addWidget(row);return amount;};
    s.available=value("starsRevenueAvailable","lng_bot_earn_available",&s.availableUsd);s.current=value("starsRevenueCurrent","lng_bot_earn_reward",&s.currentUsd);s.total=value("starsRevenueTotal","lng_bot_earn_total",&s.totalUsd);auto* about=new QLabel(starsText("lng_bot_earn_balance_about"));about->setWordWrap(true);about->setContentsMargins(24,8,24,8);body->addWidget(about);body->addWidget(createNativePromoDivider(this));title(body,"lng_bot_earn_balance_title");s.balance=value("starsRevenueBalance","lng_bot_earn_available",&s.balanceUsd);
    s.withdrawal=new QWidget();auto* actions=new QVBoxLayout(s.withdrawal);actions->setContentsMargins(24,0,24,0);actions->setSpacing(12);s.input=new QLineEdit();s.input->setObjectName("starsRevenueAmount");s.input->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{0,19}"),s.input));actions->addWidget(s.input);auto* buttons=new QHBoxLayout();s.collect=new StarsRevenueActionButton({});s.collect->setObjectName("starsRevenueWithdraw");s.ads=new StarsRevenueActionButton(starsText("lng_bot_earn_balance_button_buy_ads"));s.ads->setObjectName("starsRevenueBuyAds");s.ads->setContextMenuPolicy(Qt::CustomContextMenu);buttons->addWidget(s.collect);buttons->addWidget(s.ads);actions->addLayout(buttons);s.error=new QLabel();s.error->setObjectName("starsRevenueError");s.error->setWordWrap(true);s.error->setTextFormat(Qt::PlainText);actions->addWidget(s.error);s.minimum=new QPushButton();s.minimum->setObjectName("starsRevenueUseMinimum");s.minimum->hide();actions->addWidget(s.minimum);body->addWidget(s.withdrawal);s.learn=new QPushButton(starsText("lng_channel_earn_about_link").replace("{emoji}","").trimmed());s.learn->setObjectName("starsRevenueLearn");body->addWidget(s.learn);
    connect(s.input,&QLineEdit::textChanged,this,[this]{impl_->updateInput();});connect(s.minimum,&QPushButton::clicked,this,[this]{impl_->input->setText(QString::number(impl_->data.minimum));});connect(s.collect,&QPushButton::clicked,this,[this]{auto& s=*impl_;bool ok=false;const auto value=s.input->text().toLongLong(&ok);if(!s.collect->isEnabled()||!ok)return;if(value<s.data.minimum){s.error->setText(starsText("lng_bot_earn_credits_out_minimal").replace("{link}",s.minimum->text()));s.minimum->show();return;}s.minimum->hide();s.error->clear();if(withdrawRequested)withdrawRequested(value);});connect(s.ads,&QPushButton::clicked,this,[this]{if(buyAdsRequested)buyAdsRequested();});connect(s.ads,&QWidget::customContextMenuRequested,this,[this](QPoint){if(copyAdsRequested)copyAdsRequested();});connect(s.learn,&QPushButton::clicked,this,[this]{if(learnRequested)learnRequested();});auto* clock=new QTimer(this);clock->setInterval(1000);connect(clock,&QTimer::timeout,this,[this]{if(isVisible()&&impl_->initialized)impl_->updateInput();});clock->start();setState(false,"Revenue information is unavailable.");
}
NativeStarsStatisticsView::~NativeStarsStatisticsView()=default;
void NativeStarsStatisticsView::setPresentation(NativeStarsRevenuePresentation value){
    auto& s=*impl_;s.data=std::move(value);s.received.restart();setProperty("starsRevenueKnown",true);s.content->show();s.state->hide();s.retry->hide();s.available->setText(s.data.available);s.current->setText(s.data.current);s.total->setText(s.data.total);s.availableUsd->setText(s.data.availableUsd);s.currentUsd->setText(s.data.currentUsd);s.totalUsd->setText(s.data.totalUsd);s.balance->setText(s.data.available);s.balanceUsd->setText(s.data.availableUsd);s.chartWrap->setVisible(!s.data.dates.isEmpty());s.chart->setData(s.data.dates,s.data.series);
    while(auto* item=s.legends->takeAt(0)){delete item->widget();delete item;}for(int i=0;i<s.data.series.size();++i){const auto& line=s.data.series[i];auto* button=new QCheckBox(line.name);button->setObjectName("starsRevenueSeries_"+line.id);button->setChecked(s.chart->seriesVisible(i));button->setMinimumWidth(0);button->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);s.legends->addWidget(button);connect(button,&QCheckBox::toggled,this,[this,i](bool value){impl_->chart->setSeriesVisible(i,value);});}
    s.withdrawal->setVisible(s.data.withdrawalEnabled||!s.data.buyAdsUrl.isEmpty());s.ads->setVisible(!s.data.buyAdsUrl.isEmpty());s.learn->setVisible(!s.data.learnUrl.isEmpty());s.input->setPlaceholderText(starsText("lng_bot_earn_out_ph_max").replace("{amount}",nativeStarsExactAmount(s.limit(),0)));bool ok=false;const auto previous=s.input->text().toLongLong(&ok);if(!s.initialized || (ok&&previous>s.limit())){s.input->setText(QString::number(s.limit()));s.initialized=true;}s.updateInput();
}
void NativeStarsStatisticsView::setState(bool loading,QString error){auto& s=*impl_;setProperty("starsRevenueKnown",false);s.content->hide();s.state->setText(loading?starsText("lng_contacts_loading"):(error.isEmpty()?QString("Revenue information is unavailable."):error));s.state->show();s.retry->setVisible(!loading);}
void NativeStarsStatisticsView::setError(QString error){impl_->error->setText(std::move(error));}

struct NativeStarsAffiliateView::Impl {
    struct Section {QWidget* wrap=nullptr;QWidget* list=nullptr;QVBoxLayout* rows=nullptr;QLabel* title=nullptr;QLabel* state=nullptr;QPushButton* retry=nullptr;};
    Section my,suggested;QPushButton* sort=nullptr;
};
NativeStarsAffiliateView::NativeStarsAffiliateView(QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>()){
    setObjectName("starsAffiliateView");setMinimumWidth(0);setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);auto* root=new QVBoxLayout(this);root->setContentsMargins(0,0,0,0);root->setSpacing(0);
    const auto ink=native_theme_color("menuIconFg",QColor("#888888"));
    const char* titles[]={"lng_star_ref_reliable_title","lng_star_ref_transparent_title","lng_star_ref_simple_title"};const char* abouts[]={"lng_star_ref_reliable_about","lng_star_ref_transparent_about","lng_star_ref_simple_about"};const char* icons[]={"menuIconAntispam","menuIconTransparent","menuIconLike"};
    for(int i=0;i<3;++i){auto* row=new QWidget();auto* layout=new QHBoxLayout(row);layout->setContentsMargins(24,12,24,12);layout->setSpacing(18);auto* icon=new QLabel();icon->setFixedSize(28,28);icon->setPixmap(nativePromoSourceIcon(icons[i],ink).pixmap(24,24));icon->setObjectName(QString("starsAffiliateInfoIcon%1").arg(i));layout->addWidget(icon,0,Qt::AlignTop);auto* text=new QWidget();auto* labels=new QVBoxLayout(text);labels->setContentsMargins(0,0,0,0);labels->setSpacing(4);auto* title=new QLabel(starsText(titles[i]));title->setFont(starsFont(14,true));title->setWordWrap(true);labels->addWidget(title);auto* about=new QLabel(starsText(abouts[i]));about->setTextFormat(Qt::PlainText);about->setWordWrap(true);about->setFont(starsFont(13));labels->addWidget(about);layout->addWidget(text,1);root->addWidget(row);}
    root->addWidget(createNativePromoDivider(this));
    auto build=[&](bool joined,Impl::Section& section){section.wrap=new QWidget();section.wrap->setObjectName(joined?"starsAffiliateMySection":"starsAffiliateSuggestedSection");auto* body=new QVBoxLayout(section.wrap);body->setContentsMargins(0,0,0,0);body->setSpacing(0);auto* header=new QWidget();auto* line=new QHBoxLayout(header);line->setContentsMargins(24,18,24,10);section.title=new QLabel(starsText(joined?"lng_star_ref_list_my":"lng_star_ref_list_subtitle"));section.title->setFont(starsFont(13,true));line->addWidget(section.title);line->addStretch();if(!joined){impl_->sort=new QPushButton();impl_->sort->setObjectName("starsAffiliateSort");impl_->sort->setFlat(true);impl_->sort->setCursor(Qt::PointingHandCursor);line->addWidget(impl_->sort);connect(impl_->sort,&QPushButton::clicked,this,[this]{if(sortRequested)sortRequested();});}body->addWidget(header);section.list=new QWidget();section.rows=new QVBoxLayout(section.list);section.rows->setContentsMargins(0,0,0,0);section.rows->setSpacing(0);body->addWidget(section.list);section.state=new QLabel();section.state->setObjectName(joined?"starsAffiliateMyState":"starsAffiliateSuggestedState");section.state->setTextFormat(Qt::PlainText);section.state->setWordWrap(true);section.state->setContentsMargins(24,12,24,12);body->addWidget(section.state);section.retry=new QPushButton(starsText("lng_retry"));section.retry->setObjectName(joined?"starsAffiliateMyRetry":"starsAffiliateSuggestedRetry");body->addWidget(section.retry);connect(section.retry,&QPushButton::clicked,this,[this,joined]{if(retryRequested)retryRequested(joined);});root->addWidget(section.wrap);};build(true,impl_->my);build(false,impl_->suggested);setSort(0);setPrograms(true,{},false,false,"Programs are unavailable.");setPrograms(false,{},false,false,"Programs are unavailable.");
}
NativeStarsAffiliateView::~NativeStarsAffiliateView()=default;
QWidget* NativeStarsAffiliateView::section(bool joined)const{return joined?impl_->my.wrap:impl_->suggested.wrap;}
void NativeStarsAffiliateView::setSort(int sort){const char* key=sort==1?"lng_star_ref_sort_revenue":sort==2?"lng_star_ref_sort_date":"lng_star_ref_sort_profitability";impl_->sort->setText(starsText("lng_star_ref_sort_text").replace("{sort}",starsText(key)));impl_->sort->setProperty("starsAffiliateSort",sort);}
void NativeStarsAffiliateView::setPrograms(bool joined,QVector<NativeStarsAffiliateProgramPresentation> programs,bool known,bool loading,QString error){
    auto& section=joined?impl_->my:impl_->suggested;while(auto* item=section.rows->takeAt(0)){delete item->widget();delete item;}
    for(const auto& entry:programs){auto* row=new NativeSettingsRow(entry.name,{},nativePromoSourceIcon("menuIconBot",native_theme_color("menuIconFg",QColor("#888888"))));row->setObjectName((joined?"starsAffiliateMy_":"starsAffiliateSuggested_")+entry.id);row->setProperty("starsAffiliateProgramId",entry.id);row->setProperty("nativeSettingsTextTop",10);row->setProperty("nativeSettingsTextLeft",70);row->setFixedHeight(72);row->setTrailingChevron(false);row->setContextMenuPolicy(Qt::CustomContextMenu);auto* details=new QLabel(entry.commission+"  "+entry.duration,row);details->setObjectName("starsAffiliateProgramTerms");details->setTextFormat(Qt::PlainText);details->setFont(starsFont(12));details->setAttribute(Qt::WA_TransparentForMouseEvents);auto* layout=new QVBoxLayout(row);layout->setContentsMargins(70,35,24,8);layout->addWidget(details);section.rows->addWidget(row);connect(row,&QAbstractButton::clicked,this,[this,id=entry.id,joined]{if(programRequested)programRequested(id,joined);});if(joined)connect(row,&QWidget::customContextMenuRequested,this,[this,id=entry.id,row](QPoint point){if(contextRequested)contextRequested(id,row->mapToGlobal(point));});}
    section.wrap->setVisible(!joined||!known||loading||!programs.isEmpty()||!error.isEmpty());section.state->setText(loading?starsText("lng_contacts_loading"):error);section.state->setVisible(!section.state->text().isEmpty());section.retry->setVisible(!loading&&!error.isEmpty());section.wrap->setProperty("starsAffiliateKnown",known);section.wrap->setProperty("starsAffiliateCount",int(programs.size()));
}

struct NativeStarsPage::Impl {
    QScrollArea* scroll=nullptr;QWidget* body=nullptr;QWidget* spacer=nullptr;NativePromoCover* cover=nullptr;
    QToolButton* back=nullptr;QToolButton* close=nullptr;QAbstractButton* topUp=nullptr;
    QLabel* amount=nullptr;StarsCompactBalance* compact=nullptr;
    NativeSettingsRow* stats=nullptr;NativeSettingsRow* earn=nullptr;
    std::optional<qint64> balance;
    QVBoxLayout* historyLayout=nullptr;QPointer<QWidget> historyContent;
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
    rows->addSpacing(4);auto* historyDivider=createNativePromoDivider(s.body);historyDivider->setObjectName("starsHistoryDivider");rows->addWidget(historyDivider);rows->addSpacing(skip);auto* history=new QWidget(s.body);s.historyLayout=new QVBoxLayout(history);s.historyLayout->setContentsMargins(0,0,0,0);s.historyLayout->setSpacing(0);rows->addWidget(history);rows->addStretch();s.scroll->setWidget(s.body);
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
void NativeStarsPage::setHistoryContent(QWidget* content){
    if(content==impl_->historyContent)return;
    if(impl_->historyContent){impl_->historyLayout->removeWidget(impl_->historyContent);delete impl_->historyContent.data();}
    impl_->historyContent=content;if(content){impl_->historyLayout->addWidget(content);content->show();}
}
void NativeStarsPage::resizeEvent(QResizeEvent* e){impl_->layout(this);QWidget::resizeEvent(e);}
} // namespace telegram_like::client::app_desktop
