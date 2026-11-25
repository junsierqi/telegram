#include "app_desktop/desktop_short_info.h"

#include <QApplication>
#include <QFontMetricsF>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace telegram_like::client::app_desktop {
namespace {
QFont sourceFont(int size,bool bold=false){QFont f("Open Sans");f.setPixelSize(size);f.setWeight(bold?QFont::DemiBold:QFont::Normal);return f;}
// Images::GenerateShadow's 16-bit interpolation, including its endpoint rounding.
QImage shadow(int height,int first,int last,qreal dpr){
    const int rows=qRound(height*dpr);QImage result(1,rows,QImage::Format_ARGB32_Premultiplied);
    const auto step=(unsigned(std::abs(last-first))<<16)/unsigned(std::max(1,rows-1));
    for(int y=0;y<rows;++y){const auto a=first+(last>=first?1:-1)*int((unsigned(y)*step)>>16);result.setPixel(0,y,qRgba(0,0,0,a));}
    result.setDevicePixelRatio(dpr);return result;
}
QString css(QColor c){return QString("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());}
}

NativeShortInfoContent::NativeShortInfoContent(NativeShortInfoData data,QWidget* parent,ValueFactory factory):QWidget(parent),valueFactory_(std::move(factory)){
    setObjectName("nativeShortInfoContent");setFixedWidth(304);setMouseTracking(true);
    layout_=new QVBoxLayout(this);layout_->setContentsMargins(0,304,0,0);layout_->setSpacing(0);
    fields_=new QWidget(this);fields_->setObjectName("shortInfoFields");layout_->addWidget(fields_);setData(std::move(data));
}
void NativeShortInfoContent::setData(NativeShortInfoData data){
    if(data==data_&&fields_->layout())return;
    const bool changedPhotos=data.photos!=data_.photos;
    data_=std::move(data);if(changedPhotos)index_=std::clamp(data_.index,0,std::max(0,photoCount()-1));
    setAccessibleName(data_.name);setAccessibleDescription(data_.status);rebuildFields();update();
}
QRect NativeShortInfoContent::nameRect()const{return QRect(25,304-37-19,254,19);}
QRect NativeShortInfoContent::statusRect()const{return QRect(25,304-14-18,254,18);}
void NativeShortInfoContent::setScrollTop(int top){top=std::max(0,top);if(scrollTop_!=top){scrollTop_=top;update();}}
void NativeShortInfoContent::rebuildFields(){
    if(auto* old=fields_->layout()){while(auto* item=old->takeAt(0)){delete item->widget();delete item;}delete old;}
    auto* rows=new QVBoxLayout(fields_);rows->setContentsMargins(24,0,24,0);rows->setSpacing(0);int height=0;
    for(const auto& field:data_.fields){
        if(field.value.isEmpty())continue;
        auto* row=new QWidget(fields_);row->setObjectName("shortInfoField");row->setProperty("fieldLabel",field.label);
        auto* column=new QVBoxLayout(row);column->setContentsMargins(0,16,0,0);column->setSpacing(2);
        QWidget* value=valueFactory_?valueFactory_(field,row):nullptr;int textHeight=19;
        if(value){value->setFixedWidth(256);textHeight=std::max(19,value->height());value->setFixedHeight(textHeight);}
        else{
            auto* label=new QLabel(field.value,row);value=label;label->setObjectName("shortInfoValue");label->setFont(sourceFont(13));label->setTextFormat(Qt::PlainText);label->setWordWrap(field.multiline);
            label->setTextInteractionFlags(Qt::TextSelectableByMouse|Qt::TextSelectableByKeyboard);label->setStyleSheet("background:transparent;color:"+css(data_.text)+";");
            if(!field.linkTarget.isEmpty()){
                label->setTextFormat(Qt::RichText);label->setText(QString("<a href='%1' style='color:%2;text-decoration:none'>%3</a>").arg(field.linkTarget.toHtmlEscaped(),data_.linkInk.name(),field.value.toHtmlEscaped()));
                label->setTextInteractionFlags(label->textInteractionFlags()|Qt::LinksAccessibleByMouse|Qt::LinksAccessibleByKeyboard);label->setOpenExternalLinks(false);
                QObject::connect(label,&QLabel::linkActivated,this,[this,target=field.linkTarget](const QString&){if((!contextValid||contextValid())&&linkActivated)linkActivated(target);});
            }
            const auto fm=QFontMetricsF(label->font());textHeight=field.multiline?std::max(19,int(std::ceil(fm.boundingRect(QRectF(0,0,256,100000),Qt::TextWordWrap,field.value).height()))):19;
            label->setFixedSize(256,textHeight);label->setContextMenuPolicy(Qt::CustomContextMenu);
            QObject::connect(label,&QWidget::customContextMenuRequested,this,[this,label,field](QPoint pos){
                if(contextValid&&!contextValid())return;
                auto* menu=new QMenu(this);QPointer<QMenu> popup(menu);if(configureMenu)configureMenu(menu);
                const auto selected=label->selectedText();const auto copy=[this](const QString& text){if((!contextValid||contextValid())&&copyRequested)copyRequested(text);};
                if(!selected.isEmpty())menu->addAction("Copy",this,[copy,selected]{copy(selected);});
                if(!field.copyLabel.isEmpty())menu->addAction(field.copyLabel,this,[copy,text=field.copyValue.isEmpty()?field.value:field.copyValue]{copy(text);});
                if(menu->isEmpty())menu->addAction("Copy",this,[copy,text=field.value]{copy(text);});
                menu->exec(label->mapToGlobal(pos));if(popup)popup->deleteLater();
            });
        }
        column->addWidget(value);auto* label=new QLabel(field.label,row);label->setObjectName("shortInfoLabel");label->setFont(sourceFont(13));label->setFixedHeight(19);label->setStyleSheet("background:transparent;color:"+css(data_.muted)+";");column->addWidget(label);
        row->setFixedHeight(16+textHeight+2+19);height+=row->height();rows->addWidget(row);
    }
    fields_->setFixedHeight(height);setFixedHeight(304+height);layout_->activate();updateGeometry();
}
void NativeShortInfoContent::paintEvent(QPaintEvent*){
    QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.fillRect(rect(),data_.background);
    p.save();QPainterPath clip;clip.setFillRule(Qt::WindingFill);clip.addRoundedRect(QRectF(0,scrollTop_,304,304),8,8);clip.addRect(QRectF(0,scrollTop_+8,304,304));p.setClipPath(clip);p.setClipRect(QRect(0,0,304,304),Qt::IntersectClip);p.fillRect(QRect(0,0,304,304),Qt::black);
    if(photoCount()>0&&!data_.photos[index_].isNull()){
        const auto& image=data_.photos[index_];const auto side=std::min(image.width(),image.height());p.setRenderHint(QPainter::SmoothPixmapTransform);p.drawImage(QRectF(0,0,304,304),image,QRectF((image.width()-side)/2.,(image.height()-side)/2.,side,side));
    }
    const auto opacity=std::clamp(1.-scrollTop_/224.,0.,1.);p.setOpacity(opacity);p.drawImage(QRect(0,224,304,80),shadow(80,0,80,devicePixelRatioF()));
    p.setPen(data_.text);p.setFont(sourceFont(15,true));if(paintName)paintName(p,nameRect(),data_.name,data_.text);else p.drawText(nameRect(),Qt::AlignLeft|Qt::AlignVCenter,QFontMetricsF(p.font()).elidedText(data_.name,Qt::ElideRight,254));p.setPen(data_.statusInk);p.setFont(sourceFont(13));p.drawText(statusRect(),Qt::AlignLeft|Qt::AlignVCenter,QFontMetricsF(p.font()).elidedText(data_.status,Qt::ElideRight,254));
    p.setOpacity(1.);p.drawImage(QRect(0,scrollTop_,304,18),shadow(18,80,0,devicePixelRatioF()));
    if(photoCount()>1&&(288-(photoCount()-1)*4)/photoCount()>=2&&scrollTop_<267){
        const auto one=(288.-(photoCount()-1)*4)/photoCount(),fade=1.-scrollTop_/267.;p.setPen(Qt::NoPen);p.setBrush(data_.text);
        for(int i=0;i<photoCount();++i){p.setOpacity(fade*(i==index_?1.:.5));const auto left=qRound(8+i*(one+4)),right=qRound(8+i*(one+4)+one);p.drawRoundedRect(QRect(left,scrollTop_+8,right-left,2),1,1);}
    }
    p.restore();
}
void NativeShortInfoContent::movePhoto(int delta){if((contextValid&&!contextValid())||photoCount()<2)return;index_=(index_+delta+photoCount())%photoCount();setAccessibleDescription(data_.status+QString(" · Photo %1/%2").arg(index_+1).arg(photoCount()));update();}
void NativeShortInfoContent::mousePressEvent(QMouseEvent* e){if(e->button()==Qt::LeftButton&&e->position().y()<304){movePhoto(e->position().x()<304/3?-1:1);e->accept();return;}QWidget::mousePressEvent(e);}
void NativeShortInfoContent::mouseDoubleClickEvent(QMouseEvent* e){mousePressEvent(e);}
void NativeShortInfoContent::mouseMoveEvent(QMouseEvent* e){setCursor(photoCount()>1&&e->position().y()<304?Qt::PointingHandCursor:Qt::ArrowCursor);QWidget::mouseMoveEvent(e);}
void NativeShortInfoContent::leaveEvent(QEvent* e){unsetCursor();QWidget::leaveEvent(e);}

} // namespace telegram_like::client::app_desktop
