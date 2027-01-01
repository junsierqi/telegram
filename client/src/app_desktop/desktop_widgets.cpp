#include "app_desktop/desktop_widgets.h"
#include "app_desktop/desktop_premium.h"
#include "app_desktop/desktop_animation_policy.h"
#include "app_desktop/native_panel_animation.h"
#include "app_desktop/design_tokens.h"
#include "app_desktop/desktop_assets.h"
#include "files/prepared_file_content.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QInputMethod>
#include <QAccessibleWidget>
#include <QAccessible>
#include <QAction>
#include <QDataStream>
#include <QMimeData>
#include <QShortcut>
#include <QScopeGuard>
#include <QSet>
#include <QStack>
#include <map>
#include <QTextFragment>
#include <QTextBlockFormat>
#include <QTextFrame>
#include <QTextDocumentFragment>
#include <QTextObjectInterface>
#include <QTextBoundaryFinder>
#include <QCache>
#include <QDialog>
#include <QGraphicsDropShadowEffect>
#include <QGraphicsOpacityEffect>
#include <QDebug>
#include <QEventLoop>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLayout>
#include <QLineF>
#include <QHideEvent>
#include <vector>
#include <utility>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRegion>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QStyle>
#include <QStyleOption>
#include <QTextBlock>
#include <QTextEdit>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextImageFormat>
#include <QSvgRenderer>
#include <QSignalBlocker>
#include <QTextLayout>
#include <QTimer>
#include <QThread>
#include <QThreadPool>
#include <QToolButton>
#include <QToolTip>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QLocale>
#include <QWindow>
#include <QFontDatabase>
#include <QFontInfo>
#include <QConicalGradient>
#include <QRadialGradient>
#include <array>
#include <QMenu>
#include <QListWidget>
#include <QStyledItemDelegate>
#include <QRegularExpression>
#include <QElapsedTimer>
#include <QFocusEvent>
#include <limits>
#include <QTabBar>
#include <QScrollArea>
#include <QGridLayout>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QLineEdit>
#include <QLabel>
#include <QScreen>
#include <QGuiApplication>
#include <QIODevice>
#include <QMutex>
#include <QMutexLocker>
#include <QElapsedTimer>
#include <QSettings>
#include <QContextMenuEvent>
#include <QVariantAnimation>
#include <QPropertyAnimation>
#include <QShowEvent>
#include <functional>
#include <QFontMetricsF>
#include <QGraphicsEffect>
#include <QGraphicsView>
#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QGraphicsSceneContextMenuEvent>
#include <QBuffer>
#include <QtEndian>
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
#include <QtMultimedia/QAudioSource>
#include <QtMultimedia/QAudioDevice>
#include <QtMultimedia/QAudioFormat>
#include <QtMultimedia/QMediaDevices>
#include <QtMultimedia/QMediaPlayer>
#include <QtMultimedia/QMediaMetaData>
#include <QtMultimedia/QMediaMetaData>
#include <QtMultimedia/QVideoSink>
#include <QtMultimedia/QVideoFrame>
#include <QtMultimedia/QVideoFrameFormat>
#include <QtMultimedia/QAudioOutput>
#include <QtMultimedia/QCameraDevice>
#include <QtMultimedia/QCamera>
#include <QtMultimedia/QMediaCaptureSession>
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
#include <QtMultimedia/QAudioInput>
#include <QtMultimedia/QMediaFormat>
#include <QtMultimedia/QMediaRecorder>
#include <QtMultimedia/QVideoFrameInput>
#include <QTemporaryDir>
#endif
#endif
#include <atomic>
#include <cstring>
#include <algorithm>
#include <cmath>

namespace telegram_like::client::app_desktop {

QColor native_theme_color(const QString& key,QColor fallback) {
    static const auto themes=[] { QFile file(":/native/themes/theme-map.json"); if(!file.open(QIODevice::ReadOnly)) return QJsonArray(); return QJsonDocument::fromJson(file.readAll()).object().value("themes").toArray(); }();
    const auto variant=design::active_theme_variant(); const int index=int(variant);
    const auto value=index>=0 && index<themes.size() ? themes.at(index).toObject().value("resolved_colors").toObject().value(key).toString() : QString();
    QColor color(value.size()==9 && value.startsWith('#') ? value.left(7) : value);
    if(color.isValid() && value.size()==9 && value.startsWith('#')) color.setAlpha(value.mid(7,2).toInt(nullptr,16));
    return design::colorize_theme_color(color.isValid() ? color : fallback,variant);
}

namespace {
class NativeCodeAccessible final : public QAccessibleWidget {
public:
    explicit NativeCodeAccessible(NativeCodeInput* widget):QAccessibleWidget(widget,QAccessible::EditableText) {}
    QString text(QAccessible::Text kind) const override {if(kind==QAccessible::Value) return static_cast<NativeCodeInput*>(widget())->code();return QAccessibleWidget::text(kind);}
    QAccessible::State state() const override {auto result=QAccessibleWidget::state();result.editable=true;result.focusable=true;return result;}
};

class NativeCodeDigit final : public QAbstractButton {
public:
    explicit NativeCodeDigit(QWidget* parent):QAbstractButton(parent),valueMotion_(this),shakeMotion_(this) {
        setObjectName("introCodeDigit");setFixedSize(40,50);setFocusPolicy(Qt::NoFocus);setCursor(Qt::ArrowCursor);
        valueMotion_.setObjectName("introCodeDigitAnimation");valueMotion_.setDuration(120);valueMotion_.setEasingCurve(QEasingCurve::Linear);
        shakeMotion_.setObjectName("introCodeShakeAnimation");shakeMotion_.setDuration(300);shakeMotion_.setEasingCurve(QEasingCurve::Linear);
        connect(&valueMotion_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) {progress_=value.toReal();if(data_<0 && qFuzzyIsNull(progress_)) view_=-1;update();});
        connect(&shakeMotion_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) {const qreal full=value.toReal()*6.;const int segment=std::clamp(int(std::floor(full)),0,5);const qreal part=full-segment;const qreal from=segment==0?0.:(segment==1||segment==3||segment==5)?1.:-1.;const qreal to=(segment==0||segment==2||segment==4)?1.:(segment==1||segment==3)?-1.:0.;move(base_+QPoint(qRound((from*(1.-part)+to*part)*4.),0));});
        connect(&shakeMotion_,&QVariantAnimation::finished,this,[this] {move(base_);});
        connect(&valueMotion_,&QVariantAnimation::finished,this,[this] {progress_=data_<0?0.:1.;view_=data_;update();});
    }
    int digit() const {return data_;}
    void setDigit(int digit) {
        if(data_==digit && valueMotion_.state()==QAbstractAnimation::Running) return;data_=digit;
        if(view_==digit) return;valueMotion_.stop();
        if(digit>=0) view_=digit;
        valueMotion_.setStartValue(digit<0?1.:0.);valueMotion_.setEndValue(digit<0?0.:1.);
        if(isVisible()) valueMotion_.start();else {progress_=digit<0?0.:1.;if(digit<0) view_=-1;update();}
    }
    void setBorder(const QString& role) {border_=role;update();}
    void setBasePosition(QPoint point) {shakeMotion_.stop();base_=point;move(base_);}
    void shake() {if(shakeMotion_.state()==QAbstractAnimation::Running) return;shakeMotion_.setStartValue(0.);shakeMotion_.setEndValue(1.);shakeMotion_.start();}
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);QPainterPath clip;clip.addRoundedRect(QRectF(rect()),8,8);p.setClipPath(clip);p.fillRect(rect(),native_theme_color("windowBgOver",QColor("#f1f1f1")));p.setRenderHint(QPainter::Antialiasing);p.strokePath(clip,QPen(native_theme_color(border_,QColor("#dfdfdf")),4));
        if(view_<0) return;
        if(data_<0) {p.setOpacity(progress_*progress_);const auto center=rect().center();p.translate(center);p.scale(progress_,progress_);p.translate(-center);}else {p.setOpacity(progress_);p.translate(0,height()*.2*(1.-progress_));}
        QFont font("Open Sans");font.setPixelSize(20);p.setFont(font);p.setPen(native_theme_color("windowFg",Qt::black));p.drawText(rect(),Qt::AlignCenter,QString::number(view_));
    }
    void mouseReleaseEvent(QMouseEvent* event) override {QGuiApplication::inputMethod()->show();QAbstractButton::mouseReleaseEvent(event);}
    void hideEvent(QHideEvent* event) override {valueMotion_.stop();shakeMotion_.stop();progress_=data_<0?0.:1.;view_=data_;move(base_);QAbstractButton::hideEvent(event);}
private:
    NativeVariantAnimation valueMotion_,shakeMotion_;int data_=-1,view_=-1;qreal progress_=1.;QPoint base_;QString border_="windowBgRipple";
};
}

struct NativeCodeInput::Impl {
    NativeCodeInput* q=nullptr;QVector<NativeCodeDigit*> digits;int current=0;QPointer<QMenu> menu;
    void refresh(int active) {for(int i=0;i<digits.size();++i) digits[i]->setBorder(i==active?"windowActiveTextFg":"windowBgRipple");}
    int firstEmpty() const {for(int i=0;i<digits.size();++i) if(digits[i]->digit()<0) return i;return -1;}
    void announce() {QAccessibleValueChangeEvent event(q,q->code());QAccessible::updateAccessibility(&event);}
    void process(int digit) {
        if(!q->isEnabled() || digits.isEmpty()) return;
        digits[current]->setDigit(digit);current=(current+1)%int(digits.size());bool submit=false;
        if(current==0) {const int empty=firstEmpty();if(empty<0) {current=int(digits.size())-1;submit=true;}else current=empty;}
        refresh(current);announce();if(submit) emit q->codeCollected(q->code());
    }
    void paste(const QString& text) {
        if(text.isEmpty() || !q->isEnabled()) return;q->setCode(text);current=firstEmpty();if(current<0) current=int(digits.size())-1;refresh(current);announce();if(firstEmpty()<0) q->requestCode();
    }
};

NativeCodeInput::NativeCodeInput(QWidget* parent):QWidget(parent),code_(std::make_unique<Impl>()) {
    code_->q=this;
    static const bool registered=[] {QAccessible::installFactory([](const QString&,QObject* object)->QAccessibleInterface* {if(auto* input=qobject_cast<NativeCodeInput*>(object)) return new NativeCodeAccessible(input);return nullptr;});return true;}();Q_UNUSED(registered);
    setFocusPolicy(Qt::StrongFocus);setAttribute(Qt::WA_InputMethodEnabled);setInputMethodHints(Qt::ImhDigitsOnly|Qt::ImhNoPredictiveText|Qt::ImhSensitiveData);setAccessibleName("Code");setDigitsCountMax(5);
}
NativeCodeInput::~NativeCodeInput()=default;
void NativeCodeInput::setDigitsCountMax(int count) {
    count=std::clamp(count,1,32);qDeleteAll(code_->digits);code_->digits.clear();code_->current=0;setFixedSize(20+40*count+10*(count-1),50);
    for(int i=0;i<count;++i) {auto* digit=new NativeCodeDigit(this);digit->setBasePosition(QPoint(10+50*i,0));digit->setAccessibleName(QString("Code digit %1").arg(i+1));connect(digit,&QAbstractButton::clicked,this,[this,i] {code_->current=i;setFocus(Qt::MouseFocusReason);code_->refresh(i);});code_->digits.push_back(digit);digit->show();}
    code_->refresh(hasFocus()?0:-1);code_->announce();
}
int NativeCodeInput::digitsCountMax() const {return int(code_->digits.size());}
QString NativeCodeInput::code() const {QString text;for(auto* digit:code_->digits) if(digit->digit()>=0) text+=QString::number(digit->digit());return text;}
void NativeCodeInput::setCode(QString text) {text.remove(QRegularExpression("[^\\d]"));text=text.left(digitsCountMax());for(int i=0;i<text.size();++i) code_->digits[i]->setDigit(text[i].digitValue());code_->announce();}
void NativeCodeInput::requestCode() {if(!isEnabled()) return;const auto text=code();if(text.size()==digitsCountMax()) emit codeCollected(text);else if(const int empty=code_->firstEmpty();empty>=0) code_->digits[empty]->shake();}
void NativeCodeInput::clear() {for(auto* digit:code_->digits) digit->setDigit(-1);code_->current=0;code_->refresh(0);code_->announce();}
void NativeCodeInput::showError() {clear();for(auto* digit:code_->digits) {digit->shake();digit->setBorder("activeLineFgError");}}
void NativeCodeInput::refreshNativePalette() {update();for(auto* digit:code_->digits) digit->update();}
void NativeCodeInput::focusInEvent(QFocusEvent* event) {QWidget::focusInEvent(event);code_->refresh(code_->current);}
void NativeCodeInput::focusOutEvent(QFocusEvent* event) {QWidget::focusOutEvent(event);code_->refresh(-1);}
void NativeCodeInput::paintEvent(QPaintEvent*) {QPainter p(this);p.fillRect(rect(),native_theme_color("windowBg",Qt::white));}
void NativeCodeInput::keyPressEvent(QKeyEvent* event) {
    if(!isEnabled()) {event->ignore();return;}const int key=event->key(),count=digitsCountMax();
    if(key==Qt::Key_Down||key==Qt::Key_Right||key==Qt::Key_Space) {code_->current=(code_->current+1)%count;code_->refresh(code_->current);}
    else if(key==Qt::Key_Up||key==Qt::Key_Left) {code_->current=(code_->current+count-1)%count;code_->refresh(code_->current);}
    else if(key>=Qt::Key_0&&key<=Qt::Key_9) {code_->process(key-Qt::Key_0);return;}
    else if(key==Qt::Key_Delete) code_->digits[code_->current]->setDigit(-1);
    else if(key==Qt::Key_Backspace) {const bool empty=code_->digits[code_->current]->digit()<0;code_->digits[code_->current]->setDigit(-1);code_->current=std::max(0,code_->current-1);if(empty) code_->digits[code_->current]->setDigit(-1);code_->refresh(code_->current);}
    else if(key==Qt::Key_Enter||key==Qt::Key_Return) {requestCode();return;}
    else if(event->matches(QKeySequence::Paste)) {code_->paste(QApplication::clipboard()->text());return;}
    else if(key>=Qt::Key_A&&key<=Qt::Key_Z) code_->digits[code_->current]->shake();
    else if(key==Qt::Key_Home||key==Qt::Key_PageUp) {code_->current=0;code_->refresh(0);}
    else if(key==Qt::Key_End||key==Qt::Key_PageDown) {code_->current=count-1;code_->refresh(count-1);}
    else {QWidget::keyPressEvent(event);return;}
    code_->announce();event->accept();
}
void NativeCodeInput::keyReleaseEvent(QKeyEvent* event) {QGuiApplication::inputMethod()->show();event->accept();}
void NativeCodeInput::inputMethodEvent(QInputMethodEvent* event) {const auto text=event->commitString();for(const auto ch:text) if(ch.isDigit()) {const QPointer<NativeCodeInput> guard(this);code_->process(ch.digitValue());if(!guard) return;}event->accept();}
void NativeCodeInput::contextMenuEvent(QContextMenuEvent* event) {if(!isEnabled() || code_->menu) return;auto* menu=new QMenu(this);code_->menu=menu;menu->setObjectName("introCodeMenu");menu->setAttribute(Qt::WA_DeleteOnClose);auto* paste=menu->addAction("Paste");paste->setEnabled(!QApplication::clipboard()->text().isEmpty());connect(paste,&QAction::triggered,this,[this] {code_->paste(QApplication::clipboard()->text());});const QPointer<QMenu> guard(menu);emit menuCreated(menu);if(guard) guard->popup(event->globalPos());event->accept();}
void NativeCodeInput::hideEvent(QHideEvent* event) {if(code_->menu) code_->menu->close();QWidget::hideEvent(event);}


namespace {
class WalletMenuButton final : public QPushButton {
public:
    explicit WalletMenuButton(QWidget* parent):QPushButton(parent) { setProperty("walletKeyboardFocus",false); }
protected:
    void focusInEvent(QFocusEvent* e) override {
        setProperty("walletKeyboardFocus",e->reason()==Qt::TabFocusReason || e->reason()==Qt::BacktabFocusReason || e->reason()==Qt::ShortcutFocusReason);
        style()->unpolish(this); style()->polish(this); QPushButton::focusInEvent(e);
    }
    void focusOutEvent(QFocusEvent* e) override {
        setProperty("walletKeyboardFocus",false); style()->unpolish(this); style()->polish(this); QPushButton::focusOutEvent(e);
    }
};

QFont wallet_monospace_font(int pixels) {
    // style_core_font.cpp: manual candidates on Windows; prefer a genuinely
    // fixed-pitch system family elsewhere. Avoid the Windows Fixedsys bitmap.
    static const QString family=[] {
        const auto system=QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
        QString manual;
        for(const auto& candidate:QStringList{"Cascadia Mono","Consolas","Liberation Mono","Menlo","Courier"}) {
            if(QFontInfo(QFont(candidate)).family().trimmed().startsWith(candidate,Qt::CaseInsensitive)) { manual=candidate; break; }
        }
#ifdef Q_OS_WIN
        return manual.isEmpty() ? system : manual;
#else
        const QFontMetrics metrics{QFont(system)};
        return manual.isEmpty() || metrics.horizontalAdvance('i')==metrics.horizontalAdvance('W') ? system : manual;
#endif
    }();
    QFont result(family); result.setPixelSize(pixels); result.setWeight(QFont::DemiBold); return result;
}

QPixmap wallet_symbol(const QString& name,int side,QColor ink,qreal ratio) {
    QSvgRenderer svg(":/wallet/"+name+".svg");
    QImage image(QSize(qCeil(side*ratio),qCeil(side*ratio)),QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image); svg.render(&p);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn); p.fillRect(image.rect(),ink); p.end();
    image.setDevicePixelRatio(ratio); return QPixmap::fromImage(image);
}

// Brand background adapted from Telegram Desktop wallet/wallet_card_gradient.cpp,
// bf4f714036f21c750d535dab199c811b3f9bfdd4, GPL-3.0-or-later.
// Preserve the upstream sweep, softness curve, field step and sampling margin.
QImage wallet_brand_background(QSize logical,int ratio) {
    const auto size=logical*ratio+QSize(2,2); const int step=4*ratio;
    const QPoint anchor(size.width()/2,size.height()/2);
    const auto cellsTill=[step](int distance) { return (distance+step-1)/step+1; };
    const QPoint before(cellsTill(anchor.x()),cellsTill(anchor.y()));
    const QSize cells(before.x()+cellsTill(size.width()-anchor.x()),before.y()+cellsTill(size.height()-anchor.y()));
    QImage field(cells,QImage::Format_ARGB32_Premultiplied);
    QPainter p(&field); p.setRenderHint(QPainter::Antialiasing);
    const std::array<QRgb,24> sweep={0x0773fe,0x046bfe,0x0368fe,0x046cff,0x0872ff,0x0b7aff,
        0x1084ff,0x1594ff,0x1ea3fe,0x1da4fe,0x169cfe,0x0e94ff,0x098cff,0x0483ff,0x027eff,0x057efe,
        0x0980ff,0x0c82ff,0x1083fe,0x178efe,0x1b9afe,0x1a96fe,0x1488ff,0x0d7dff};
    QConicalGradient gradient(QPointF(before),90.);
    for(int i=0;i<int(sweep.size());++i) gradient.setColorAt(i ? 1.-i*15./360. : 0.,QColor(sweep[i]));
    gradient.setColorAt(1.,QColor(sweep[0]));
    p.setCompositionMode(QPainter::CompositionMode_Source); p.fillRect(field.rect(),gradient);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    QRadialGradient soft(QPointF(before),55./4.);
    const std::array<QPointF,12> stops={QPointF(0,1),{.09,.87},{.18,.69},{.27,.46},{.36,.33},{.45,.24},
        {.55,.18},{.64,.15},{.73,.11},{.82,.05},{.91,.03},{1,0}};
    for(const auto& stop:stops) { QColor color(14,127,255); color.setAlphaF(stop.y()); soft.setColorAt(stop.x(),color); }
    p.fillRect(field.rect(),soft); p.end();
    QBrush brush(field); brush.setTransform(QTransform::fromTranslate(anchor.x()-before.x()*step,anchor.y()-before.y()*step).scale(step,step));
    QImage result(size,QImage::Format_ARGB32_Premultiplied);
    QPainter out(&result); out.setRenderHint(QPainter::SmoothPixmapTransform);
    out.setCompositionMode(QPainter::CompositionMode_Source); out.fillRect(result.rect(),brush);
    return result;
}

class WalletPreviewCard final : public QWidget {
public:
    WalletPreviewCard(QString name,QWidget* parent):QWidget(parent),name_(std::move(name)) {
        setObjectName("walletPreviewCard"); setFixedSize(312,190);
        setAccessibleName("Sample wallet card; no receiving address");
    }
    void setCurrency(QString code) { currency_=std::move(code); update(); }
protected:
    void paintEvent(QPaintEvent*) override {
        const int ratio=qCeil(devicePixelRatioF());
        if(background_.isNull() || ratio_!=ratio) { background_=wallet_brand_background(size(),ratio); ratio_=ratio; }
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        QBrush brush(background_); brush.setTransform(QTransform::fromTranslate(-1./ratio,-1./ratio).scale(1./ratio,1./ratio));
        p.setPen(Qt::NoPen); p.setBrush(brush); p.drawRoundedRect(rect(),16,16);
        auto major=font(); major.setPixelSize(22); major.setWeight(QFont::DemiBold);
        const int baseline=70+QFontMetrics(major).ascent();
        p.drawPixmap(20,70+(QFontMetrics(major).height()-20)/2,wallet_symbol("mark",20,Qt::white,devicePixelRatioF()));
        p.setFont(major); p.setPen(Qt::white); p.drawText(QPoint(46,baseline),"0");
        auto ticker=major; ticker.setPixelSize(16); p.setFont(ticker);
        p.drawText(QPoint(46+QFontMetrics(major).horizontalAdvance("0")+7,baseline),"GRAM");
        auto fiat=major; fiat.setPixelSize(14); p.setFont(fiat); p.setPen(QColor(255,255,255,153));
        const QMap<QString,QString> samples={{"USD","$0.00"},{"EUR",QString::fromUtf8("€0.00")},{"GBP",QString::fromUtf8("£0.00")},{"CNY",QString::fromUtf8("¥0.00")},{"JPY",QString::fromUtf8("¥0")},{"INR",QString::fromUtf8("₹0.00")}};
        p.drawText(QPoint(20,98+QFontMetrics(fiat).ascent()),samples.value(currency_,"0.00 "+currency_));
        const auto nameFont=wallet_monospace_font(13);
        p.setFont(nameFont); p.setPen(Qt::white);
        const auto addressFont=wallet_monospace_font(9);
        const QFontMetrics addressMetrics(addressFont);
        const int nameMax=width()-14-addressMetrics.height()-addressMetrics.ascent()-addressMetrics.descent()-8-20;
        p.drawText(QPoint(20,173),QFontMetrics(nameFont).elidedText(name_.toUpper(),Qt::ElideRight,nameMax));
        const QRect plate(224,72,46,36);
        const qreal radians=119.72*3.14159265358979323846/180.;
        const QPointF direction(std::sin(radians),-std::cos(radians));
        const auto half=direction*((std::abs(plate.width()*direction.x())+std::abs(plate.height()*direction.y()))/2.);
        QLinearGradient qr(QRectF(plate).center()-half,QRectF(plate).center()+half);
        qr.setColorAt(.0799,QColor(255,255,255,224)); qr.setColorAt(.922,QColor(187,189,192,224));
        p.setPen(Qt::NoPen); p.setBrush(qr); p.drawRoundedRect(plate,10,10);
        desktop_assets::native_icon("qr",24,QColor("#737373")).paint(&p,QRect(235,78,24,24));
    }
private:
    QString name_,currency_="USD"; QImage background_; int ratio_=0;
};

QPixmap wallet_mask(const QString& base,QColor ink,qreal ratio) {
    const int scale=std::clamp(qCeil(ratio),1,3);
    QImage image(base+(scale==1 ? QString() : QString("@%1x").arg(scale))+".png");
    if(image.isNull()) return {};
    image=desktop_assets::native_grayscale_mask(image,ink);
    image.setDevicePixelRatio(scale); return QPixmap::fromImage(image);
}

QIcon wallet_menu_icon(const QString& name,QColor ink) {
    QIcon icon;
    for(int scale=1;scale<=3;++scale) {
        const auto mask=wallet_mask(":/wallet/"+name,ink,scale);
        QPixmap canvas(24*scale,24*scale); canvas.fill(Qt::transparent); canvas.setDevicePixelRatio(scale);
        QPainter p(&canvas); p.drawPixmap(QPointF((24-mask.width()/mask.devicePixelRatioF())/2.,(24-mask.height()/mask.devicePixelRatioF())/2.),mask); p.end();
        icon.addPixmap(canvas);
    }
    return icon;
}

class WalletGramAnimation final : public QWidget {
public:
    explicit WalletGramAnimation(QWidget* parent):QWidget(parent) {
        setObjectName("walletHowAnimation"); setFixedSize(52,52);
        timer_.setInterval(16);
        QObject::connect(&timer_,&QTimer::timeout,this,[this] {
            frame_=std::min(120,int(elapsed_.elapsed()*60/1000)); setProperty("walletAnimationFrame",frame_); update();
            if(frame_==120) timer_.stop();
        });
    }
    void replay() { if(timer_.isActive()) return; frame_=0; elapsed_.restart(); timer_.start(); update(); }
protected:
    void showEvent(QShowEvent* e) override { QWidget::showEvent(e); replay(); }
    void hideEvent(QHideEvent* e) override { timer_.stop(); QWidget::hideEvent(e); }
    void mousePressEvent(QMouseEvent* e) override { if(e->button()==Qt::LeftButton) { replay(); e->accept(); } }
    void paintEvent(QPaintEvent*) override {
        const int scale=std::clamp(qCeil(devicePixelRatioF()),1,3);
        static QMap<int,QImage> atlases;
        if(!atlases.contains(scale)) atlases.insert(scale,QImage(QString(":/wallet/gram@%1x.png").arg(scale)));
        const int side=52*scale; QPainter p(this); p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(rect(),atlases[scale],QRect(frame_*side,0,side,side));
    }
private:
    QTimer timer_; QElapsedTimer elapsed_; int frame_=0;
};

void wallet_sheet_palette(QDialog* dialog) {
    dialog->setStyleSheet("QDialog {background:"+native_theme_color("boxBg",Qt::white).name()+";}");
    for(auto* label:dialog->findChildren<QLabel*>()) {
        const auto tone=label->property("walletTone").toString();
        if(!tone.isEmpty()) label->setStyleSheet("background:transparent;color:"+native_theme_color(tone,Qt::black).name()+";");
        const auto symbol=label->property("walletSymbol").toString();
        if(!symbol.isEmpty()) label->setPixmap(wallet_symbol(symbol,24,native_theme_color("windowBoldFg",Qt::black),dialog->devicePixelRatioF()));
        if(label->property("walletSearchIcon").toBool()) label->setPixmap(desktop_assets::native_icon("search",24,native_theme_color("menuIconFg",QColor("#707579"))).pixmap(24,24));
    }
    for(auto* button:dialog->findChildren<QPushButton*>()) {
        button->setCursor(Qt::PointingHandCursor);
        const bool filled=button->property("walletFilled").toBool();
        const auto bg=filled ? native_theme_color("activeButtonBg",QColor("#40a7e3")).name() : QString("transparent");
        const auto fg=native_theme_color(filled ? "activeButtonFg" : "windowActiveTextFg",filled ? Qt::white : QColor("#168acd")).name();
        button->setStyleSheet(QString("QPushButton {border:0;border-radius:4px;padding:0;background:%1;color:%2;font-size:14px;font-weight:600;}").arg(bg,fg));
        if(button->property("walletSheetClose").toBool() || button->property("walletSearchClear").toBool()) button->setIcon(desktop_assets::native_icon("compose_close",24,native_theme_color("boxTitleCloseFg",QColor("#707579"))));
    }
    for(auto* edit:dialog->findChildren<QLineEdit*>()) {
        auto palette=edit->palette(); palette.setColor(QPalette::Text,native_theme_color("windowFg",Qt::black));
        palette.setColor(QPalette::PlaceholderText,native_theme_color("placeholderFg",QColor("#999999"))); edit->setPalette(palette);
    }
    for(auto* list:dialog->findChildren<QListWidget*>()) {
        auto palette=list->palette(); const auto bg=native_theme_color("windowBg",Qt::white);
        palette.setColor(QPalette::Base,bg); palette.setColor(QPalette::Window,bg);
        list->setPalette(palette); list->viewport()->setPalette(palette); list->viewport()->update();
    }
}

QPushButton* wallet_sheet_close(QDialog* dialog) {
    auto* close=new QPushButton(dialog); close->setProperty("walletSheetClose",true);
    close->setAccessibleName("Close"); close->setGeometry(316,0,48,48); close->setIconSize(QSize(24,24));
    close->setAutoDefault(false); close->setFocusPolicy(Qt::NoFocus); close->setCursor(Qt::PointingHandCursor);
    QObject::connect(close,&QPushButton::clicked,dialog,&QDialog::reject); return close;
}

class WalletCurrencyDelegate final : public QStyledItemDelegate {
public:
    WalletCurrencyDelegate(std::function<bool(const QModelIndex&,bool)> selected,
        std::function<void(QPainter&,const QModelIndex&)> ripple,QObject* parent)
        :QStyledItemDelegate(parent),selected_(std::move(selected)),ripple_(std::move(ripple)) {}
    QSize sizeHint(const QStyleOptionViewItem&,const QModelIndex&) const override { return {364,36}; }
    void paint(QPainter* p,const QStyleOptionViewItem& option,const QModelIndex& index) const override {
        p->save(); p->setClipRect(option.rect);
        const bool selected=selected_(index,option.state&QStyle::State_Selected);
        p->fillRect(option.rect,native_theme_color(selected ? "windowBgOver" : "windowBg",Qt::white));
        ripple_(*p,index);
        auto font=option.font; font.setPixelSize(13); font.setWeight(QFont::DemiBold); p->setFont(font);
        const auto code=index.data(Qt::UserRole).toString(); const auto name=index.data(Qt::UserRole+1).toString();
        const int top=option.rect.y()+9; p->setPen(native_theme_color("windowBoldFg",Qt::black));
        p->drawText(QPoint(24,top+QFontMetrics(font).ascent()),code);
        const int left=24+QFontMetrics(font).horizontalAdvance(code)+8;
        font.setWeight(QFont::Normal); p->setFont(font); p->setPen(native_theme_color("windowSubTextFg",QColor("#707579")));
        const auto check=wallet_mask(":/native/icons/player/player_check",native_theme_color("windowActiveTextFg",QColor("#168acd")),option.widget ? option.widget->devicePixelRatioF() : 1.);
        const int checkWidth=qRound(check.width()/check.devicePixelRatioF());
        p->drawText(QPoint(left,top+QFontMetrics(font).ascent()),QFontMetrics(font).elidedText(name,Qt::ElideRight,std::max(0,option.rect.width()-left-24-checkWidth-8)));
        if(index.data(Qt::UserRole+2).toBool()) p->drawPixmap(option.rect.width()-24-checkWidth,option.rect.y()+qRound((36-check.height()/check.devicePixelRatioF())/2),check);
        p->restore();
    }
private:
    std::function<bool(const QModelIndex&,bool)> selected_;
    std::function<void(QPainter&,const QModelIndex&)> ripple_;
};

class WalletCurrencyList final : public QListWidget {
public:
    explicit WalletCurrencyList(QWidget* parent):QListWidget(parent),ripple_(viewport()) {
        setItemDelegate(new WalletCurrencyDelegate(
            [this](const QModelIndex& index,bool selected) { return pressedRow_>=0 ? index.row()==pressedRow_ : selected; },
            [this](QPainter& painter,const QModelIndex& index) { if(rippleIndex_==index) ripple_.paint(painter,native_theme_color("windowBgRipple",QColor(0,0,0,25))); },this)); setMouseTracking(true);
        setFrameShape(QFrame::NoFrame); setSpacing(0); setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setFocusPolicy(Qt::NoFocus);
        setViewportMargins(0,12,0,0); setStyleSheet("QListWidget {border:0;padding:0;background:transparent;}");
    }
    void clear() { ripple_.clear(); rippleIndex_=QPersistentModelIndex(); pressedRow_=-1; QListWidget::clear(); }
    bool navigate(QKeyEvent* e) {
        int skip=0;
        if(e->key()==Qt::Key_Down) skip=1; else if(e->key()==Qt::Key_Up) skip=-1;
        else if(e->key()==Qt::Key_PageDown) skip=viewport()->height()/36;
        else if(e->key()==Qt::Key_PageUp) skip=-viewport()->height()/36;
        else return false;
        mouseMode_=false;
        const int moved=currentRow()+skip;
        setCurrentRow(moved<=0 ? (count() ? 0 : -1) : moved>=count() ? -1 : moved);
        if(currentItem()) scrollToItem(currentItem(),QAbstractItemView::EnsureVisible);
        e->accept(); return true;
    }
protected:
    void mouseMoveEvent(QMouseEvent* e) override { mouseMode_=true; const auto index=indexAt(e->position().toPoint()); viewport()->setCursor(index.isValid() ? Qt::PointingHandCursor : Qt::ArrowCursor); if(index.isValid()) setCurrentRow(index.row()); QListWidget::mouseMoveEvent(e); }
    void mousePressEvent(QMouseEvent* e) override {
        const auto index=indexAt(e->position().toPoint());
        if(e->button()==Qt::LeftButton && index.isValid()) { mouseMode_=true; pressedRow_=index.row(); rippleIndex_=index; ripple_.start(e->position(),visualRect(index)); }
        QListWidget::mousePressEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent* e) override { pressedRow_=-1; ripple_.stop(); QListWidget::mouseReleaseEvent(e); }
    void leaveEvent(QEvent* e) override { if(mouseMode_) setCurrentRow(-1); viewport()->unsetCursor(); QListWidget::leaveEvent(e); }
    void keyPressEvent(QKeyEvent* e) override { if(!navigate(e)) QListWidget::keyPressEvent(e); }
private:
    NativeRippleAnimation ripple_;
    QPersistentModelIndex rippleIndex_;
    int pressedRow_=-1;
    bool mouseMode_=false;
};

class WalletCurrencySearch final : public QLineEdit {
public:
    WalletCurrencySearch(WalletCurrencyList* list,QWidget* parent):QLineEdit(parent),list_(list) {}
protected:
    void keyPressEvent(QKeyEvent* e) override { if(!list_->navigate(e)) QLineEdit::keyPressEvent(e); }
private:
    WalletCurrencyList* list_;
};

QString wallet_similar_lines(const QString& text,const QFont& font,int width) {
    const QFontMetrics metrics(font);
    if(metrics.horizontalAdvance(text)<=width) return text;
    int split=-1,score=std::numeric_limits<int>::max();
    for(int i=0;i<text.size();++i) if(text[i]==' ') {
        const int first=metrics.horizontalAdvance(text.left(i)),second=metrics.horizontalAdvance(text.mid(i+1));
        const int difference=std::abs(first-second);
        if(first<=width && second<=width && difference<score) { split=i; score=difference; }
    }
    if(split<0) return text;
    auto result=text; result[split]='\n'; return result;
}
}

NativeWalletPanel::NativeWalletPanel(QWidget* parent)
    : QDialog(parent,Qt::Window|Qt::FramelessWindowHint) {
    setObjectName("nativeWalletPanel");
    setWindowTitle("Wallet");
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowModality(Qt::NonModal);
    // walletPanelSize is the complete inner panel, including its 62px title.
    setFixedSize(392,620);
    body_=new QWidget(this); body_->setObjectName("walletBody"); body_->setGeometry(0,62,392,558);
    statement_=new QLabel(body_);
    statement_->setObjectName("walletStatement");
    statement_->setWordWrap(true);
    statement_->setAlignment(Qt::AlignLeft|Qt::AlignTop);
    statement_->setGeometry(24,24,344,90);
    auto textFont=font(); textFont.setPixelSize(13); statement_->setFont(textFont);
    close_=new QPushButton(this);
    close_->setObjectName("walletClose");
    close_->setAccessibleName("Close Wallet");
    close_->setGeometry(332,0,60,60);
    close_->setIconSize(QSize(24,24));
    close_->setCursor(Qt::PointingHandCursor);
    close_->setAutoDefault(false);
    close_->setFocusPolicy(Qt::NoFocus);
    QObject::connect(close_,&QPushButton::clicked,this,&QDialog::close);
    menu_=new WalletMenuButton(this); menu_->setObjectName("walletMenu"); menu_->setAccessibleName("Wallet menu");
    menu_->setGeometry(288,0,44,60); menu_->setIconSize(QSize(24,24)); menu_->setAutoDefault(false);
    menu_->setCursor(Qt::PointingHandCursor); menu_->setFocusPolicy(Qt::StrongFocus);
    QObject::connect(menu_,&QPushButton::clicked,this,&NativeWalletPanel::showOverflowMenu);
    layers_=new DesktopModalHost(this,body_);
    setState(NativeWalletState::Unsupported);
}

NativeWalletPanel::~NativeWalletPanel() {
    if(layers_) layers_->shutdown();
}

void NativeWalletPanel::setState(NativeWalletState state) {
    state_=state;
    if(property("walletPreviewOnly").toBool()) { currencies_.clear(); currency_.clear(); preview_name_.clear(); }
    setProperty("walletPreviewOnly",false);
    if(overview_) overview_->hide();
    statement_->show();
    setWindowTitle("Wallet");
    // Unsupported describes our provider capability, not a rejected official
    // account. The other two strings are the upstream wallet statement states.
    switch(state) {
    case NativeWalletState::Unsupported:
        statement_->setText("Wallet is not available on this server."); break;
    case NativeWalletState::Unavailable:
        statement_->setText("Wallet is not available for this account."); break;
    case NativeWalletState::Unreachable:
        statement_->setText("Couldn't load your wallet."); break;
    }
    setProperty("walletState",static_cast<int>(state));
    refreshNativePalette();
}

void NativeWalletPanel::setPreviewOverview(const QString& name) {
    preview_name_=name;
    if(currencies_.isEmpty()) {
        currencies_={{"USD","US Dollar"},{"EUR","Euro"},{"CNY","Chinese Yuan"},{"GBP","British Pound"},{"INR","Indian Rupee"},{"JPY","Japanese Yen"}};
        currency_="USD";
    }
    refreshOverview_={}; delete overview_;
    overview_=new QScrollArea(body_); overview_->setObjectName("walletPreviewOverview");
    overview_->setGeometry(0,0,392,558); overview_->setFrameShape(QFrame::NoFrame);
    overview_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); overview_->setWidgetResizable(true);
    auto* content=new QWidget; content->setFixedWidth(392);
    auto* layout=new QVBoxLayout(content); layout->setContentsMargins(0,6,0,0); layout->setSpacing(0);
    auto* card=new WalletPreviewCard(name,content); card->setCurrency(currency_);
    layout->addWidget(card,0,Qt::AlignHCenter);
    auto* actions=new QWidget(content); actions->setFixedHeight(52);
    auto* buttons=new QHBoxLayout(actions); buttons->setContentsMargins(20,12,20,0); buttons->setSpacing(12);
    QVector<QPushButton*> disabled;
    for(const auto& text:QStringList{"Add Funds","Send"}) {
        auto* button=new QPushButton(text,actions); button->setAccessibleName(text);
        button->setObjectName(text=="Send" ? "walletSend" : "walletAddFunds");
        button->setFixedHeight(40); button->setEnabled(false);
        button->setToolTip("Not available in UI preview"); buttons->addWidget(button); disabled.push_back(button);
    }
    layout->addWidget(actions); layout->addSpacing(12);
    auto* about=new QWidget(content); auto* rows=new QVBoxLayout(about);
    rows->setContentsMargins(0,24,0,24); rows->setSpacing(20);
    QVector<QLabel*> titles,texts,icons;
    const QStringList headings={"Send Money Instantly","No Fees","Blockchain Verified"};
    const QStringList descriptions={"Send Grams in any chat, just like sharing a photo.",
        "First 5 transfers each day are free, the rest cost almost nothing.",
        "All transactions are recorded and verifiable on a public ledger."};
    const QStringList symbols={"instant","fees","chain"};
    for(int i=0;i<headings.size();++i) {
        auto* row=new QWidget(about); auto* grid=new QGridLayout(row);
        grid->setContentsMargins(48,0,54,0); grid->setHorizontalSpacing(18); grid->setVerticalSpacing(3);
        auto* icon=new QLabel(row); icon->setFixedSize(24,24); icon->setProperty("walletSymbol",symbols[i]);
        auto* title=new QLabel(headings[i],row); auto titleFont=font(); titleFont.setPixelSize(15); titleFont.setWeight(QFont::DemiBold); title->setFont(titleFont);
        auto* text=new QLabel(descriptions[i],row); auto bodyFont=font(); bodyFont.setPixelSize(13); text->setFont(bodyFont); text->setWordWrap(true); text->setFixedWidth(248);
        grid->addWidget(icon,0,0,2,1,Qt::AlignTop); grid->addWidget(title,0,1); grid->addWidget(text,1,1);
        rows->addWidget(row); icons.push_back(icon); titles.push_back(title); texts.push_back(text);
    }
    layout->addWidget(about); layout->addStretch();
    overview_->setWidget(content);
    refreshOverview_=[this,content,disabled,titles,texts,icons] {
        const auto bg=native_theme_color("windowBg",Qt::white);
        auto palette=overview_->palette(); palette.setColor(QPalette::Window,bg); palette.setColor(QPalette::Base,bg);
        overview_->setPalette(palette); overview_->viewport()->setPalette(palette); content->setPalette(palette); content->setAutoFillBackground(true);
        const auto primary=native_theme_color("windowBoldFg",Qt::black),secondary=native_theme_color("windowSubTextFg",QColor("#707579"));
        for(auto* title:titles) title->setStyleSheet("background:transparent;color:"+primary.name()+";");
        for(auto* text:texts) text->setStyleSheet("background:transparent;color:"+secondary.name()+";");
        for(auto* icon:icons) icon->setPixmap(wallet_symbol(icon->property("walletSymbol").toString(),24,primary,devicePixelRatioF()));
        const auto buttonBg=native_theme_color("activeButtonBg",QColor("#40a7e3")),buttonFg=native_theme_color("activeButtonFg",Qt::white);
        const QColor faded(qRound((buttonBg.red()+buttonFg.red())/2.),qRound((buttonBg.green()+buttonFg.green())/2.),qRound((buttonBg.blue()+buttonFg.blue())/2.));
        for(auto* button:disabled) button->setStyleSheet(QString("QPushButton:disabled {border:0;border-radius:20px;background:%1;color:%2;font-size:13px;font-weight:600;padding:0;}").arg(buttonBg.name(),faded.name()));
    };
    setProperty("walletPreviewOnly",true); setWindowTitle("Wallet — local sample data");
    statement_->hide(); overview_->show(); refreshNativePalette();
}

void NativeWalletPanel::setPreviewCurrency(const QString& currency) {
    const auto normalized=currency.toUpper();
    if(!property("walletPreviewOnly").toBool()
        || std::none_of(currencies_.begin(),currencies_.end(),[&](const auto& row) { return row.first==normalized; })) return;
    currency_=normalized;
    if(auto* card=dynamic_cast<WalletPreviewCard*>(findChild<QWidget*>("walletPreviewCard"))) card->setCurrency(currency_);
}

void NativeWalletPanel::refreshNativePalette() {
    const auto ink=native_theme_color("boxTitleCloseFg",QColor("#707579"));
    close_->setIcon(desktop_assets::native_icon("compose_close",24,ink));
    close_->setStyleSheet(QString("QPushButton {margin:8px;padding:0;border:0;background:transparent;} QPushButton:hover {background:%1;border-radius:22px;}")
        .arg(native_theme_color("windowBgOver",QColor("#f1f1f1")).name()));
    menu_->setIcon(desktop_assets::native_icon("more",24,ink));
    menu_->setStyleSheet(QString("QPushButton {margin:8px 0;padding:0;border:0;background:transparent;} QPushButton:hover {background:%1;border-radius:22px;} QPushButton[walletKeyboardFocus=\"true\"] {border:1px solid %2;border-radius:22px;}")
        .arg(native_theme_color("windowBgOver",QColor("#f1f1f1")).name(),native_theme_color("windowBgActive",QColor("#40a7e3")).name()));
    statement_->setStyleSheet(QString("background:transparent;color:%1;")
        .arg(native_theme_color("windowSubTextFg",QColor("#707579")).name()));
    if(refreshOverview_) refreshOverview_();
    if(layers_) for(auto* dialog:layers_->findChildren<QDialog*>()) wallet_sheet_palette(dialog);
    update();
}

void NativeWalletPanel::showOverflowMenu() {
    if(overflow_ && overflow_->isVisible()) { overflow_->close(); return; }
    auto* popup=new QMenu(this); overflow_=popup; popup->setObjectName("walletOverflowMenu");
    popup->setAttribute(Qt::WA_DeleteOnClose);
    const auto ink=native_theme_color("menuIconColor",QColor("#707579"));
    auto* currency=popup->addAction(wallet_menu_icon("currency",ink),currency_.isEmpty() ? QString("Currency") : "Currency\t"+currency_);
    currency->setObjectName("walletCurrencyAction");
    QObject::connect(currency,&QAction::triggered,this,[this] { if(overflow_) overflow_->close(); showCurrencyPicker(); });
    popup->addSeparator();
    auto* how=popup->addAction(wallet_menu_icon("help",ink),"What is Wallet?"); how->setObjectName("walletHowAction");
    QObject::connect(how,&QAction::triggered,this,[this] { if(overflow_) overflow_->close(); showHowItWorks(); });
    // Custody remains Unknown: no protection, backup or connected-app claims.
    popup->ensurePolished();
    popup->popup(menu_->mapToGlobal(QPoint(menu_->width()-popup->sizeHint().width(),52)));
}

void NativeWalletPanel::showCurrencyPicker() {
    if(layers_->activeDialog()) return;
    auto* dialog=new QDialog(this); dialog->setObjectName("walletCurrencyModal"); dialog->setWindowTitle("Choose Currency");
    dialog->setProperty("nativeBlockBackdropDismiss",true);
    dialog->setAttribute(Qt::WA_DeleteOnClose); dialog->resize(364,374);
    auto* root=new QVBoxLayout(dialog); root->setContentsMargins(0,0,0,0); root->setSpacing(0);
    auto* header=new QWidget(dialog); header->setFixedHeight(48);
    auto* title=new QLabel("Choose Currency",header); title->setGeometry(24,13,280,24); title->setProperty("walletTone","boxTitleFg");
    auto titleFont=font(); titleFont.setPixelSize(16); titleFont.setWeight(QFont::DemiBold); title->setFont(titleFont); root->addWidget(header);
    auto* searchRow=new QWidget(dialog); searchRow->setFixedHeight(44); root->addWidget(searchRow);
    auto* list=new WalletCurrencyList(dialog); list->setObjectName("walletCurrencyList"); list->setAccessibleName("Currencies");
    root->addWidget(list,1);
    auto* search=new WalletCurrencySearch(list,searchRow); search->setObjectName("walletCurrencySearch"); search->setAccessibleName("Search currencies");
    search->setPlaceholderText("Search"); search->setGeometry(8,6,348,32); search->setTextMargins(38,0,40,0);
    search->setStyleSheet("QLineEdit {background:transparent;border:0;padding:0;font-size:13px;}");
    auto* searchIcon=new QLabel(searchRow); searchIcon->setGeometry(18,10,24,24);
    searchIcon->setProperty("walletSearchIcon",true);
    searchIcon->setPixmap(desktop_assets::native_icon("search",24,native_theme_color("menuIconFg",QColor("#707579"))).pixmap(24,24));
    auto* clear=new QPushButton(searchRow); clear->setObjectName("walletCurrencyClear"); clear->setAccessibleName("Clear search");
    clear->setProperty("walletSearchClear",true);
    clear->setGeometry(320,0,44,44); clear->setAutoDefault(false); clear->setFocusPolicy(Qt::NoFocus);
    clear->setIcon(desktop_assets::native_icon("compose_close",24,native_theme_color("boxTitleCloseFg",QColor("#707579")))); clear->hide();
    QObject::connect(clear,&QPushButton::clicked,search,[search] { search->clear(); search->setFocus(); });
    auto* empty=new QLabel("No currencies found",list); empty->setObjectName("walletCurrencyEmpty"); empty->setProperty("walletTone","windowSubTextFg");
    empty->setAlignment(Qt::AlignCenter); empty->setGeometry(0,0,364,100);
    auto* footer=new QWidget(dialog); footer->setFixedHeight(54); auto* buttons=new QHBoxLayout(footer); buttons->setContentsMargins(6,10,10,10); buttons->addStretch();
    auto* close=new QPushButton("Close",footer); close->setFixedSize(72,34); close->setAutoDefault(false); buttons->addWidget(close); root->addWidget(footer);
    QObject::connect(close,&QPushButton::clicked,dialog,&QDialog::reject);
    const auto words=[](QString text) {
        text=text.normalized(QString::NormalizationForm_KD); text.remove(QRegularExpression("\\p{M}"));
        return text.toCaseFolded().split(QRegularExpression("[^\\p{L}\\p{N}]+"),Qt::SkipEmptyParts);
    };
    const auto rebuild=[this,list,empty,clear,words](const QString& query) {
        list->clear(); const auto filter=words(query);
        for(const auto& row:currencies_) {
            const auto tokens=words(row.first+' '+row.second); bool matches=true;
            for(const auto& word:filter) if(std::none_of(tokens.begin(),tokens.end(),[&](const QString& candidate) { return candidate.startsWith(word); })) { matches=false; break; }
            if(!matches) continue;
            auto* item=new QListWidgetItem(row.first+' '+row.second,list); item->setData(Qt::UserRole,row.first); item->setData(Qt::UserRole+1,row.second); item->setData(Qt::UserRole+2,row.first==currency_);
        }
        empty->setVisible(list->count()==0); clear->setVisible(!query.isEmpty());
        list->setCurrentRow(query.isEmpty() ? -1 : list->count() ? 0 : -1);
    };
    const auto choose=[this,dialog,list] {
        auto* item=list->currentItem(); if(!item) return;
        const auto selected=item->data(Qt::UserRole).toString();
        const bool changed=selected!=currency_;
        setPreviewCurrency(selected);
        const auto notify=previewCurrencyChanged; const QPointer<QDialog> page(dialog);
        if(changed && notify) notify(selected);
        if(page) page->accept();
    };
    QObject::connect(search,&QLineEdit::textChanged,dialog,[rebuild,list](const QString& query) {
        rebuild(query); list->setCurrentRow(list->count() ? 0 : -1);
    });
    QObject::connect(search,&QLineEdit::returnPressed,dialog,choose);
    QObject::connect(list,&QListWidget::itemClicked,dialog,[choose](QListWidgetItem*) { choose(); });
    rebuild({}); wallet_sheet_close(dialog); wallet_sheet_palette(dialog);
    layers_->present(dialog); search->setFocus();
}

void NativeWalletPanel::showHowItWorks() {
    if(layers_->activeDialog()) return;
    auto* dialog=new QDialog(this); dialog->setObjectName("walletHowModal"); dialog->setWindowTitle("How It Works"); dialog->setAttribute(Qt::WA_DeleteOnClose);
    auto* root=new QVBoxLayout(dialog); root->setContentsMargins(0,24,0,0); root->setSpacing(0);
    root->addWidget(new WalletGramAnimation(dialog),0,Qt::AlignHCenter); root->addSpacing(12);
    const auto addLabel=[this,dialog](const QString& value,int pixels,bool bold,const char* tone) {
        auto* label=new QLabel(value,dialog); auto f=font(); f.setPixelSize(pixels); f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
        label->setFont(f); label->setWordWrap(true); label->setProperty("walletTone",tone); return label;
    };
    auto* title=addLabel("How It Works",17,true,"windowFg"); title->setContentsMargins(24,0,24,0); root->addWidget(title);
    auto* subtitle=addLabel(QString::fromUtf8("Only you control your funds — no one else has access."),13,false,"windowFg"); subtitle->setText(wallet_similar_lines(subtitle->text(),subtitle->font(),316)); subtitle->setContentsMargins(24,8,24,14); root->addWidget(subtitle);
    const QStringList headings={"Send Money Instantly","No Fees","Blockchain Verified"};
    const QStringList descriptions={"Send Grams in any chat, just like sharing a photo.","First 5 transfers each day are free, the rest cost almost nothing.","All transactions are recorded and verifiable on a public ledger."};
    const QStringList symbols={"instant","fees","chain"};
    for(int i=0;i<3;++i) {
        auto* row=new QWidget(dialog); auto* grid=new QGridLayout(row); grid->setContentsMargins(70,8,24,6); grid->setVerticalSpacing(2);
        auto* icon=new QLabel(row); icon->setGeometry(27,15,24,24); icon->setProperty("walletSymbol",symbols[i]);
        auto* about=addLabel(descriptions[i],13,false,"windowSubTextFg"); about->setText(wallet_similar_lines(about->text(),about->font(),270));
        grid->addWidget(addLabel(headings[i],13,true,"windowBoldFg"),0,0); grid->addWidget(about,1,0);
        root->addWidget(row);
    }
    auto* footer=new QWidget(dialog); auto* buttons=new QHBoxLayout(footer); buttons->setContentsMargins(22,11,22,22);
    auto* got=new QPushButton("Got it",footer); got->setObjectName("walletHowDone"); got->setProperty("walletFilled",true); got->setFixedHeight(42); got->setAutoDefault(false); buttons->addWidget(got); root->addWidget(footer);
    QObject::connect(got,&QPushButton::clicked,dialog,&QDialog::accept);
    const int natural=root->totalHeightForWidth(364);
    dialog->resize(364,natural>0 ? natural : 455); wallet_sheet_close(dialog); wallet_sheet_palette(dialog); layers_->present(dialog);
}

void NativeWalletPanel::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(),native_theme_color("windowBg",Qt::white));
    painter.fillRect(QRect(0,0,width(),62),native_theme_color("windowBgOver",QColor("#f1f1f1")));
    auto titleFont=font(); titleFont.setPixelSize(18); titleFont.setWeight(QFont::DemiBold);
    painter.setFont(titleFont);
    painter.setPen(native_theme_color("windowFg",Qt::black));
    painter.drawText(QPoint(22,18+QFontMetrics(titleFont).ascent()),"Wallet");
    if(property("walletPreviewOnly").toBool()) {
        const int left=22+QFontMetrics(titleFont).horizontalAdvance("Wallet")+10;
        auto labelFont=font(); labelFont.setPixelSize(11); painter.setFont(labelFont);
        painter.setPen(native_theme_color("windowSubTextFg",QColor("#707579")));
        painter.drawText(QPoint(left,18+QFontMetrics(titleFont).ascent()),"Preview");
    }
}

void NativeWalletPanel::mousePressEvent(QMouseEvent* event) {
    if(event->button()==Qt::LeftButton && event->position().y()<62 && windowHandle()) {
        windowHandle()->startSystemMove(); event->accept(); return;
    }
    QDialog::mousePressEvent(event);
}

// One motion owner per Qt checkbox/radio; no allocation inside painting.
class NativeIndicatorMotion final : public QObject {
public:
    explicit NativeIndicatorMotion(QAbstractButton* button);
    qreal progress();
    void paintRipple(QPainter& painter,const QRect& indicator,qreal level);
protected:
    bool eventFilter(QObject* watched,QEvent* event) override;
private:
    void settle();
    void toggled(bool checked);
    QAbstractButton* button_;
    NativeVariantAnimation animation_;
    NativeRippleAnimation ripple_;
    bool target_=false;
};

namespace {

qint64 previewWaveDuration(const QByteArray& bytes) {
    // Read only bounded RIFF chunks; never trust declared offsets/byte rates.
    if (bytes.size() < 12 || bytes.first(4) != "RIFF" || bytes.mid(8, 4) != "WAVE") return 2000;
    const quint64 declared = quint64(qFromLittleEndian<quint32>(bytes.constData() + 4)) + 8;
    if (declared < 12 || declared > quint64(bytes.size())) return 2000;
    quint32 rate = 0;
    quint16 channels = 0, bits = 0, alignment = 0, encoding = 0;
    quint64 payload = 0;
    bool haveFormat = false, haveData = false;
    for (quint64 offset = 12; offset + 8 <= declared;) {
        const char* chunk = bytes.constData() + qsizetype(offset);
        const quint64 size = qFromLittleEndian<quint32>(chunk + 4);
        if (size > declared - offset - 8) return 2000;
        if (std::memcmp(chunk, "fmt ", 4) == 0 && size >= 16) {
            encoding = qFromLittleEndian<quint16>(chunk + 8);
            channels = qFromLittleEndian<quint16>(chunk + 10);
            rate = qFromLittleEndian<quint32>(chunk + 12);
            alignment = qFromLittleEndian<quint16>(chunk + 20);
            bits = qFromLittleEndian<quint16>(chunk + 22);
            haveFormat = true;
        } else if (std::memcmp(chunk, "data", 4) == 0) {
            payload = size;
            haveData = true;
        }
        const quint64 next = offset + 8 + size + (size & 1);
        if (next <= offset || next > declared) return 2000;
        offset = next;
    }
    if (!haveFormat || !haveData || (encoding != 1 && encoding != 3)
        || !channels || channels > 8 || !rate || rate > 384000
        || (bits != 8 && bits != 16 && bits != 24 && bits != 32)
        || (encoding == 3 && bits != 32) || alignment != channels * (bits / 8)
        || payload % alignment) return 2000;
    const auto milliseconds = qint64((payload / alignment) * 1000 / rate);
    return milliseconds > 0 ? milliseconds : 2000;
}

class CaptureBuffer final : public QIODevice {
  public:
    CaptureBuffer(VoiceCapture* owner, int rate, int channels, int bytes, bool floating, bool retainAudio = true)
        : owner_(owner), sample_bytes_(bytes), floating_(floating), frame_bytes_(channels * bytes),
          retain_audio_(retainAudio),
          limit_(std::min<qint64>(24 * 1024 * 1024, qint64(rate) * channels * bytes * 300)) {
        limit_ -= limit_ % frame_bytes_;
        // Avoid geometric QByteArray growth exceeding the memory budget.
        // Capture plus finalized WAV coexist only while encoding (<48 MiB).
        if (retain_audio_) {
            data_.reserve(qsizetype(limit_));
        }
        open(QIODevice::WriteOnly);
    }
    bool isSequential() const override {
        return true;
    }
    QByteArray take() {
        const QMutexLocker guard(&mutex_);
        data_.truncate(data_.size() - data_.size() % frame_bytes_);
        return std::move(data_);
    }
    float takeLevel() {
        return peak_.exchange(0.f, std::memory_order_relaxed);
    }

  protected:
    qint64 readData(char*, qint64) override {
        return -1;
    }
    qint64 writeData(const char* data, qint64 length) override {
        bool limitReached = false;
        if (retain_audio_) {
            const QMutexLocker guard(&mutex_);
            const qint64 accepted = std::min(length, limit_ - data_.size());
            if (accepted > 0) {
                data_.append(data, qsizetype(accepted));
            }
            limitReached = data_.size() >= limit_;
        }
        float peak = 0.f;
        for (qint64 offset = 0; offset + sample_bytes_ <= length; offset += sample_bytes_) {
            float sample = 0.f;
            if (floating_) {
                std::memcpy(&sample, data + offset, sizeof(float));
            } else if (sample_bytes_ == 1) {
                sample = (quint8(data[offset]) - 128.f) / 128.f;
            } else if (sample_bytes_ == 2) {
                sample = qFromLittleEndian<qint16>(data + offset) / 32768.f;
            } else if (sample_bytes_ == 4) {
                sample = float(qFromLittleEndian<qint32>(data + offset) / 2147483648.);
            }
            if (std::isfinite(sample)) {
                peak = std::max(peak, std::min(1.f, std::abs(sample)));
            }
        }
        auto previous = peak_.load(std::memory_order_relaxed);
        while (previous < peak && !peak_.compare_exchange_weak(previous, peak, std::memory_order_relaxed)) {
        }
        if (limitReached && !limit_announced_.exchange(true)) {
            const auto owner = owner_;
            if (owner) {
                QMetaObject::invokeMethod(
                    owner,
                    [owner] {
                        if (owner && owner->active()) {
                            owner->stop(false);
                        }
                    },
                    Qt::QueuedConnection);
            }
        }
        return length;
    }

  private:
    QPointer<VoiceCapture> owner_;
    QMutex mutex_;
    QByteArray data_;
    std::atomic<float> peak_{0.f};
    std::atomic<bool> limit_announced_{false};
    int sample_bytes_;
    bool floating_;
    int frame_bytes_;
    bool retain_audio_ = true;
    qint64 limit_;
};

QByteArray waveBytes(QByteArray pcm, int rate, int channels, int sampleBytes, bool floating) {
    QByteArray result;
    result.reserve(58 + pcm.size() + 1);
    const auto little16 = [&result](quint16 value) {
        char bytes[2]; qToLittleEndian(value, bytes); result.append(bytes, 2);
    };
    const auto little32 = [&result](quint32 value) {
        char bytes[4]; qToLittleEndian(value, bytes); result.append(bytes, 4);
    };
    const bool pad = pcm.size() % 2;
    result.append("RIFF", 4); little32(36 + (floating ? 14 : 0) + quint32(pcm.size()) + (pad ? 1 : 0));
    result.append("WAVEfmt ", 8); little32(floating ? 18 : 16); little16(floating ? 3 : 1);
    little16(quint16(channels)); little32(quint32(rate));
    little32(quint32(rate * channels * sampleBytes));
    little16(quint16(channels * sampleBytes)); little16(quint16(sampleBytes * 8));
    if (floating) {
        little16(0); // WAVEFORMATEX cbSize.
        result.append("fact", 4); little32(4);
        little32(quint32(pcm.size() / (channels * sampleBytes)));
    }
    result.append("data", 4); little32(quint32(pcm.size())); result.append(pcm);
    if (pad) result.append('\0');
    return result;
}

QRect clientBodyRect(const QMainWindow* window) {
    return window && window->centralWidget() ? window->centralWidget()->geometry()
        : window ? window->rect() : QRect();
}

class CaptionButton final : public QToolButton {
public:
    enum Kind { Minimize, Maximize, Close };
    CaptionButton(Kind kind, QMainWindow* window, QWidget* parent)
        : QToolButton(parent), kind_(kind), window_(window) {
        setFixedSize(36, 24);
        setAutoRaise(true);
        setFocusPolicy(Qt::NoFocus);
        setMouseTracking(true);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        const bool callDark = window_ && window_->property("callPanelDark").toBool();
        const bool dark = callDark || palette().color(QPalette::Window).lightness() < 100;
        if (underMouse() || isDown())
            painter.fillRect(rect(), kind_ == Close ? QColor(isDown() ? "#c42b1c" : "#e81123")
                : dark ? QColor(isDown() ? "#51575c" : "#42484d")
                       : QColor(isDown() ? "#cccccc" : "#dddddd"));
        const QColor ink = kind_ == Close && (underMouse() || isDown()) ? Qt::white
            : callDark ? QColor("#f0f1f2") : dark ? QColor("#e2e5e8") : QColor("#666666");
        painter.setPen(QPen(ink, 1.));
        const int x = width() / 2 - 5, y = height() / 2 - 5;
        if (kind_ == Minimize) painter.drawLine(x, y + 7, x + 9, y + 7);
        else if (kind_ == Close) {
            painter.drawLine(x + 1, y + 1, x + 9, y + 9);
            painter.drawLine(x + 9, y + 1, x + 1, y + 9);
        } else if (window_ && window_->isMaximized()) {
            painter.drawRect(x + 2, y, 7, 7);
            painter.fillRect(QRect(x, y + 2, 8, 8), underMouse()
                ? dark ? QColor("#42484d") : QColor("#dddddd")
                : callDark ? QColor("#1b1f23") : dark ? QColor("#292e33") : QColor("#f0f0f0"));
            painter.drawRect(x, y + 2, 7, 7);
        } else painter.drawRect(x, y + 1, 9, 8);
    }
private:
    Kind kind_;
    QPointer<QMainWindow> window_;
};

// QWidget masks are binary even at high DPR. Composite the complete sheet
// through an antialiased alpha mask so child backgrounds share the native8px
// corners. This stays inside the existing client-area layer/backing store.
QPainterPath nativeSheetOutline(const QRectF& rect,bool flushBottom) {
    QPainterPath path; path.setFillRule(Qt::WindingFill); path.addRoundedRect(rect,8.,8.);
    if(flushBottom) {
        const qreal radius=std::min({8.,rect.width()/2,rect.height()/2});
        path.addRect(QRectF(rect.left(),rect.bottom()-radius,rect.width(),radius));
    }
    return path;
}

QString flatSheetStyle(const QDialog* dialog) {
    auto style=dialog->styleSheet();
    const auto selector=dialog->objectName().isEmpty() ? QStringLiteral("QDialog") : QStringLiteral("QDialog#")+dialog->objectName();
    const auto suffix=QLatin1Char('\n')+selector+QStringLiteral(" {border-radius:0;}");
    if(style.endsWith(suffix)) return style;
    if(!style.isEmpty() && !style.contains(QLatin1Char('{'))) style=QStringLiteral("* {")+style+QStringLiteral("}");
    return style+suffix;
}

class RoundedSheetEffect final : public QGraphicsEffect {
public:
    explicit RoundedSheetEffect(QDialog* dialog) : QGraphicsEffect(dialog), dialog_(dialog) { dialog->installEventFilter(this); }
protected:
    bool eventFilter(QObject* watched,QEvent* event) override {
        if(watched==dialog_ && event->type()==QEvent::DynamicPropertyChange) update();
        if(watched==dialog_ && event->type()==QEvent::StyleChange && dialog_
            && !style_pending_ && flatSheetStyle(dialog_)!=dialog_->styleSheet()) {
            style_pending_=true;
            // Reapply after Qt finishes stylesheet repolish, before its posted
            // paint. Never mutate a style while its own polish stack is active.
            QTimer::singleShot(0,this,[this] {
                style_pending_=false; if(!dialog_) return;
                const auto style=flatSheetStyle(dialog_); if(style!=dialog_->styleSheet()) dialog_->setStyleSheet(style);
            });
        }
        return QGraphicsEffect::eventFilter(watched,event);
    }
    void draw(QPainter* painter) override {
        if(!dialog_) return;
        const bool profile=qEnvironmentVariableIsSet("TELEGRAM_LIKE_UI_PROFILE_PAINT"); QElapsedTimer paintClock; if(profile) paintClock.start();
        QPoint offset; const auto pixmap=sourcePixmap(Qt::LogicalCoordinates,&offset,QGraphicsEffect::NoPad);
        if(pixmap.isNull()) return;
        const auto sourceMs=profile ? paintClock.elapsed() : 0;
        auto image=pixmap.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const auto imageMs=profile ? paintClock.elapsed() : 0;
        QImage mask(image.size(),QImage::Format_ARGB32_Premultiplied); mask.setDevicePixelRatio(pixmap.devicePixelRatio()); mask.fill(Qt::transparent);
        {
            QPainter alpha(&mask); alpha.setRenderHint(QPainter::Antialiasing); alpha.setPen(Qt::NoPen); alpha.setBrush(Qt::white);
            const auto rect=QRectF(dialog_->rect()).translated(-offset);
            alpha.drawRoundedRect(rect,8.,8.);
            if(dialog_->property("nativeSheetFlushBottom").toBool()) {
                const qreal radius=std::min({8.,rect.width()/2,rect.height()/2});
                alpha.fillRect(QRectF(rect.left(),rect.bottom()-radius,rect.width(),radius),Qt::white);
            }
        }
        {
            QPainter composite(&image); composite.setCompositionMode(QPainter::CompositionMode_DestinationIn); composite.drawImage(QPoint(),mask);
        }
        const auto maskMs=profile ? paintClock.elapsed() : 0;
        painter->drawImage(offset,image);
        static int samples=0; if(profile && samples<60 && paintClock.elapsed()>=20) { ++samples; qInfo()<<"[sheet-paint]"<<dialog_->objectName()<<"total_ms"<<paintClock.elapsed()<<"source_ms"<<sourceMs<<"image_ms"<<imageMs-sourceMs<<"mask_ms"<<maskMs-imageMs; }
    }
private:
    QPointer<QDialog> dialog_;
    bool style_pending_=false;
};

class LayerDimmer final : public QWidget {
public:
    explicit LayerDimmer(QWidget* parent) : QWidget(parent) {
        setObjectName("desktopModalDimmer");
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(0, 0, 0, 127));
    }
};

bool isLayerBackdrop(const QDialog* dialog) {
    return dialog && dialog->property("layerBackdrop").toBool();
}

int nativeButtonTextSkip(const QAbstractButton* button) {
    const auto skip=button->property("nativeIndicatorTextSkip");
    return skip.isValid() ? std::max(0,skip.toInt()) : 12;
}

QSize nativeButtonSize(const QAbstractButton* button, int indicator) {
    const auto margins = button->contentsMargins();
    const auto text = button->fontMetrics().size(Qt::TextShowMnemonic, button->text());
    return QSize(indicator + (button->text().isEmpty() ? 0 : nativeButtonTextSkip(button) + text.width())
                     + margins.left() + margins.right(),
                 std::max(indicator, text.height()) + 4 + margins.top() + margins.bottom());
}

QRect nativeIndicatorRect(const QAbstractButton* button,int indicator) {
    const auto content=button->contentsRect();
    const auto sourceTop=button->property("nativeIndicatorTop");
    const int y=sourceTop.isValid() ? content.top()+sourceTop.toInt() : content.center().y()-indicator/2;
    return QStyle::visualRect(button->layoutDirection(),content,QRect(content.left(),y,indicator,indicator));
}

void paintNativeButton(QAbstractButton* button, int indicator, bool radio,
                       Qt::CheckState state,NativeIndicatorMotion* motion) {
    QPainter painter(button);
    QStyleOption option;
    option.initFrom(button);
    button->style()->drawPrimitive(QStyle::PE_Widget, &option, &painter, button);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto content = button->contentsRect();
    const QRect indicatorRect=nativeIndicatorRect(button,indicator);
    const int textSkip=nativeButtonTextSkip(button);
    const QRect logicalText(content.left() + indicator + textSkip, content.top(),
                            std::max(0, content.width() - indicator - textSkip), content.height());
    const auto textRect = QStyle::visualRect(button->layoutDirection(), content, logicalText);
    const auto group = button->isActiveWindow() ? QPalette::Active : QPalette::Inactive;
    const qreal level=motion->progress();
    if(button->isEnabled()) motion->paintRipple(painter,indicatorRect,level);
    else painter.setOpacity(.5);
    const bool languageRadio=radio && button->property("nativeLanguageRadio").toBool();
    QColor primary(design::native_settings_colors().checkbox_active);
    QColor border(design::native_settings_colors().checkbox_border);
    if(button->property("nativeCallDeviceRadio").toBool()) { primary=QColor("#4db8ff"); border=QColor("#91979e"); }
    const auto mix=[](const QColor& from,const QColor& to,qreal ratio) { return QColor(qRound(from.red()+(to.red()-from.red())*ratio),qRound(from.green()+(to.green()-from.green())*ratio),qRound(from.blue()+(to.blue()-from.blue())*ratio),qRound(from.alpha()+(to.alpha()-from.alpha())*ratio)); };
    const auto ink=mix(border,primary,level);
    const qreal inset=radio ? 2. : 1.;
    const auto shape = QRectF(indicatorRect).adjusted(inset,inset,-inset,-inset);
    const bool checked = level>0.;
    painter.setPen(QPen(ink,2.));
    auto fill=ink; fill.setAlphaF(fill.alphaF()*level);
    painter.setBrush(!radio ? QBrush(fill) : Qt::NoBrush);
    if (radio && button->property("privacyPremiumLocked").toBool()) {
        desktop_assets::application_grayscale_icon(":/native/icons/info/info_rights_lock",border).paint(&painter,indicatorRect);
    } else if (radio) {
        if(languageRadio) painter.setBrush(QColor(design::active_theme().surface));
        painter.drawEllipse(shape);
        if (checked) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(ink);
            const qreal skip=11.-5.*level;
            painter.drawEllipse(QRectF(indicatorRect).adjusted(skip,skip,-skip,-skip));
        }
    } else {
        painter.drawRoundedRect(shape, 2., 2.);
        if (checked) {
            const auto origin = indicatorRect.topLeft();
            painter.setPen(QPen(QColor(Qt::white), 2.2, Qt::SolidLine,
                                Qt::RoundCap, Qt::RoundJoin));
            if (state == Qt::PartiallyChecked) {
                painter.drawLine(QPointF(origin.x() + 6., origin.y() + 11.),
                                 QPointF(origin.x() + 16., origin.y() + 11.));
            } else {
                // defaultCheckboxIcon: original14x10 mask at4,7. The22px
                // native_icon canvas centres it at4,6, hence the1px offset.
                desktop_assets::native_icon("checkbox_check",22,Qt::white).paint(
                    &painter,indicatorRect.translated(0,1),Qt::AlignCenter,
                    QIcon::Normal);
            }
        }
    }
    painter.setFont(button->font());
    painter.setPen(button->property("nativeCallDeviceRadio").toBool() ? QColor(Qt::white) : button->palette().color(group, QPalette::WindowText));
    const auto mnemonic = button->style()->styleHint(QStyle::SH_UnderlineShortcut, &option, button)
        ? Qt::TextShowMnemonic : Qt::TextHideMnemonic;
    const auto textTop=button->property("nativeIndicatorTextTop");
    if(textTop.isValid()) {
        // settingsCheckbox uses textPosition(15,1), relative to the check
        // canvas, then Ui::Text::Renderer adds the rounded font ascent.
        const auto label=button->fontMetrics().elidedText(button->text(),Qt::ElideRight,textRect.width());
        const int x=button->layoutDirection()==Qt::RightToLeft
            ? textRect.right()+1-qRound(QFontMetricsF(button->font()).horizontalAdvance(label)) : textRect.left();
        painter.drawText(QPointF(x,indicatorRect.top()+textTop.toInt()+qRound(QFontMetricsF(button->font()).ascent())),label);
    } else {
        painter.drawText(textRect, Qt::AlignVCenter
            | (button->layoutDirection() == Qt::RightToLeft ? Qt::AlignRight : Qt::AlignLeft)
            | mnemonic, button->text());
    }
    // Upstream Checkbox::paintEvent has no additional focus-frame painter.
    // Keep Qt keyboard focus and activation, without a non-native dashed box.
}

} // namespace


#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
static QAudioDevice selected_audio_device(bool capture) {
    const auto id=QSettings().value(capture ? "media/capture_device" : "media/playback_device").toByteArray();
    if(id.isEmpty() || id=="default") return capture ? QMediaDevices::defaultAudioInput() : QMediaDevices::defaultAudioOutput();
    const auto devices=capture ? QMediaDevices::audioInputs() : QMediaDevices::audioOutputs();
    for(const auto& device:devices) if(device.id()==id) return device;
    return capture ? QMediaDevices::defaultAudioInput() : QMediaDevices::defaultAudioOutput();
}
#endif

struct VoicePlayback::Impl {
    bool preview = false;
    bool playing = false;
    bool loaded = false;
    qint64 position = 0;
    qint64 duration = 0;
    QString error;
    QTimer* timer = nullptr;
    QElapsedTimer tick;
    std::unique_ptr<QBuffer> buffer;
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    QMediaPlayer* player = nullptr;
    QAudioOutput* output = nullptr;
#endif
};

VoicePlayback::VoicePlayback(QObject* parent) : QObject(parent), impl_(std::make_unique<Impl>()) {
    impl_->timer = new QTimer(this);
    impl_->timer->setInterval(50);
    connect(impl_->timer, &QTimer::timeout, this, [this] {
        if (!impl_->preview || !impl_->playing) return;
        impl_->position = std::min(impl_->duration, impl_->position + impl_->tick.restart());
        const bool ended = impl_->position >= impl_->duration;
        if (ended) { impl_->playing = false; impl_->timer->stop(); }
        const auto position = impl_->position, duration = impl_->duration;
        const QPointer<VoicePlayback> guard(this);
        emit progressChanged(position, duration);
        if (guard && ended) emit guard->stateChanged(false);
    });
}

VoicePlayback::~VoicePlayback() {
    blockSignals(true);
    stop();
}

bool VoicePlayback::start(QByteArray data, bool preview) {
    const QPointer<VoicePlayback> guard(this);
    stop();
    if (!guard) return false;
    auto& state = *impl_;
    state.error.clear();
    state.preview = preview;
    // Isolated preview never constructs media players/audio outputs and never
    // enumerates devices. RIFF parsing is a pure byte operation.
    if (preview) {
        state.duration = previewWaveDuration(data);
        state.position = 0;
        state.loaded = true;
        state.playing = true;
        state.tick.start();
        state.timer->start();
        const auto duration = state.duration;
        emit progressChanged(0, duration);
        if (guard) emit guard->stateChanged(true);
        return true;
    }
    if (data.isEmpty()) state.error = tr("The voice message is empty.");
    else if (data.size() > 64 * 1024 * 1024) state.error = tr("The voice message is too large to play.");
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    else {
        state.buffer = std::make_unique<QBuffer>();
        state.buffer->setData(std::move(data));
        state.buffer->open(QIODevice::ReadOnly);
        state.player = new QMediaPlayer(this);
        state.output = new QAudioOutput(this);
        state.output->setDevice(selected_audio_device(false));
        state.output->setVolume(1.f);
        state.player->setAudioOutput(state.output);
        connect(state.player, &QMediaPlayer::positionChanged, this, [this](qint64 value) {
            impl_->position = std::max<qint64>(0, value);
            emit progressChanged(impl_->position, impl_->duration);
        });
        connect(state.player, &QMediaPlayer::durationChanged, this, [this](qint64 value) {
            impl_->duration = std::max<qint64>(0, value);
            emit progressChanged(impl_->position, impl_->duration);
        });
        connect(state.player, &QMediaPlayer::playbackStateChanged, this,
                [this](QMediaPlayer::PlaybackState value) {
            const bool playing = value == QMediaPlayer::PlayingState;
            if (impl_->playing == playing) return;
            impl_->playing = playing;
            emit stateChanged(playing);
        });
        connect(state.player, &QMediaPlayer::errorOccurred, this,
                [this](QMediaPlayer::Error code, const QString& message) {
            if (code == QMediaPlayer::NoError) return;
            impl_->error = message.isEmpty() ? tr("This voice message could not be played.") : message;
            const auto error = impl_->error;
            const bool wasPlaying = impl_->playing;
            impl_->playing = false;
            const QPointer<VoicePlayback> guard(this);
            if (wasPlaying) emit stateChanged(false);
            if (guard) emit guard->failed(error);
        });
        state.loaded = true;
        state.player->setSourceDevice(state.buffer.get());
        if (!guard) return false;
        if (!state.player || !state.error.isEmpty()) return false;
        state.player->play();
        return guard && guard->error().isEmpty();
    }
#else
    else state.error = tr("Audio playback is unavailable in this build.");
#endif
    emit failed(state.error);
    return false;
}

void VoicePlayback::togglePause() {
    auto& state = *impl_;
    if (!state.loaded) return;
    if (state.preview) {
        state.playing = !state.playing;
        if (state.playing) {
            if (state.position >= state.duration) state.position = 0;
            state.tick.restart();
            state.timer->start();
        } else state.timer->stop();
        emit stateChanged(state.playing);
        return;
    }
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    if (state.player) {
        if (state.player->playbackState() == QMediaPlayer::PlayingState) state.player->pause();
        else {
            if (state.position >= state.duration && state.duration > 0) state.player->setPosition(0);
            state.player->play();
        }
    }
#endif
}

void VoicePlayback::seek(qint64 milliseconds) {
    auto& state = *impl_;
    if (!state.loaded) return;
    const auto target = std::clamp<qint64>(milliseconds, 0, state.duration);
    if (state.preview) {
        state.position = target;
        state.tick.restart();
        emit progressChanged(state.position, state.duration);
    }
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    else if (state.player) state.player->setPosition(target);
#endif
}

void VoicePlayback::stop() {
    auto& state = *impl_;
    state.timer->stop();
    const bool wasPlaying = state.playing;
    state.playing = false;
    state.loaded = false;
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    if (state.player) {
        disconnect(state.player, nullptr, this, nullptr);
        state.player->stop();
        state.player->setSourceDevice(nullptr);
        delete state.player;
        state.player = nullptr;
    }
    delete state.output;
    state.output = nullptr;
#endif
    // The media backend is gone before its QIODevice/backing bytes are freed.
    state.buffer.reset();
    state.position = 0;
    state.duration = 0;
    const QPointer<VoicePlayback> guard(this);
    if (wasPlaying) emit stateChanged(false);
    if (guard) emit guard->progressChanged(0, 0);
}

bool VoicePlayback::playing() const { return impl_->playing; }
qint64 VoicePlayback::position() const { return impl_->position; }
qint64 VoicePlayback::duration() const { return impl_->duration; }
QString VoicePlayback::error() const { return impl_->error; }

struct NativeSlideWrap::Impl {
    explicit Impl(NativeSlideWrap* owner,QWidget* content):owner(owner),content(content),animation(owner) {
        content->setParent(owner); content->show(); animation.setObjectName("nativeSlideWrapAnimation"); animation.setDuration(150); animation.setEasingCurve(QEasingCurve::Linear); animation.setStartValue(1.); animation.setEndValue(1.);
        QObject::connect(&animation,&QVariantAnimation::valueChanged,owner,[this](const QVariant& value) { progress=value.toReal(); apply(); });
        QObject::connect(&animation,&QVariantAnimation::finished,owner,[this] { progress=shown ? 1. : 0.; apply(); if(!shown) this->owner->hide(); });
    }
    void apply() {
        if(updating) return; updating=true;
        const QRect childRect(0,0,owner->width(),naturalHeight); if(content->geometry()!=childRect) content->setGeometry(childRect);
        naturalHeight=content->minimumHeight()==content->maximumHeight() ? content->minimumHeight() : std::max(content->minimumHeight(),content->sizeHint().height());
        const int next=qRound(naturalHeight*progress); const bool changed=owner->height()!=next || owner->minimumHeight()!=next;
        if(changed) { owner->setFixedHeight(next); owner->updateGeometry(); if(auto* parent=owner->parentWidget(); parent && parent->layout()) parent->layout()->activate(); }
        updating=false; if(changed && owner->heightChanged) owner->heightChanged();
    }
    NativeSlideWrap* owner; QWidget* content; NativeVariantAnimation animation; int naturalHeight=0; qreal progress=1.; bool shown=true,updating=false;
};
NativeSlideWrap::NativeSlideWrap(QWidget* content,QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>(this,content)) { setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed); refreshContentHeight(); }
NativeSlideWrap::~NativeSlideWrap()=default;
void NativeSlideWrap::refreshContentHeight() { if(!impl_) return; const auto* child=impl_->content; impl_->naturalHeight=child->minimumHeight()==child->maximumHeight() ? child->minimumHeight() : std::max(child->minimumHeight(),child->sizeHint().height()); impl_->apply(); }
QSize NativeSlideWrap::sizeHint() const { return impl_ ? QSize(impl_->content->sizeHint().width(),qRound(impl_->naturalHeight*impl_->progress)) : QSize(); }
void NativeSlideWrap::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); if(impl_) { impl_->content->resize(width(),impl_->naturalHeight); refreshContentHeight(); } }
void NativeSlideWrap::setShown(bool shown,bool animated) {
    if(impl_->shown==shown) return; impl_->shown=shown; impl_->animation.stop();
    const bool visibleParent=parentWidget() ? parentWidget()->isVisible() : isVisible();
    if(!animated || !visibleParent) { impl_->progress=shown ? 1. : 0.; impl_->apply(); setVisible(shown); return; }
    if(shown) show(); impl_->animation.setStartValue(impl_->progress); impl_->animation.setEndValue(shown ? 1. : 0.); impl_->animation.start();
}

struct NativeRippleAnimation::Impl final {
public:
    explicit Impl(QWidget* owner):owner_(owner) {}
    void start(QPointF origin,const QRectF& mask) {
        stop(); pulses_.erase(std::remove_if(pulses_.begin(),pulses_.end(),[](const auto& pulse) { return pulse->fading && pulse->opacity<=0.; }),pulses_.end());
        auto pulse=std::make_shared<Pulse>(owner_); pulse->origin=origin; qreal distance=0.;
        for(const auto& corner:{mask.topLeft(),mask.topRight(),mask.bottomLeft(),mask.bottomRight()}) distance=std::max(distance,QLineF(origin,corner).length()); pulse->radius=qRound(distance);
        pulse->grow.setObjectName("nativeRippleGrowAnimation"); pulse->fade.setObjectName("nativeRippleFadeAnimation");
        pulse->grow.setDuration(650); pulse->grow.setEasingCurve(QEasingCurve::OutQuint); pulse->grow.setStartValue(0.); pulse->grow.setEndValue(1.);
        pulse->fade.setDuration(200); pulse->fade.setStartValue(1.); pulse->fade.setEndValue(0.);
        const auto weak=std::weak_ptr<Pulse>(pulse);
        QObject::connect(&pulse->grow,&QVariantAnimation::valueChanged,owner_,[owner=owner_,weak](const QVariant& value) { if(auto pulse=weak.lock()) { pulse->progress=value.toReal(); owner->update(); } });
        QObject::connect(&pulse->fade,&QVariantAnimation::valueChanged,owner_,[owner=owner_,weak](const QVariant& value) { if(auto pulse=weak.lock()) { pulse->opacity=value.toReal(); owner->update(); } });
        QObject::connect(&pulse->fade,&QVariantAnimation::finished,owner_,[weak] { if(auto pulse=weak.lock()) { pulse->opacity=0.; pulse->grow.stop(); } });
        pulses_.push_back(pulse); pulse->grow.start(); owner_->update();
    }
    void stop() { if(!pulses_.empty()) { auto& pulse=pulses_.back(); if(!pulse->fading) { pulse->fading=true; pulse->fade.start(); } } }
    void clear() { pulses_.clear(); }
    void paint(QPainter& painter,const QColor& ink) const {
        for(const auto& pulse:pulses_) if(pulse->opacity>0.) {
            painter.save(); painter.setRenderHint(QPainter::Antialiasing); painter.setPen(Qt::NoPen); painter.setBrush(ink); painter.setOpacity(painter.opacity()*pulse->opacity);
            const qreal radius=qRound(pulse->radius*pulse->progress); painter.drawEllipse(pulse->origin,radius,radius); painter.restore();
        }
    }
private:
    struct Pulse { explicit Pulse(QWidget* owner):grow(owner),fade(owner) {} NativeVariantAnimation grow,fade; QPointF origin; int radius=0; qreal progress=0.,opacity=1.; bool fading=false; };
    QWidget* owner_; std::vector<std::shared_ptr<Pulse>> pulses_;
};

NativeRippleAnimation::NativeRippleAnimation(QWidget* owner):impl_(std::make_unique<Impl>(owner)) {}
NativeRippleAnimation::~NativeRippleAnimation()=default;
void NativeRippleAnimation::start(QPointF origin,const QRectF& mask) { impl_->start(origin,mask); }
void NativeRippleAnimation::stop() { impl_->stop(); }
void NativeRippleAnimation::clear() { impl_->clear(); }
void NativeRippleAnimation::paint(QPainter& painter,const QColor& ink) const { impl_->paint(painter,ink); }

struct NativeGiftCard::Impl {
    NativeGiftCardData data;
    NativeRippleAnimation ripple;
    QGraphicsDropShadowEffect* shadow=nullptr;
    Impl(NativeGiftCard* owner,NativeGiftCardData value):data(std::move(value)),ripple(owner) {
        shadow=new QGraphicsDropShadowEffect(owner); shadow->setOffset(0,1); shadow->setBlurRadius(12); owner->setGraphicsEffect(shadow);
    }
};
NativeGiftCard::NativeGiftCard(NativeGiftCardData data,QWidget* parent):QAbstractButton(parent),impl_(std::make_unique<Impl>(this,std::move(data))) {
    setFixedSize(107,164); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(impl_->data.title+", "+impl_->data.price); setEnabled(!impl_->data.soldOut);
    setStyleSheet("background:transparent;border:0;padding:0;"); refreshPalette();
    connect(this,&QAbstractButton::released,this,[this] { impl_->ripple.stop(); });
}
NativeGiftCard::~NativeGiftCard()=default;
void NativeGiftCard::setArtwork(QImage image) { impl_->data.artwork=std::move(image); update(); }
void NativeGiftCard::refreshPalette() {
    auto ink=native_theme_color("windowShadowFg",QColor(0,0,0,100)); ink.setAlphaF(ink.alphaF()*.3); impl_->shadow->setColor(ink); update();
}
void NativeGiftCard::mousePressEvent(QMouseEvent* event) { if(isEnabled() && event->button()==Qt::LeftButton) impl_->ripple.start(event->position(),rect()); QAbstractButton::mousePressEvent(event); }
void NativeGiftCard::keyPressEvent(QKeyEvent* event) {
    const auto key=event->key();
    if(navigate && (key==Qt::Key_Left || key==Qt::Key_Right || key==Qt::Key_Up || key==Qt::Key_Down || key==Qt::Key_Home || key==Qt::Key_End)) {
        navigate(key==Qt::Key_Left ? -1 : key==Qt::Key_Right ? 1 : key==Qt::Key_Up ? -3 : key==Qt::Key_Down ? 3 : key==Qt::Key_Home ? -100000 : 100000); event->accept(); return;
    }
    if((key==Qt::Key_Return || key==Qt::Key_Enter) && isEnabled()) { click(); event->accept(); return; }
    if(key==Qt::Key_Space && isEnabled()) impl_->ripple.start(rect().center(),rect());
    QAbstractButton::keyPressEvent(event);
}
void NativeGiftCard::keyReleaseEvent(QKeyEvent* event) { QAbstractButton::keyReleaseEvent(event); if(event->key()==Qt::Key_Space) impl_->ripple.stop(); }
void NativeGiftCard::hideEvent(QHideEvent* event) { impl_->ripple.clear(); QAbstractButton::hideEvent(event); }
void NativeGiftCard::paintEvent(QPaintEvent*) {
    QPainter p(this); p.setRenderHint(QPainter::Antialiasing); QPainterPath clip; clip.addRoundedRect(QRectF(rect()),12,12);
    p.fillPath(clip,native_theme_color("windowBg",Qt::white)); p.save(); p.setClipPath(clip); impl_->ripple.paint(p,native_theme_color("windowBgRipple",QColor(0,0,0,25))); p.restore();
    const auto& data=impl_->data;
    // An unresolved sticker is deliberately empty, matching native loading.
    if(!data.artwork.isNull()) {
        const auto size=data.artwork.size().scaled(QSize(80,80),Qt::KeepAspectRatio);
        p.drawImage(QRect(QPoint((width()-size.width())/2,(data.premium ? 0 : 24)+(80-size.height())/2),size),data.artwork);
    }
    QFont font("Open Sans"); font.setPixelSize(13); font.setWeight(QFont::DemiBold); p.setFont(font); const QFontMetrics metrics(font);
    if(data.premium) { p.setPen(native_theme_color("windowFg",Qt::black)); p.drawText(QRect(0,84,width(),metrics.height()),Qt::AlignHCenter|Qt::AlignTop,data.title); }
    const int textWidth=metrics.horizontalAdvance(data.price),priceWidth=textWidth+(data.premium ? 0 : 19),pillWidth=std::min(width()-8,priceWidth+16),pillHeight=metrics.height()+8;
    const QRect pill((width()-pillWidth)/2,height()-12-pillHeight,pillWidth,pillHeight);
    auto bg=native_theme_color(data.premium ? "lightButtonBgOver" : "creditsBg3",data.premium ? QColor("#e3f1fa") : QColor("#e7a622")); if(!data.premium) bg.setAlphaF(bg.alphaF()*.12);
    p.setPen(Qt::NoPen); p.setBrush(bg); p.drawRoundedRect(pill,pillHeight/2.,pillHeight/2.);
    const auto ink=native_theme_color(data.premium ? "windowActiveTextFg" : "creditsFg",data.premium ? QColor("#168acd") : QColor("#d9a300")); p.setPen(ink);
    if(!data.premium) desktop_assets::native_icon("settings_stars",16,ink).paint(&p,QRect(pill.left()+8,pill.top()+(pillHeight-16)/2,16,16));
    p.drawText(QRect(pill.left()+8+(data.premium ? 0 : 19),pill.top()+4,std::max(0,pillWidth-16-(data.premium ? 0 : 19)),metrics.height()),Qt::AlignHCenter|Qt::AlignTop,data.price);
    if(data.soldOut) { p.setPen(native_theme_color("windowSubTextFg",Qt::gray)); p.drawText(QRect(4,4,width()-8,20),Qt::AlignCenter,"Sold Out"); }
    if(hasFocus()) { QPen pen(native_theme_color("windowBgActive",QColor("#40a7e3")),1,Qt::DotLine); p.setPen(pen); p.setBrush(Qt::NoBrush); p.drawRoundedRect(QRectF(rect()).adjusted(1,1,-1,-1),11,11); }
}


NativeSettingsRow::NativeSettingsRow(QString label, QString value, QIcon icon, QWidget* parent)
    : QPushButton(std::move(label), parent), value_(std::move(value)), ripple_(this) {
    connect(this,&QAbstractButton::released,this,[this] { ripple_.stop(); });
    setObjectName("nativeSettingsRow");
    setIcon(std::move(icon));
    setIconSize(QSize(24, 24));
    setAccessibleName(text());
    setAccessibleDescription(value_);
    // settings_builder.cpp defaults to settingsButton: text height20 plus
    // 10px top/bottom padding. settingsButtonNoIcon uses bottom padding8.
    setFixedHeight(this->icon().isNull() ? 38 : 40);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCursor(Qt::PointingHandCursor);
    setAutoDefault(false);
    setMouseTracking(true);
}

void NativeSettingsRow::mousePressEvent(QMouseEvent* event) {
    if(event->button()==Qt::LeftButton && isEnabled()) ripple_.start(event->position(),rect());
    QPushButton::mousePressEvent(event);
}
void NativeSettingsRow::mouseReleaseEvent(QMouseEvent* event) {
    const QPointer<NativeSettingsRow> guard(this); QPushButton::mouseReleaseEvent(event);
    if(guard && event->button()==Qt::LeftButton) guard->ripple_.stop();
}
void NativeSettingsRow::keyPressEvent(QKeyEvent* event) {
    if(event->key()==Qt::Key_Space || event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter) {
        if(isEnabled() && !event->isAutoRepeat()) { setDown(true); ripple_.start(rect().center(),rect()); }
        event->accept(); return;
    }
    QPushButton::keyPressEvent(event);
}
void NativeSettingsRow::keyReleaseEvent(QKeyEvent* event) {
    if(event->key()==Qt::Key_Space || event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter) {
        const bool activate=isEnabled() && !event->isAutoRepeat() && isDown(); event->accept();
        if(activate) { setDown(false); ripple_.stop(); click(); } return;
    }
    QPushButton::keyReleaseEvent(event);
}
void NativeSettingsRow::focusOutEvent(QFocusEvent* event) { setDown(false); ripple_.stop(); QPushButton::focusOutEvent(event); }
void NativeSettingsRow::hideEvent(QHideEvent* event) { setDown(false); ripple_.clear(); QPushButton::hideEvent(event); }
void NativeSettingsRow::changeEvent(QEvent* event) { QPushButton::changeEvent(event); if(event->type()==QEvent::EnabledChange && !isEnabled()) { setDown(false); ripple_.clear(); } }

void NativeSettingsRow::setValue(QString value) {
    if (value_ == value) return;
    value_ = std::move(value);
    setAccessibleDescription(value_);
    update();
}

void NativeSettingsRow::setTrailingChevron(bool enabled) {
    if (trailing_chevron_ == enabled) return;
    trailing_chevron_ = enabled;
    update();
}

QSize NativeSettingsRow::sizeHint() const { return QSize(364, icon().isNull() ? 38 : 40); }
QSize NativeSettingsRow::minimumSizeHint() const { return QSize(120, icon().isNull() ? 38 : 40); }

void NativeSettingsRow::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto group = isEnabled() ? QPalette::Active : QPalette::Disabled;
    const bool over=isEnabled() && (underMouse() || isDown() || property("nativeSettingsKeyboardSelected").toBool());
    const auto variant=design::active_theme_variant(); const int scheme=static_cast<int>(variant);
    const char* backgrounds[]={"#ffffff","#ffffff","#17212b","#282e33"};
    const char* backgroundsOver[]={"#f1f1f1","#f1f1f1","#232e3c","#313b43"};
    painter.fillRect(rect(),design::colorize_theme_color(QColor((over ? backgroundsOver : backgrounds)[scheme]),variant));
    const char* rippleInk[]={"#e5e5e5","#e5e5e5","#24303d","#3f4850"};
    ripple_.paint(painter,design::colorize_theme_color(QColor(rippleInk[scheme]),variant));
    QFont rowFont(font());
    // Pinned lib_ui basic.style boxFontSize14 -> widgets.style boxTextStyle,
    // used by both settingsButton text and defaultSettingsRightLabel.
    rowFont.setPixelSize(property("nativeSettingsTextFontSize").isValid() ? std::max(1,property("nativeSettingsTextFontSize").toInt()) : 14);
    rowFont.setWeight(QFont::Normal);
    painter.setFont(rowFont);
    const QFontMetrics metrics(rowFont);
    // Ui::Text::Renderer uses top + styleFont.ascent with the font's rounded
    // QFontMetricsF ascent; it does not center text within SettingsButton's
    // nominal 20px content area. Keep that exact baseline for both labels.
    const int textTop = property("nativeSettingsTextTop").isValid() ? property("nativeSettingsTextTop").toInt() : property("nativePowerRow").toBool() ? 8 : 10;
    const int baseline = textTop + qRound(QFontMetricsF(rowFont).ascent());
    const bool rtl = layoutDirection() == Qt::RightToLeft;
    const auto visual = [this](const QRect& rect) {
        return QStyle::visualRect(layoutDirection(), this->rect(), rect);
    };
    // settings/settings.style: settingsButton padding (60,10,22,10),
    // iconLeft20; settingsButtonNoIcon paddingLeft22.
    const int nameLeft = property("nativeSettingsTextLeft").isValid() ? property("nativeSettingsTextLeft").toInt() : icon().isNull() ? 22 : property("nativePowerRow").toBool() ? 57 : 60;
    int right = width() - (property("nativeSettingsRightPadding").isValid() ? property("nativeSettingsRightPadding").toInt() : 22);
    if (trailing_chevron_) {
        const auto arrow = visual(QRect(right - 7, (height() - 12) / 2, 7, 12));
        painter.setPen(QPen(isEnabled() ? QColor("#a0aab2")
                                      : palette().color(group, QPalette::Mid),
                            1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath path;
        path.moveTo(rtl ? arrow.right() : arrow.left(), arrow.top());
        path.lineTo(rtl ? arrow.left() : arrow.right(), arrow.center().y());
        path.lineTo(rtl ? arrow.right() : arrow.left(), arrow.bottom());
        painter.drawPath(path);
        right -= 20;
    }
    const int available = std::max(0, right - nameLeft);
    // settings_common.cpp CreateRightLabel reserves the full title width
    // and settingsButtonRightSkip23; it has no percentage width cap.
    const int valueAvailable=std::max(0,available-qCeil(QFontMetricsF(rowFont).horizontalAdvance(text()))-23);
    auto valueFont=rowFont;
    if(property("nativeSettingsValueFontSize").isValid()) valueFont.setPixelSize(property("nativeSettingsValueFontSize").toInt());
    valueFont.setItalic(property("nativeSettingsValueItalic").toBool());
    valueFont.setStrikeOut(property("nativeSettingsValueStrikeout").toBool());
    const QFontMetricsF valueMetrics(valueFont);
    // Elide against the available budget, never a separately rounded natural
    // width: DirectWrite's fractional advance can otherwise turn English into
    // Engli... despite hundreds of spare pixels.
    const auto valueText=valueMetrics.elidedText(value_,Qt::ElideRight,valueAvailable);
    const int valueWidth=qCeil(valueMetrics.horizontalAdvance(valueText));
    const QRect nameRect = visual(QRect(nameLeft, 10,
        available, 20));
    // Follow the active native scheme rather than reducing all schemes to
    // a binary light/dark pair; disabled text keeps Qt's accessible palette.
    const auto& settingsColors = design::native_settings_colors();
    const char* attention[]={"#d14e4e","#d14e4e","#ec3942","#f57474"};
    const char* attentionOver[]={"#d14e4e","#d14e4e","#ec3942","#e76060"};
    const char* textOver[]={"#222222","#222222","#e9e9e9","#e9e9e9"};
    const QColor labelInk=property("nativeSettingsAttention").toBool() ? design::colorize_theme_color(QColor((over ? attentionOver : attention)[scheme]),variant) : property("nativeSettingsLight").toBool() ? QColor(settingsColors.active_text) : over ? design::colorize_theme_color(QColor(textOver[scheme]),variant) : QColor(settingsColors.body);
    painter.setPen(isEnabled() ? labelInk
                               : palette().color(group, QPalette::WindowText));
    const auto nameText = metrics.elidedText(text(), Qt::ElideRight, nameRect.width());
    const int nameX = rtl ? nameRect.right() + 1 - metrics.horizontalAdvance(nameText) : nameRect.left();
    if(!property("nativePowerGroupLabel").toBool() && !property("nativeSettingsCustomLabel").toBool()) painter.drawText(QPointF(nameX, baseline), nameText);
    if (valueWidth && !property("nativeSettingsCustomValue").toBool()) {
        const auto overrideInk=property("nativeSettingsValueInk").value<QColor>();
        painter.setPen(isEnabled() ? (overrideInk.isValid() ? overrideInk : QColor(settingsColors.active_text))
                                   : palette().color(group, QPalette::Text));
        painter.setFont(valueFont);
        const int valueRight=property("nativeSettingsValueRightPadding").isValid() ? width()-property("nativeSettingsValueRightPadding").toInt() : right-1;
        const auto valueRect = visual(QRect(valueRight-valueWidth, 10, valueWidth, 20));
        // FlatLabel paints at the left origin of its ceil-width widget.
        const int valueX = valueRect.left();
        const int valueBaseline=property("nativeSettingsValueTextTop").isValid() ? property("nativeSettingsValueTextTop").toInt()+qRound(valueMetrics.ascent()) : property("nativeSettingsValueCentered").toBool() ? (height()-qRound(QFontMetricsF(valueFont).height()))/2+qRound(QFontMetricsF(valueFont).ascent()) : baseline;
        painter.drawText(QPointF(valueX, valueBaseline), valueText);
    }
    const int iconSide=property("nativeSettingsIconSize").isValid() ? property("nativeSettingsIconSize").toInt() : 24;
    const int iconLeft=property("nativeSettingsIconLeft").isValid() ? property("nativeSettingsIconLeft").toInt() : 20;
    if (!icon().isNull()) icon().paint(&painter, visual(QRect(iconLeft, (height() - iconSide) / 2, iconSide, iconSide)), Qt::AlignCenter,
                                      isEnabled() ? QIcon::Normal : QIcon::Disabled);
}

namespace {
QFont notification_font(int size,bool semibold=false) {
    QFont font("Open Sans"); font.setPixelSize(size); font.setWeight(semibold ? QFont::DemiBold : QFont::Normal); return font;
}
QColor notification_service_bg() {
    const QColor colors[]={QColor(0x51,0x7c,0x41,0x7f),QColor(0,0x51,0x80,0x59),QColor(0x21,0x30,0x40,0xd5),QColor(0x36,0x3c,0x43,0xc8)};
    const auto variant=design::active_theme_variant(); return design::colorize_theme_color(colors[int(variant)],variant);
}

// boxes.style backgroundCheckbox/backgroundCheck, including its200ms
// circle-fill/check-cutout transition. The source service check has no ripple.
class NotificationServiceCheck final : public QCheckBox {
public:
    NotificationServiceCheck(const QString& text,QWidget* parent):QCheckBox(text,parent),motion_(this) {
        setFont(notification_font(13,true)); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::StrongFocus);
        setFixedSize(46+qCeil(QFontMetricsF(font()).horizontalAdvance(text)),30); motion_.setDuration(200);
        motion_.setObjectName("notificationServiceCheckAnimation");
        connect(&motion_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { level_=value.toReal(); update(); });
        connect(this,&QCheckBox::toggled,this,[this] { sync(); });
    }
protected:
    bool hitButton(const QPoint& point) const override { return rect().contains(point); }
    void checkStateSet() override { QCheckBox::checkStateSet(); sync(); }
    void hideEvent(QHideEvent* event) override { motion_.stop(); level_=isChecked() ? 1. : 0.; QCheckBox::hideEvent(event); }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(notification_service_bg()); p.drawRoundedRect(rect(),15,15);
        const qreal dpr=devicePixelRatioF(),level=qRound(std::clamp(level_,0.,1.)*29)/29.;
        QImage check(QSize(qCeil(18*dpr),qCeil(18*dpr)),QImage::Format_ARGB32_Premultiplied); check.setDevicePixelRatio(dpr); check.fill(Qt::transparent);
        { QPainter icon(&check); icon.setRenderHint(QPainter::Antialiasing); icon.setPen(Qt::NoPen); icon.setBrush(Qt::white);
          const qreal progress=level<=.5 ? 2*level : 2*level-1,shift=level<=.5 ? progress*2 : (1-progress)*2;
          icon.drawEllipse(QRectF(shift,shift,18-2*shift,18-2*shift)); icon.setCompositionMode(QPainter::CompositionMode_Source);
          if(level<=.5 && progress<1) { const qreal inset=2+progress*7; icon.setBrush(Qt::transparent); icon.drawEllipse(QRectF(inset,inset,18-2*inset,18-2*inset)); }
          else if(level>.5 && progress>0) { const QPointF tip(7,13); QPainterPath path; path.moveTo(tip-QPointF(3,3)*progress); path.lineTo(tip); path.lineTo(tip-QPointF(-6,6)*progress); icon.setBrush(Qt::NoBrush); icon.setPen(QPen(Qt::transparent,2,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin)); icon.drawPath(path); }
        }
        p.drawImage(QRectF(10,6,18,18),check,QRectF(check.rect())); p.setFont(font()); p.setPen(Qt::white);
        auto metrics=font(); metrics.setWeight(QFont::Normal); p.drawText(QPointF(36,6+qRound(QFontMetricsF(metrics).ascent())),text());
    }
private:
    void sync() { const bool next=isChecked(); if(target_==next && motion_.state()==QAbstractAnimation::Running) return; target_=next; motion_.stop(); if(!isVisible()) { level_=next ? 1. : 0.; update(); return; } motion_.setStartValue(level_); motion_.setEndValue(next ? 1. : 0.); motion_.start(); }
    NativeVariantAnimation motion_; qreal level_=0.; bool target_=false;
};

class NotificationSeparator final : public QWidget {
public:
    using QWidget::QWidget;
protected:
    void paintEvent(QPaintEvent*) override { const auto variant=design::active_theme_variant(); const char* colors[]={"#f1f1f1","#f1f1f1","#232e3c","#313b43"}; QPainter p(this); p.fillRect(rect(),design::colorize_theme_color(QColor(colors[int(variant)]),variant)); }
};
class NotificationTypeTitle final : public NativeSettingsRow {
public:
    NotificationTypeTitle(const QString& title,const QIcon& icon,QWidget* parent):NativeSettingsRow(title,{},icon,parent) { setFixedHeight(48); setProperty("nativeSettingsTextTop",4); setAutoDefault(false); }
    QString details;
protected:
    void paintEvent(QPaintEvent* event) override { NativeSettingsRow::paintEvent(event); QPainter p(this); const auto font=notification_font(13); p.setFont(font); p.setPen(QColor(design::active_theme().text_muted)); const auto text=QFontMetrics(font).elidedText(details,Qt::ElideRight,std::max(0,width()-82)); p.drawText(QPointF(60,26+qRound(QFontMetricsF(font).ascent())),text); }
};
} // namespace

struct NativeNotificationPreview::Impl {
    Impl(NativeNotificationPreview* owner):owner(owner),name(new NotificationServiceCheck("Name",owner)),text(new NotificationServiceCheck("Text",owner)),dino(QStringLiteral(":/native/icons/settings/dino.svg")) {}
    NativeNotificationPreview* owner; NotificationServiceCheck* name; NotificationServiceCheck* text; QSvgRenderer dino;
    QColor card=Qt::white,ink=Qt::black,wallpaper=QColor("#e6ebee"); bool dark=false;
    int cardHeight(int width) const { const auto font=notification_font(14); const qreal full=QFontMetricsF(font).horizontalAdvance("It's morning in Tokyo ")+18,hidden=QFontMetricsF(font).horizontalAdvance("You have a new message"); return 58+(std::max(full,hidden)>=width-78 ? QFontMetrics(font).height() : 0); }
    void position() { const int height=cardHeight(owner->width()-80)+78; if(owner->height()!=height) owner->setFixedHeight(height); const int left=(owner->width()-name->width()-12-text->width())/2,top=height-(58+30)/2; name->move(left,top); text->move(left+name->width()+12,top); }
};
NativeNotificationPreview::NativeNotificationPreview(bool nameShown,bool textShown,QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>(this)) {
    setObjectName("nativeNotificationPreview"); setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
    impl_->name->setObjectName("notificationPreviewName"); impl_->text->setObjectName("notificationPreviewText");
    impl_->name->setChecked(nameShown); impl_->text->setChecked(nameShown && textShown);
    connect(impl_->name,&QCheckBox::toggled,this,[this](bool on) { if(!on) { const QSignalBlocker block(impl_->text); impl_->text->setChecked(false); } update(); emit viewChanged(this->nameShown(),this->textShown()); });
    connect(impl_->text,&QCheckBox::toggled,this,[this](bool on) { if(on) { const QSignalBlocker block(impl_->name); impl_->name->setChecked(true); } update(); emit viewChanged(this->nameShown(),this->textShown()); });
    impl_->position();
}
NativeNotificationPreview::~NativeNotificationPreview()=default;
QAbstractButton* NativeNotificationPreview::nameButton() const { return impl_->name; }
QAbstractButton* NativeNotificationPreview::textButton() const { return impl_->text; }
bool NativeNotificationPreview::nameShown() const { return impl_->name->isChecked(); }
bool NativeNotificationPreview::textShown() const { return impl_->text->isChecked(); }
bool NativeNotificationPreview::artworkValid() const { return impl_->dino.isValid(); }
void NativeNotificationPreview::setView(bool name,bool text) { const bool beforeName=nameShown(),beforeText=textShown(); { const QSignalBlocker a(impl_->name),b(impl_->text); impl_->name->setChecked(name); impl_->text->setChecked(name && text); } update(); if(beforeName!=nameShown() || beforeText!=textShown()) emit viewChanged(nameShown(),textShown()); }
void NativeNotificationPreview::setPreviewColors(QColor card,QColor text,QColor wallpaper,bool dark) { impl_->card=card; impl_->ink=text; impl_->wallpaper=wallpaper; impl_->dark=dark; update(); }
QSize NativeNotificationPreview::sizeHint() const { return QSize(392,heightForWidth(392)); }
int NativeNotificationPreview::heightForWidth(int width) const { return impl_->cardHeight(width-80)+78; }
void NativeNotificationPreview::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); impl_->position(); }
void NativeNotificationPreview::paintEvent(QPaintEvent* event) {
    QPainter p(this); p.setRenderHint(QPainter::Antialiasing); desktop_assets::paint_native_wallpaper(p,QRect(0,0,width(),window()->height()),event->rect(),impl_->dark,impl_->wallpaper);
    const QRect card(40,20,std::max(1,width()-80),impl_->cardHeight(width()-80)); p.setPen(Qt::NoPen); p.setBrush(impl_->card); p.drawRoundedRect(card,8,8);
    const QRectF photo(card.x()+14,card.y()+11,36,36);
    if(nameShown()) impl_->dino.render(&p,photo);
    else { p.setRenderHint(QPainter::SmoothPixmapTransform); p.drawImage(photo,QImage(":/native/art/logo_256_no_margin.png")); }
    const auto titleFont=notification_font(14,true); auto titleMetrics=titleFont; titleMetrics.setWeight(QFont::Normal); p.setFont(titleFont); p.setPen(impl_->ink);
    const auto title=nameShown() ? QStringLiteral("Dino Rex") : QStringLiteral("Telegram Desktop");
    p.drawText(QPointF(card.x()+64,card.y()+9+qRound(QFontMetricsF(titleMetrics).ascent())),QFontMetrics(titleFont).elidedText(title,Qt::ElideRight,std::max(1,card.width()-78)));
    QTextDocument document; document.setDefaultFont(notification_font(14)); document.setDocumentMargin(0); QTextCursor cursor(&document); QTextBlockFormat block; block.setLineHeight(QFontMetrics(notification_font(14)).height(),QTextBlockFormat::FixedHeight); cursor.setBlockFormat(block); QTextCharFormat format; format.setForeground(impl_->ink); cursor.setCharFormat(format);
    if(textShown()) { cursor.insertText("It's morning in Tokyo "); const QUrl url("emoji://notification-sunglasses"); document.addResource(QTextDocument::ImageResource,url,desktop_assets::native_emoji_pixmap(QStringLiteral("\U0001f60e"),18,devicePixelRatioF()).toImage()); QTextImageFormat image; image.setName(url.toString()); image.setWidth(18); image.setHeight(18); image.setVerticalAlignment(QTextCharFormat::AlignMiddle); cursor.insertImage(image); }
    else cursor.insertText("You have a new message");
    document.setTextWidth(std::max(1,card.width()-78)); p.save(); p.translate(card.x()+64,card.y()+30); p.setClipRect(QRect(0,0,std::max(1,card.width()-78),2*QFontMetrics(notification_font(14)).height())); document.drawContents(&p); p.restore();
}

struct NativeNotificationTypeRow::Impl {
    Impl(const QString& title,const QIcon& icon,QAbstractButton* check,NativeNotificationTypeRow* owner):left(new NotificationTypeTitle(title,icon,owner)),right(new NativeSettingsRow({}, {}, {},owner)),toggle(check),separator(new NotificationSeparator(owner)) {
        right->setFixedHeight(48); right->setAutoDefault(false); right->setAccessibleName("Toggle "+title); toggle->setParent(right); toggle->setFocusPolicy(Qt::NoFocus); toggle->setAttribute(Qt::WA_TransparentForMouseEvents); toggle->setAccessibleName(title); separator->setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    NotificationTypeTitle* left; NativeSettingsRow* right; QAbstractButton* toggle; QWidget* separator;
};
NativeNotificationTypeRow::NativeNotificationTypeRow(QString title,QIcon icon,QAbstractButton* toggle,QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>(title,icon,toggle,this)) {
    setFixedHeight(48); impl_->left->setObjectName("notificationTypeDetails"); impl_->right->setObjectName("notificationTypeToggleArea");
    connect(impl_->left,&QPushButton::clicked,this,&NativeNotificationTypeRow::detailsRequested); connect(impl_->right,&QPushButton::clicked,toggle,&QAbstractButton::click); connect(toggle,&QAbstractButton::toggled,this,&NativeNotificationTypeRow::enabledChanged);
}
NativeNotificationTypeRow::~NativeNotificationTypeRow()=default;
void NativeNotificationTypeRow::setDetails(const QString& text) { impl_->left->details=text; impl_->left->update(); }
QPushButton* NativeNotificationTypeRow::detailsButton() const { return impl_->left; }
QPushButton* NativeNotificationTypeRow::toggleArea() const { return impl_->right; }
QAbstractButton* NativeNotificationTypeRow::toggleButton() const { return impl_->toggle; }
void NativeNotificationTypeRow::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); impl_->left->setGeometry(0,0,std::max(0,width()-70),48); impl_->right->setGeometry(std::max(0,width()-70),0,70,48); impl_->toggle->move((70-impl_->toggle->width())/2,(48-impl_->toggle->height())/2); impl_->separator->setGeometry(width()-71,6,1,36); impl_->separator->raise(); }
void NativeNotificationTypeRow::paintEvent(QPaintEvent* event) { QWidget::paintEvent(event); }

namespace {
class NotificationDemo final : public QWidget {
public:
    explicit NotificationDemo(QWidget* parent):QWidget(parent,Qt::Tool|Qt::FramelessWindowHint|Qt::WindowStaysOnTopHint|Qt::NoDropShadowWindowHint|Qt::WindowDoesNotAcceptFocus),opacity_(this) {
        setObjectName("notificationPositionDemo"); setFixedSize(320,80); setAttribute(Qt::WA_ShowWithoutActivating); setAttribute(Qt::WA_TransparentForMouseEvents); setAttribute(Qt::WA_OpaquePaintEvent); setFocusPolicy(Qt::NoFocus); opacity_.setDuration(150);
        connect(&opacity_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { setWindowOpacity(value.toReal()); }); connect(&opacity_,&QVariantAnimation::finished,this,[this] { if(!shown_) hide(); });
    }
    void setShown(bool on) { if(shown_==on) return; shown_=on; opacity_.stop(); const qreal current=isVisible() ? windowOpacity() : 0.; if(on) { setWindowOpacity(current); show(); } opacity_.setStartValue(current); opacity_.setEndValue(on ? 1. : 0.); opacity_.start(); }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); const auto& theme=design::active_theme(); const auto variant=design::active_theme_variant(); const int scheme=int(variant); const char* borders[]={"#f1f1f1","#f1f1f1","#17212b","#282e33"},*service[]={"#168acd","#168acd","#73b9f5","#ebebeb"},*close[]={"#c7c7c7","#c7c7c7","#55616c","#6d6d6d"}; p.fillRect(rect(),QColor(theme.surface)); const auto border=design::colorize_theme_color(QColor(borders[scheme]),variant); for(const auto& edge:{QRect(0,0,319,1),QRect(319,0,1,79),QRect(1,79,319,1),QRect(0,1,1,79)}) p.fillRect(edge,border);
        p.setRenderHint(QPainter::SmoothPixmapTransform); p.drawImage(QRect(9,9,62,62),QImage(":/native/art/logo_256_no_margin.png")); const int available=206;
        const auto name=notification_font(14,true),text=notification_font(13); auto ascentFont=name; ascentFont.setWeight(QFont::Normal); p.setFont(name); p.setPen(QColor(theme.text_primary)); p.drawText(QPoint(83,7+qRound(QFontMetricsF(ascentFont).ascent())),QFontMetrics(name).elidedText("Telegram Desktop",Qt::ElideRight,available));
        p.setFont(text); p.setPen(design::colorize_theme_color(QColor(service[scheme]),variant)); p.drawText(QPoint(83,12+QFontMetrics(name).height()+qRound(QFontMetricsF(text).ascent())),QFontMetrics(text).elidedText("This is a sample notification",Qt::ElideRight,available)); desktop_assets::native_icon("notification_close",10,design::colorize_theme_color(QColor(close[scheme]),variant)).paint(&p,QRect(299,12,10,10));
    }
private:
    NativeVariantAnimation opacity_; bool shown_=false;
};
QString notification_corner_at(QRect screen,QPoint point) {
    if(!screen.contains(point)) return {}; const int x=point.x()-screen.x(),y=point.y()-screen.y(),w=screen.width()/3,h=screen.height()/3;
    if((x>=w && x<screen.width()-w) || (y>=h && y<screen.height()-h)) return {};
    return QString(y<h ? "Top " : "Bottom ")+(x<w ? "Left" : "Right");
}
}
struct NativeNotificationPosition::Impl {
    explicit Impl(NativeNotificationPosition* owner):motion(owner) { motion.setDuration(150); QObject::connect(&motion,&QVariantAnimation::valueChanged,owner,[this,owner](const QVariant& value) { level=value.toReal(); owner->update(); }); }
    QString corner="Bottom Right",pressed,hovered; int count=3; qreal level=3.; NativeVariantAnimation motion; QImage monitor; QColor tint; int scale=0; QRect display; QVector<NotificationDemo*> demos;
    void showDemos(NativeNotificationPosition* owner,const QString& next) {
        hovered=next; owner->setCursor(next.isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
        const auto area=display.isValid() ? display : owner->screen() ? owner->screen()->availableGeometry() : QRect(0,0,1280,720);
        for(int i=0;i<5;++i) { if(!next.isEmpty() && i<count && demos.size()<=i) demos.push_back(new NotificationDemo(owner)); if(demos.size()<=i) continue;
            const bool left=next.endsWith("Left"),top=next.startsWith("Top"); if(!next.isEmpty()) demos[i]->move(left ? area.left()+6 : area.right()-320-5,top ? area.top()+7+i*87 : area.bottom()-80-6-i*87); demos[i]->setShown(!next.isEmpty() && i<count);
        }
    }
};
NativeNotificationPosition::NativeNotificationPosition(QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>(this)) { setFixedHeight(229); setFocusPolicy(Qt::StrongFocus); setMouseTracking(true); setAccessibleName("Notification position"); setAccessibleDescription(impl_->corner); }
NativeNotificationPosition::~NativeNotificationPosition()=default;
QString NativeNotificationPosition::corner() const { return impl_->corner; }
int NativeNotificationPosition::count() const { return impl_->count; }
QRect NativeNotificationPosition::screenRect() const { return QRect((width()-280)/2,10,280,160); }
void NativeNotificationPosition::setDisplayGeometry(QRect available) { impl_->display=available; if(!impl_->hovered.isEmpty()) impl_->showDemos(this,impl_->hovered); }
bool NativeNotificationPosition::artworkValid() const { return !QImage(":/native/icons/monitor.png").isNull(); }
void NativeNotificationPosition::setCorner(const QString& corner) { static const QStringList corners={"Top Left","Top Right","Bottom Left","Bottom Right"}; if(!corners.contains(corner) || corner==impl_->corner) return; impl_->corner=corner; setAccessibleDescription(corner); update(); emit cornerChanged(corner); }
void NativeNotificationPosition::setCount(int count,bool animated) { count=std::clamp(count,1,5); impl_->count=count; if(!impl_->hovered.isEmpty()) impl_->showDemos(this,impl_->hovered); impl_->motion.stop(); if(!animated || !isVisible()) { impl_->level=count; update(); return; } impl_->motion.setStartValue(impl_->level); impl_->motion.setEndValue(double(count)); impl_->motion.start(); }
void NativeNotificationPosition::mousePressEvent(QMouseEvent* event) { impl_->pressed.clear(); if(event->button()==Qt::LeftButton) { impl_->pressed=notification_corner_at(screenRect(),event->position().toPoint()); if(!impl_->pressed.isEmpty()) { setFocus(Qt::MouseFocusReason); event->accept(); return; } } QWidget::mousePressEvent(event); }
void NativeNotificationPosition::mouseReleaseEvent(QMouseEvent* event) { const auto pressed=impl_->pressed; impl_->pressed.clear(); if(event->button()==Qt::LeftButton && !pressed.isEmpty()) { const auto chosen=notification_corner_at(screenRect(),event->position().toPoint()); if(chosen==pressed) setCorner(chosen); event->accept(); return; } QWidget::mouseReleaseEvent(event); }
void NativeNotificationPosition::mouseMoveEvent(QMouseEvent* event) { impl_->showDemos(this,notification_corner_at(screenRect(),event->position().toPoint())); QWidget::mouseMoveEvent(event); }
void NativeNotificationPosition::leaveEvent(QEvent* event) { impl_->showDemos(this,{}); QWidget::leaveEvent(event); }
void NativeNotificationPosition::hideEvent(QHideEvent* event) { impl_->pressed.clear(); impl_->showDemos(this,{}); QWidget::hideEvent(event); }
void NativeNotificationPosition::keyPressEvent(QKeyEvent* event) { auto next=corner(); if(event->key()==Qt::Key_Left) next.replace("Right","Left"); else if(event->key()==Qt::Key_Right) next.replace("Left","Right"); else if(event->key()==Qt::Key_Up) next.replace("Bottom","Top"); else if(event->key()==Qt::Key_Down) next.replace("Top","Bottom"); else { QWidget::keyPressEvent(event); return; } setCorner(next); event->accept(); }
void NativeNotificationPosition::paintEvent(QPaintEvent*) {
    QPainter p(this); p.setRenderHint(QPainter::Antialiasing); const auto variant=design::active_theme_variant(); const int scheme=int(variant); const char* screen[]={"#419fd9","#419fd9","#2b5278","#009687"},*foreground[]={"#000000","#000000","#f5f5f5","#f5f5f5"}; const auto area=screenRect(); p.fillRect(area,design::colorize_theme_color(QColor(screen[scheme]),variant));
    const int scale=std::clamp(qCeil(devicePixelRatioF()),1,3); const QColor tint=design::colorize_theme_color(QColor(foreground[scheme]),variant);
    if(impl_->monitor.isNull() || impl_->scale!=scale || impl_->tint!=tint) { impl_->monitor=desktop_assets::native_mask_image("notify_monitor",scale,tint); impl_->scale=scale; impl_->tint=tint; }
    p.drawImage(QPoint((width()-300)/2,0),impl_->monitor);
    const char* text[]={"#d7d7d7","#d7d7d7","#d7d7d7","#d7d7d7"},*name[]={"#939393","#939393","#939393","#939393"};
    const auto sample=[&](int x,int y,qreal opacity) { p.save(); p.setOpacity(opacity); p.fillRect(QRect(x,y,64,16),QColor(design::active_theme().surface)); p.setPen(Qt::NoPen); p.setBrush(QColor(design::native_settings_colors().checkbox_active)); p.drawEllipse(QRect(x+2,y+2,12,12)); p.setBrush(design::colorize_theme_color(QColor(name[scheme]),variant)); p.drawRoundedRect(QRect(x+16,y+3,16,2),1,1); p.setBrush(design::colorize_theme_color(QColor(text[scheme]),variant)); for(int dy:{7,11}) p.drawRoundedRect(QRect(x+16,y+dy,42,2),1,1); p.fillRect(QRect(x+60,y+2,2,2),design::colorize_theme_color(QColor(text[scheme]),variant)); p.restore(); };
    for(const auto& corner:{QString("Top Left"),QString("Top Right"),QString("Bottom Left"),QString("Bottom Right")}) { const bool top=corner.startsWith("Top"),left=corner.endsWith("Left"),active=corner==impl_->corner; const int x=left ? area.x()+5 : area.x()+area.width()-5-64,y=top ? area.y()+5 : area.y()+area.height()-5-16; if(!active) sample(x,y,.5); else for(int i=0;i<5;++i) { const qreal opacity=std::clamp(impl_->level-i,0.,1.); if(opacity>0) sample(x,y+(top ? 1 : -1)*i*18,opacity); } }
}

class NativeNotificationCountSlider::Motion {
public:
    explicit Motion(NativeNotificationCountSlider* owner):animation(owner) { animation.setDuration(150); QObject::connect(&animation,&QVariantAnimation::valueChanged,owner,[this,owner](const QVariant& value) { active=value.toReal(); owner->update(); }); }
    NativeVariantAnimation animation; qreal active=0.;
};
NativeNotificationCountSlider::NativeNotificationCountSlider(QWidget* parent):QSlider(Qt::Horizontal,parent),motion_(std::make_unique<Motion>(this)) { setRange(1,5); setSingleStep(1); setPageStep(1); setFixedHeight(39); setFocusPolicy(Qt::StrongFocus); setAccessibleName("Notifications count"); connect(this,&QSlider::valueChanged,this,[this](int value) { motion_->animation.stop(); if(!isVisible()) { motion_->active=value-1; update(); return; } motion_->animation.setStartValue(motion_->active); motion_->animation.setEndValue(double(value-1)); motion_->animation.start(); }); }
NativeNotificationCountSlider::~NativeNotificationCountSlider()=default;
void NativeNotificationCountSlider::mousePressEvent(QMouseEvent* event) { if(event->button()==Qt::LeftButton) { setSliderDown(true); setValue(std::clamp(int(event->position().x()*5/std::max(1,width()))+1,1,5)); event->accept(); return; } QSlider::mousePressEvent(event); }
void NativeNotificationCountSlider::mouseMoveEvent(QMouseEvent* event) { if(event->buttons().testFlag(Qt::LeftButton)) { setValue(std::clamp(int(event->position().x()*5/std::max(1,width()))+1,1,5)); event->accept(); return; } QSlider::mouseMoveEvent(event); }
void NativeNotificationCountSlider::mouseReleaseEvent(QMouseEvent* event) { if(event->button()==Qt::LeftButton && isSliderDown()) { setSliderDown(false); event->accept(); return; } QSlider::mouseReleaseEvent(event); }
void NativeNotificationCountSlider::wheelEvent(QWheelEvent* event) { event->ignore(); }
void NativeNotificationCountSlider::paintEvent(QPaintEvent*) {
    QPainter p(this); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); const auto variant=design::active_theme_variant(); const int scheme=int(variant); const char* bg[]={"#f1f1f1","#f1f1f1","#232e3c","#313b43"},*active[]={"#40a7e3","#40a7e3","#5288c1","#3fc1b0"};
    const auto bar=[&](qreal index) { const qreal unit=(width()-12)/5.; const int left=int(std::floor(index*unit))+qRound(index*3); return QRectF(left,5,std::max(0,qRound((index+1)*unit)-int(std::floor(index*unit))),3); };
    const int from=std::clamp(int(std::floor(motion_->active)),0,4),to=std::min(from+1,4); const qreal progress=motion_->active-from; const auto first=bar(from),last=bar(to); const QRectF range(qRound(first.x()+(last.x()-first.x())*progress),5,qRound(first.width()+(last.width()-first.width())*progress),3);
    p.setBrush(design::colorize_theme_color(QColor(bg[scheme]),variant)); QPainterPath clip; for(int i=0;i<5;++i) { const auto rect=bar(i); p.drawRoundedRect(rect,1,1); clip.addRoundedRect(rect,1,1); } p.save(); p.setClipPath(clip); p.fillRect(range,design::colorize_theme_color(QColor(active[scheme]),variant)); p.restore();
    const auto font=notification_font(13); const QColor normal(design::active_theme().text_muted),selected(design::native_settings_colors().active_text); p.setFont(font); for(int i=0;i<5;++i) { const auto rect=bar(i); const qreal level=1.-std::clamp(std::abs(range.x()-rect.x())/std::max(1.,std::min(range.width(),rect.width())),0.,1.); p.setPen(QColor(qRound(normal.red()+(selected.red()-normal.red())*level),qRound(normal.green()+(selected.green()-normal.green())*level),qRound(normal.blue()+(selected.blue()-normal.blue())*level))); const QString label=QString::number(i+1); p.drawText(QPointF(rect.x()+int((rect.width()-qCeil(QFontMetricsF(font).horizontalAdvance(label)))/2),17+qRound(QFontMetricsF(font).ascent())),label); }
}

struct NativeTimePartInput::Impl {
    Impl(QString singular,QString plural,int maximum,int step,NativeTimePartInput* owner):singular(std::move(singular)),plural(std::move(plural)),maximum(maximum),step(step),focus(owner),spread(owner) {
        focus.setDuration(150); spread.setDuration(150); QObject::connect(&focus,&QVariantAnimation::valueChanged,owner,[this,owner](const QVariant& value) { level=value.toReal(); owner->update(); }); QObject::connect(&spread,&QVariantAnimation::valueChanged,owner,[this,owner](const QVariant& value) { widthLevel=value.toReal(); owner->update(); });
    }
    QString singular,plural; int maximum,step; bool correcting=false; qreal level=0.,widthLevel=0.; int borderStart=0; NativeVariantAnimation focus,spread; QPointer<NativeTimePartInput> previous,next;
};
NativeTimePartInput::NativeTimePartInput(QString singular,QString plural,int maximum,int wheelStep,QWidget* parent):QLineEdit(parent),impl_(std::make_unique<Impl>(std::move(singular),std::move(plural),maximum,wheelStep,this)) {
    setFixedHeight(30); setFrame(false); setFont(notification_font(14)); setInputMethodHints(Qt::ImhDigitsOnly|Qt::ImhNoPredictiveText); setAccessibleName(impl_->plural);
    setStyleSheet(QString("QLineEdit {background:transparent;border:none;border-radius:0;padding:0;font-size:14px;color:%1;}").arg(design::active_theme().peer_bubble_text));
    connect(this,&QLineEdit::textChanged,this,[this] { normalizeText(); }); setText("0");
}
NativeTimePartInput::~NativeTimePartInput()=default;
int NativeTimePartInput::value() const { return text().toInt(); }
void NativeTimePartInput::setAdjacentParts(NativeTimePartInput* previous,NativeTimePartInput* next) { impl_->previous=previous; impl_->next=next; }
void NativeTimePartInput::updateMargins() { if(property("nativeClockPart").toBool()) { setContentsMargins(0,-1,0,-1); update(); return; } const auto suffix=" "+(value()==1 ? impl_->singular : impl_->plural); const auto digits=text().isEmpty() ? QStringLiteral("0") : text(); const int left=std::max(0,(width()-fontMetrics().horizontalAdvance(digits+suffix))/2); setContentsMargins(left-2,-1,-2,-1); update(); }
void NativeTimePartInput::normalizeText() {
    if(impl_->correcting) return; const QScopedValueRollback<bool> guard(impl_->correcting,true); const auto raw=text(); const int oldCursor=cursorPosition(),maximumDigits=QString::number(impl_->maximum).size(); QString clean; int accumulated=0,limit=0; bool overflow=false; QChar forwarded;
    for(;limit<raw.size();++limit) if(raw[limit].isDigit()) { accumulated=accumulated*10+raw[limit].digitValue(); if(accumulated>impl_->maximum || clean.size()>=maximumDigits) { overflow=true; forwarded=QChar('0'+accumulated%10); break; } clean+=QChar('0'+raw[limit].digitValue()); }
    if(clean!=raw) { const QSignalBlocker block(this); setText(clean); setCursorPosition(std::min(oldCursor,int(clean.size()))); } updateMargins(); emit valueChanged(value());
    if(overflow && impl_->next && hasFocus()) { const auto next=impl_->next; next->setCursorPosition(0); if(oldCursor>limit) { next->setText(forwarded+next->text()); next->setCursorPosition(std::min(1,int(next->text().size()))); } QTimer::singleShot(0,next,[next] { if(next && next->isVisible()) next->setFocus(); }); }
}
void NativeTimePartInput::keyPressEvent(QKeyEvent* event) {
    if(!hasSelectedText() && cursorPosition()==0 && impl_->previous && (event->key()==Qt::Key_Backspace || event->key()==Qt::Key_Left)) { auto* previous=impl_->previous.data(); const int length=previous->text().size(); if(event->key()==Qt::Key_Backspace && length) previous->setText(previous->text().left(length-1)); previous->setCursorPosition(previous->text().size()); previous->setFocus(); event->accept(); return; }
    if(!hasSelectedText() && cursorPosition()==text().size() && impl_->next && event->key()==Qt::Key_Right) { impl_->next->setFocus(); impl_->next->setCursorPosition(0); event->accept(); return; } QLineEdit::keyPressEvent(event);
}
void NativeTimePartInput::wheelEvent(QWheelEvent* event) { if(text().isEmpty()) { event->ignore(); return; } const int delta=!event->angleDelta().isNull() ? event->angleDelta().y() : event->pixelDelta().y(); if(!delta) { event->ignore(); return; } const int total=impl_->maximum+1; setText(QString::number((value()+(delta>0 ? impl_->step : -impl_->step)+total)%total)); event->accept(); }
void NativeTimePartInput::paintEvent(QPaintEvent* event) {
    if(property("nativeClockPart").toBool()) { QLineEdit::paintEvent(event); return; }
    { QPainter p(this); const auto variant=design::active_theme_variant(); p.fillRect(rect(),QColor(design::active_theme().surface)); const char* borders[]={"#e0e0e0","#e0e0e0","#313c49","#6f6f6f"}; p.fillRect(QRect(0,height()-1,width(),1),design::colorize_theme_color(QColor(borders[int(variant)]),variant));
      if(impl_->level>0) { const char* colors[]={"#37a1de","#37a1de","#6396cb","#3ee2cc"}; p.save(); p.setOpacity(impl_->level); const int borderLeft=qRound(impl_->borderStart*(1.-impl_->widthLevel)),borderRight=impl_->borderStart+qRound((width()-impl_->borderStart)*impl_->widthLevel); p.fillRect(QRect(borderLeft,height()-2,std::max(0,borderRight-borderLeft),2),design::colorize_theme_color(QColor(colors[int(variant)]),variant)); p.restore(); }
      p.setFont(font()); const char* placeholder[]={"#999999","#999999","#6d7883","#818991"}; p.setPen(design::colorize_theme_color(QColor(placeholder[int(variant)]),variant)); const auto phrase=(text().isEmpty() ? QStringLiteral("0") : text())+" "+(value()==1 ? impl_->singular : impl_->plural); const int phraseWidth=fontMetrics().horizontalAdvance(phrase),left=std::max(0,(width()-phraseWidth)/2),top=(height()-fontMetrics().height())/2; if(phraseWidth<width()-left) p.drawText(QPoint(left,top+fontMetrics().ascent()),phrase);
    }
    // Source MaskedInputField draws its additional phrase before Qt's text.
    QLineEdit::paintEvent(event);
}
void NativeTimePartInput::resizeEvent(QResizeEvent* event) { QLineEdit::resizeEvent(event); updateMargins(); }
void NativeTimePartInput::focusInEvent(QFocusEvent* event) { QLineEdit::focusInEvent(event); impl_->borderStart=event->reason()==Qt::MouseFocusReason ? std::clamp(mapFromGlobal(QCursor::pos()).x(),0,width()) : width()/2; impl_->focus.stop(); impl_->focus.setStartValue(impl_->level); impl_->focus.setEndValue(1.); impl_->focus.start(); impl_->spread.stop(); impl_->spread.setStartValue(0.); impl_->spread.setEndValue(1.); impl_->spread.start(); }
void NativeTimePartInput::focusOutEvent(QFocusEvent* event) { QLineEdit::focusOutEvent(event); impl_->focus.stop(); impl_->focus.setStartValue(impl_->level); impl_->focus.setEndValue(0.); impl_->focus.start(); }

struct NativeClockInput::Impl {
    explicit Impl(NativeClockInput* owner):owner(owner),focus(owner),spread(owner),errorMotion(owner) {
        hour=new NativeTimePartInput({}, {},23,1,owner); minute=new NativeTimePartInput({}, {},59,10,owner);
        for(auto* field:{hour,minute}) { field->setProperty("nativeClockPart",true); field->setFixedHeight(28); field->setTextMargins(2,0,2,0); }
        hour->setObjectName("scheduleHour"); minute->setObjectName("scheduleMinute"); hour->setAccessibleName("Hour"); minute->setAccessibleName("Minute"); hour->setAdjacentParts(nullptr,minute); minute->setAdjacentParts(hour,nullptr);
        colon=new QLabel(":",owner); colon->setFont(notification_font(14)); colon->setAlignment(Qt::AlignHCenter|Qt::AlignVCenter); colon->setAttribute(Qt::WA_TransparentForMouseEvents);
        for(auto* animation:{&focus,&spread,&errorMotion}) animation->setDuration(150);
        QObject::connect(&focus,&QVariantAnimation::valueChanged,owner,[this](const QVariant& v) { level=v.toReal(); this->owner->update(); });
        QObject::connect(&spread,&QVariantAnimation::valueChanged,owner,[this](const QVariant& v) { widthLevel=v.toReal(); this->owner->update(); });
        QObject::connect(&errorMotion,&QVariantAnimation::valueChanged,owner,[this](const QVariant& v) { errorLevel=v.toReal(); this->owner->update(); });
        const auto changed=[this] { const auto next=this->owner->value(); if(next==previous) return; previous=next; if(error) { error=false; errorMotion.stop(); errorMotion.setStartValue(errorLevel); errorMotion.setEndValue(0.); errorMotion.start(); } emit this->owner->valueChanged(next); };
        QObject::connect(hour,&NativeTimePartInput::valueChanged,owner,changed); QObject::connect(minute,&NativeTimePartInput::valueChanged,owner,changed);
        QObject::connect(hour,&QLineEdit::returnPressed,owner,[this] { if(!hour->text().isEmpty()) QTimer::singleShot(0,minute,[field=QPointer<NativeTimePartInput>(minute)] { if(field && field->isVisible()) field->setFocus(); }); });
        QObject::connect(minute,&QLineEdit::returnPressed,owner,[this] { if(minute->text().isEmpty()) return; if(hour->text().isEmpty()) hour->setFocus(); else emit this->owner->submitted(); });
    }
    void focused(bool value,QWidget* field,QFocusEvent* event) {
        if(value) { borderStart=event->reason()==Qt::MouseFocusReason ? std::clamp(owner->mapFromGlobal(QCursor::pos()).x(),0,owner->width()) : field->x()+field->width()/2; spread.stop(); spread.setStartValue(0.); spread.setEndValue(1.); spread.start(); }
        focus.stop(); focus.setStartValue(level); focus.setEndValue(value ? 1. : 0.); focus.start();
    }
    NativeClockInput* owner; NativeTimePartInput* hour=nullptr; NativeTimePartInput* minute=nullptr; QLabel* colon=nullptr;
    NativeVariantAnimation focus,spread,errorMotion; qreal level=0.,widthLevel=1.,errorLevel=0.; bool error=false; int borderStart=0; QTime previous;
};
NativeClockInput::NativeClockInput(QTime initial,QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>(this)) {
    setFixedHeight(30); setMinimumWidth(72); setStyleSheet("background:transparent;"); setMouseTracking(true); setAccessibleName("Time");
    impl_->hour->setText(initial.isValid() ? QString::number(initial.hour()) : QString()); impl_->minute->setText(initial.isValid() ? QString("%1").arg(initial.minute(),2,10,QChar('0')) : QString()); impl_->previous=value(); impl_->hour->installEventFilter(this); impl_->minute->installEventFilter(this); refreshNativePalette();
}
NativeClockInput::~NativeClockInput()=default;
QTime NativeClockInput::value() const { return QTime(impl_->hour->value(),impl_->minute->value()); }
NativeTimePartInput* NativeClockInput::hours() const { return impl_->hour; }
NativeTimePartInput* NativeClockInput::minutes() const { return impl_->minute; }
bool NativeClockInput::errorShown() const { return impl_->error; }
void NativeClockInput::focusFast() { auto* field=impl_->hour->text().isEmpty() ? impl_->hour : impl_->minute; field->setFocus(); impl_->focus.stop(); impl_->spread.stop(); impl_->level=impl_->widthLevel=1.; update(); }
void NativeClockInput::showError() { if(!impl_->error) { impl_->error=true; impl_->errorMotion.stop(); impl_->errorMotion.setStartValue(impl_->errorLevel); impl_->errorMotion.setEndValue(1.); impl_->errorMotion.start(); } focusFast(); }
void NativeClockInput::refreshNativePalette() {
    const auto ink=native_theme_color("windowFg",QColor(design::active_theme().text_primary)).name();
    const auto style=QString("QLineEdit {background:transparent;border:none;border-radius:0;padding:0;font-size:14px;color:%1;}").arg(ink);
    impl_->hour->setStyleSheet(style); impl_->minute->setStyleSheet(style); impl_->colon->setStyleSheet(QString("background:transparent;color:%1;font-size:14px;").arg(ink)); update();
}
void NativeClockInput::paintEvent(QPaintEvent*) {
    QPainter p(this); p.fillRect(QRect(0,29,width(),1),native_theme_color("inputBorderFg",QColor("#e0e0e0")));
    if(impl_->level<=0. && impl_->errorLevel<=0.) return;
    const auto normal=native_theme_color("activeLineFg",QColor("#37a1de")),error=native_theme_color("activeLineFgError",QColor("#e48383")); const auto amount=impl_->errorLevel;
    const auto ink=QColor::fromRgbF(normal.redF()+(error.redF()-normal.redF())*amount,normal.greenF()+(error.greenF()-normal.greenF())*amount,normal.blueF()+(error.blueF()-normal.blueF())*amount);
    const int left=qRound(impl_->borderStart*(1.-impl_->widthLevel)),right=impl_->borderStart+qRound((width()-impl_->borderStart)*impl_->widthLevel); p.setOpacity(std::max(impl_->level,impl_->errorLevel)); p.fillRect(QRect(left,28,std::max(0,right-left),2),ink);
}
void NativeClockInput::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event); const QFontMetrics font(notification_font(14)); const int part=font.horizontalAdvance("23")+6,separator=font.horizontalAdvance(':')+4,full=2*(part-2)+separator,left=(width()-full)/2;
    impl_->hour->setGeometry(left,0,part,28); impl_->colon->setGeometry(left+part-2,0,separator,28); impl_->minute->setGeometry(left+part-2+separator,0,part,28);
}
bool NativeClockInput::eventFilter(QObject* watched,QEvent* event) {
    if(!impl_) return QWidget::eventFilter(watched,event);
    if((watched==impl_->hour || watched==impl_->minute) && (event->type()==QEvent::FocusIn || event->type()==QEvent::FocusOut)) impl_->focused(event->type()==QEvent::FocusIn,static_cast<QWidget*>(watched),static_cast<QFocusEvent*>(event));
    return QWidget::eventFilter(watched,event);
}
void NativeClockInput::mousePressEvent(QMouseEvent* event) { if(impl_->colon->geometry().contains(event->position().toPoint())) { (impl_->hour->text().size()>1 ? impl_->minute : impl_->hour)->setFocus(); event->accept(); } else QWidget::mousePressEvent(event); }

namespace {
QRect calendar_rtl_rect(const QWidget* widget,QRect rect) { if(widget->layoutDirection()==Qt::RightToLeft) rect.moveLeft(widget->width()-rect.right()-1); return rect; }
class CalendarArrow final : public QAbstractButton {
public:
    CalendarArrow(bool previous,QWidget* parent):QAbstractButton(parent),previous_(previous),ripple_(this) {
        setFixedSize(48,48); setFocusPolicy(Qt::NoFocus); setStyleSheet("background:transparent;"); setAccessibleName(previous ? "Previous month" : "Next month");
        hold_.setSingleShot(true); hold_.setInterval(2000); tip_.setSingleShot(true); tip_.setInterval(1000);
        QObject::connect(&hold_,&QTimer::timeout,this,[this] { if(allowed_ && isDown() && jump) jump(); });
        QObject::connect(&tip_,&QTimer::timeout,this,[this] { if(allowed_ && underMouse()) QToolTip::showText(QCursor::pos(),previous_ ? "Press and hold to jump to the start." : "Press and hold to jump to the end.",this); });
    }
    void setAllowed(bool allowed) { allowed_=allowed; setCursor(allowed ? Qt::PointingHandCursor : Qt::ArrowCursor); setProperty("calendarAllowed",allowed); if(!allowed) { setDown(false); hold_.stop(); tip_.stop(); ripple_.clear(); } update(); }
    std::function<void()> jump;
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing); p.save(); QPainterPath clip; clip.addEllipse(QRectF(2,2,44,44)); p.setClipPath(clip); ripple_.paint(p,native_theme_color(allowed_ ? "windowBgRipple" : "boxBg",QColor(design::active_theme().surface))); p.restore();
        const int scale=std::clamp(int(std::ceil(devicePixelRatioF())),1,3); auto image=desktop_assets::native_mask_image("calendar_down",scale,native_theme_color(allowed_ ? "boxTitleFg" : "menuIconFg",QColor(design::active_theme().text_primary))); if(previous_) image=image.flipped(Qt::Vertical); image.setDevicePixelRatio(scale); p.drawImage(QPointF(16,16),image);
    }
    void mousePressEvent(QMouseEvent* event) override { if(!allowed_) { event->accept(); return; } if(event->button()==Qt::LeftButton) { tip_.stop(); QToolTip::hideText(); ripple_.start(event->position(),QRectF(2,2,44,44)); hold_.start(); } QAbstractButton::mousePressEvent(event); }
    void mouseReleaseEvent(QMouseEvent* event) override { hold_.stop(); ripple_.stop(); if(!allowed_) { setDown(false); event->accept(); return; } QAbstractButton::mouseReleaseEvent(event); }
    void enterEvent(QEnterEvent* event) override { QAbstractButton::enterEvent(event); if(allowed_) tip_.start(); }
    void leaveEvent(QEvent* event) override { tip_.stop(); QToolTip::hideText(); QAbstractButton::leaveEvent(event); }
    void hideEvent(QHideEvent* event) override { hold_.stop(); tip_.stop(); setDown(false); ripple_.clear(); QAbstractButton::hideEvent(event); }
private:
    bool previous_,allowed_=true; NativeRippleAnimation ripple_; QTimer hold_,tip_;
};
class CalendarHeading final : public QAbstractButton {
public:
    explicit CalendarHeading(QWidget* parent):QAbstractButton(parent) { setFixedHeight(88); setFocusPolicy(Qt::NoFocus); setCursor(Qt::PointingHandCursor); setStyleSheet("background:transparent;"); setAccessibleName("Choose month and year"); }
    QDate month; int firstDay=1,cellWidth=48;
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.fillRect(rect(),native_theme_color("boxBg",QColor(design::active_theme().surface))); const QLocale english(QLocale::English,QLocale::UnitedStates); const auto days=notification_font(13),title=notification_font(16,true); const int textLeft=14+(cellWidth-QFontMetrics(days).horizontalAdvance(english.dayName(1,QLocale::ShortFormat)))/2;
        p.setRenderHint(QPainter::Antialiasing); const auto triangle=calendar_rtl_rect(this,QRect(textLeft,21,6,6)); QPainterPath path; if(layoutDirection()==Qt::RightToLeft) { path.moveTo(triangle.right(),triangle.top()); path.lineTo(triangle.left(),triangle.center().y()); path.lineTo(triangle.right(),triangle.bottom()); } else { path.moveTo(triangle.left(),triangle.top()); path.lineTo(triangle.right(),triangle.center().y()); path.lineTo(triangle.left(),triangle.bottom()); } path.closeSubpath(); p.fillPath(path,native_theme_color("windowSubTextFg",QColor(design::active_theme().text_muted)));
        p.setFont(title); p.setPen(native_theme_color("boxTitleFg",QColor(design::active_theme().text_primary))); const auto text=english.monthName(month.month())+" "+QString::number(month.year()); const auto textRect=calendar_rtl_rect(this,QRect(textLeft+12,0,QFontMetrics(title).horizontalAdvance(text),48)); p.drawText(textRect,Qt::AlignVCenter|Qt::AlignLeft,text);
        p.setFont(days); p.setPen(native_theme_color("boxTitleAdditionalFg",QColor(design::active_theme().text_muted))); for(int column=0;column<7;++column) p.drawText(calendar_rtl_rect(this,QRect(14+cellWidth*column,48,cellWidth,40)),Qt::AlignCenter,english.dayName((firstDay+column-1)%7+1,QLocale::ShortFormat));
    }
};
class CalendarDays final : public QWidget {
public:
    explicit CalendarDays(QWidget* parent=nullptr):QWidget(parent),ripple_(this) { setMouseTracking(true); setFocusPolicy(Qt::NoFocus); setStyleSheet("background:transparent;"); setObjectName("calendarDays"); }
    QDate first,minimum,maximum,month,highlighted; int rows=6,cellWidth=48,cellHeight=40,cellInner=34; std::function<void(QDate)> chosen;
    QDate dateAt(QPoint point) const { const int x=layoutDirection()==Qt::RightToLeft ? width()-1-point.x() : point.x(); if(x<14 || x>=14+7*cellWidth || point.y()<0 || point.y()>=rows*cellHeight) return {}; return first.addDays((point.y()/cellHeight)*7+(x-14)/cellWidth); }
    bool allowed(QDate date) const { return date.isValid() && date>=minimum && date<=maximum; }
    QRect cell(QDate date) const { const int offset=int(first.daysTo(date)); if(offset<0 || offset>=rows*7) return {}; return calendar_rtl_rect(this,QRect(14+(offset%7)*cellWidth,(offset/7)*cellHeight,cellWidth,cellHeight)); }
protected:
    void paintEvent(QPaintEvent* event) override {
        QPainter p(this); p.fillRect(event->rect(),native_theme_color("boxBg",QColor(design::active_theme().surface))); p.setFont(notification_font(13)); p.setRenderHint(QPainter::Antialiasing);
        const int from=std::max(0,event->rect().top()/cellHeight),to=std::min(rows,event->rect().bottom()/cellHeight+1);
        for(int row=from;row<to;++row) for(int column=0;column<7;++column) {
            const auto date=first.addDays(row*7+column); const auto rect=cell(date); const QRect circle(rect.x()+(cellWidth-cellInner)/2,rect.y()+(cellHeight-cellInner)/2,cellInner,cellInner); const bool muted=date.month()!=month.month() || date.year()!=month.year(),selected=date==highlighted;
            if(selected) { p.setPen(Qt::NoPen); p.setBrush(native_theme_color(muted ? "windowBgOver" : "dialogsBgActive",QColor(design::active_theme().primary))); p.drawEllipse(circle); p.setBrush(Qt::NoBrush); }
            if(date==rippleDate_) { p.save(); QPainterPath clip; clip.addEllipse(circle); p.setClipPath(clip); ripple_.paint(p,native_theme_color(selected && !muted ? "dialogsRippleBgActive" : "windowBgOver",QColor(design::active_theme().surface_muted))); p.restore(); }
            p.setPen(native_theme_color(selected && !muted ? "dialogsNameFgActive" : muted || !allowed(date) ? "windowSubTextFg" : "boxTextFg",selected && !muted ? QColor(Qt::white) : QColor(design::active_theme().text_primary))); p.drawText(rect,Qt::AlignCenter,QString::number(date.day()));
        }
    }
    void mouseMoveEvent(QMouseEvent* event) override { setCursor(allowed(dateAt(event->position().toPoint())) ? Qt::PointingHandCursor : Qt::ArrowCursor); QWidget::mouseMoveEvent(event); }
    void mousePressEvent(QMouseEvent* event) override { if(event->button()!=Qt::LeftButton) { event->ignore(); return; } pressed_=dateAt(event->position().toPoint()); if(!allowed(pressed_)) { pressed_={}; event->accept(); return; } rippleDate_=pressed_; const auto rect=cell(pressed_); ripple_.start(event->position(),QRectF(rect.x()+(cellWidth-cellInner)/2,rect.y()+(cellHeight-cellInner)/2,cellInner,cellInner)); event->accept(); }
    void mouseReleaseEvent(QMouseEvent* event) override { const auto date=dateAt(event->position().toPoint()); const bool activate=event->button()==Qt::LeftButton && date==pressed_ && allowed(date); pressed_={}; ripple_.stop(); event->accept(); const auto callback=chosen; if(activate && callback) callback(date); }
private:
    QDate pressed_,rippleDate_; NativeRippleAnimation ripple_;
};
class CalendarScroll final : public QScrollArea {
public:
    explicit CalendarScroll(QWidget* parent):QScrollArea(parent) {
        overlay_=new QScrollBar(Qt::Vertical,this);
        setObjectName("calendarScroll"); setFrameShape(QFrame::NoFrame); setWidgetResizable(true); setFocusPolicy(Qt::NoFocus); viewport()->setFocusPolicy(Qt::NoFocus); setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff); verticalScrollBar()->setSingleStep(40); overlay_->setObjectName("calendarScrollOverlay"); overlay_->setFocusPolicy(Qt::NoFocus); overlay_->hide(); timer_.setSingleShot(true); timer_.setInterval(1000);
        QObject::connect(&timer_,&QTimer::timeout,this,[this] { if(!underMouse() && !overlay_->isSliderDown()) overlay_->hide(); });
        QObject::connect(verticalScrollBar(),&QScrollBar::rangeChanged,this,[this] { sync(); }); QObject::connect(verticalScrollBar(),&QScrollBar::valueChanged,this,[this] { sync(); timer_.start(); if(overlay_->maximum()>0) overlay_->show(); }); QObject::connect(overlay_,&QScrollBar::valueChanged,verticalScrollBar(),&QScrollBar::setValue);
    }
    void setCellStep(int value) { step_=value; verticalScrollBar()->setSingleStep(value); sync(); }
protected:
    void resizeEvent(QResizeEvent* event) override { QScrollArea::resizeEvent(event); sync(); }
    void changeEvent(QEvent* event) override { QScrollArea::changeEvent(event); if(overlay_ && (event->type()==QEvent::StyleChange || event->type()==QEvent::PaletteChange)) sync(); }
    void enterEvent(QEnterEvent* event) override { QScrollArea::enterEvent(event); sync(); if(overlay_->maximum()>0) overlay_->show(); }
    void leaveEvent(QEvent* event) override { QScrollArea::leaveEvent(event); timer_.start(); }
private:
    void sync() {
        { const QSignalBlocker block(overlay_); overlay_->setRange(verticalScrollBar()->minimum(),verticalScrollBar()->maximum()); overlay_->setPageStep(verticalScrollBar()->pageStep()); overlay_->setSingleStep(step_); overlay_->setValue(verticalScrollBar()->value()); }
        const auto rgb=design::is_dark_theme() ? QString("255,255,255") : QString("0,0,0"); const auto style=QString("QScrollBar:vertical {background:rgba(%1,20);border:none;width:8px;margin:0 3px;} QScrollBar::handle:vertical {background:rgba(%1,83);border-radius:1px;min-height:28px;} QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical {height:0;} QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical {background:transparent;}").arg(rgb); if(overlay_->styleSheet()!=style) overlay_->setStyleSheet(style); overlay_->setGeometry(width()-8,0,8,height()); overlay_->raise(); if(!overlay_->maximum()) overlay_->hide();
    }
    QScrollBar* overlay_=nullptr; QTimer timer_; int step_=40;
};
} // namespace

struct NativeCalendarView::Impl {
    Impl(NativeCalendarView* owner,QDate highlighted,QDate minimum,QDate maximum,bool exportStyle):owner(owner),minimum(minimum),maximum(maximum),firstDay(int(QLocale().firstDayOfWeek())) {
        cellWidth=exportStyle ? 42 : 48; cellHeight=exportStyle ? 38 : 40; cellInner=exportStyle ? 32 : 34; viewWidth=exportStyle ? 320 : 364;
        heading=new CalendarHeading(owner); heading->firstDay=firstDay; heading->cellWidth=cellWidth; heading->setObjectName("calendarMonthTitle"); previous=new CalendarArrow(true,owner); previous->setObjectName("calendarPrevious"); next=new CalendarArrow(false,owner); next->setObjectName("calendarNext"); scroll=new CalendarScroll(owner); days=new CalendarDays(); days->cellWidth=cellWidth; days->cellHeight=cellHeight; days->cellInner=cellInner; scroll->setCellStep(cellHeight); days->minimum=minimum; days->maximum=maximum; days->highlighted=highlighted; scroll->setWidget(days);
        QObject::connect(heading,&QAbstractButton::clicked,owner,[this] { emit this->owner->monthYearRequested(month); }); QObject::connect(previous,&QAbstractButton::clicked,owner,[this] { if(this->minimum<month) this->owner->showMonth(month.addMonths(-1)); }); QObject::connect(next,&QAbstractButton::clicked,owner,[this] { if(this->maximum>=month.addMonths(1)) this->owner->showMonth(month.addMonths(1)); }); previous->jump=[this] { this->owner->showMonth(this->minimum); }; next->jump=[this] { this->owner->showMonth(this->maximum); }; days->chosen=[this](QDate date) { emit this->owner->dateChosen(date); };
        QObject::connect(scroll->verticalScrollBar(),&QScrollBar::valueChanged,owner,[this] { if(!watch) return; const auto point=scroll->viewport()->rect().center(); const auto date=days->first.addDays(((point.y()+scroll->verticalScrollBar()->value())/cellHeight)*7+3); const QDate shown(date.year(),date.month(),1); if(shown==month) return; const auto wasFirst=days->first; const int wasTop=scroll->verticalScrollBar()->value(); watch=false; applyMonth(shown); scroll->verticalScrollBar()->setValue(wasTop+int(days->first.daysTo(wasFirst)/7)*cellHeight); watch=true; });
    }
    QDate week(QDate date) const { return date.addDays(-(date.dayOfWeek()-firstDay+7)%7); }
    void applyMonth(QDate value) {
        month=QDate(value.year(),value.month(),1); heading->month=month; heading->update(); days->month=month;
        const auto firstMonth=minimum<month ? QDate(minimum.year(),minimum.month(),1) : month; days->first=week(firstMonth); const int shift=int(days->first.daysTo(month));
        days->rows=maximum<month.addMonths(1) ? (shift+month.daysInMonth()+6)/7 : int(days->first.daysTo(week(QDate(maximum.year(),maximum.month(),1).addMonths(1)))/7);
        days->rows=std::max(1,days->rows); days->setProperty("calendarFirstDate",days->first); days->setFixedSize(viewWidth,days->rows*cellHeight); days->update(); previous->setAllowed(minimum<month); next->setAllowed(maximum>=month.addMonths(1));
    }
    void layout() {
        heading->setGeometry(0,0,owner->width(),88); scroll->setGeometry(0,88,owner->width(),6*cellHeight); const auto english=QLocale(QLocale::English,QLocale::UnitedStates); const int dayWidth=QFontMetrics(notification_font(13)).horizontalAdvance(english.dayName(7,QLocale::ShortFormat)); const int right=owner->width()-(14+cellWidth*6+(cellWidth-dayWidth)/2+dayWidth),shift=16;
        next->setGeometry(calendar_rtl_rect(owner,QRect(owner->width()-(right-shift)-48,0,48,48))); previous->setGeometry(calendar_rtl_rect(owner,QRect(owner->width()-(right-shift)-96,0,48,48))); heading->lower(); previous->raise(); next->raise();
    }
    NativeCalendarView* owner; QDate minimum,maximum,month; int firstDay; int cellWidth=48,cellHeight=40,cellInner=34,viewWidth=364; bool watch=false; CalendarHeading* heading; CalendarArrow* previous; CalendarArrow* next; CalendarScroll* scroll; CalendarDays* days;
};
NativeCalendarView::NativeCalendarView(QDate month,QDate highlighted,QDate minimum,QDate maximum,QWidget* parent,bool exportStyle):QWidget(parent) {
    if(!minimum.isValid()) minimum=QDate(2013,1,1); if(!maximum.isValid()) maximum=QDate::currentDate().addDays(365); if(maximum<minimum) maximum=minimum; if(!month.isValid()) month=minimum;
    setObjectName("nativeCalendarView"); if(exportStyle) setFixedSize(320,316); else setFixedSize(364,328); setFocusPolicy(Qt::StrongFocus); setStyleSheet("background:transparent;"); impl_=std::make_unique<Impl>(this,highlighted,minimum,maximum,exportStyle); showMonth(month);
}
NativeCalendarView::~NativeCalendarView()=default;
QDate NativeCalendarView::month() const { return impl_->month; }
QDate NativeCalendarView::minimum() const { return impl_->minimum; }
QDate NativeCalendarView::maximum() const { return impl_->maximum; }
QScrollBar* NativeCalendarView::scrollBar() const { return impl_->scroll->verticalScrollBar(); }
QWidget* NativeCalendarView::daysWidget() const { return impl_->days; }
void NativeCalendarView::showMonth(QDate month) { if(!month.isValid()) return; impl_->watch=false; impl_->applyMonth(month); impl_->layout(); impl_->scroll->verticalScrollBar()->setValue(int(impl_->days->first.daysTo(impl_->week(impl_->month))/7)*impl_->cellHeight); impl_->watch=true; }
void NativeCalendarView::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    // The hidden scroll area has no range yet. Restore the requested month
    // after its first visible layout instead of losing the initial anchor.
    QTimer::singleShot(0,this,[this] { if(isVisible()) showMonth(impl_->month); });
}
void NativeCalendarView::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); if(impl_) impl_->layout(); }
void NativeCalendarView::changeEvent(QEvent* event) { QWidget::changeEvent(event); if(impl_ && event->type()==QEvent::LayoutDirectionChange) { impl_->layout(); impl_->days->update(); impl_->heading->update(); } }
void NativeCalendarView::keyPressEvent(QKeyEvent* event) {
    if(event->key()==Qt::Key_Home) showMonth(minimum()); else if(event->key()==Qt::Key_End) showMonth(maximum()); else if(event->key()==Qt::Key_Left || event->key()==Qt::Key_Up || event->key()==Qt::Key_PageUp) { if(minimum()<month()) showMonth(month().addMonths(-1)); } else if(event->key()==Qt::Key_Right || event->key()==Qt::Key_Down || event->key()==Qt::Key_PageDown) { if(maximum()>=month().addMonths(1)) showMonth(month().addMonths(1)); } else { QWidget::keyPressEvent(event); return; } event->accept();
}

// Pinned chat_style.cpp ColorIndexToPaletteIndex and four original palettes.
QVector<NativePeerColorChoice> native_peer_name_colors() {
    static const char* colors[4][8]={
        {"#c03d33","#4fad2d","#d09306","#168acd","#8544d6","#cd4073","#2996ad","#ce671b"},
        {"#c03d33","#4fad2d","#d09306","#168acd","#8544d6","#cd4073","#2996ad","#ce671b"},
        {"#fb6169","#85de85","#f3bc5c","#65bdf3","#b48bf2","#ff5694","#62d4e3","#faa357"},
        {"#ec7577","#86d67f","#e4c054","#68c7f3","#b383f3","#e16794","#57c9e0","#efb05d"}
    };
    constexpr int mapping[]={0,7,4,1,6,3,5};
    const auto variant=design::active_theme_variant(); QVector<NativePeerColorChoice> result; const char* names[]={"Red","Orange","Violet","Green","Cyan","Blue","Pink"};
    for(int i=0;i<7;++i) { const QColor ink=design::colorize_theme_color(QColor(colors[int(variant)][mapping[i]]),variant); auto bg=ink; bg.setAlpha(30); result.push_back({QString::number(i),{ink},ink,bg,{},QString::fromLatin1(names[i])}); }
    return result;
}

namespace {
QFont peer_color_font(int size,bool semibold=false) { QFont result("Open Sans"); result.setPixelSize(size); result.setWeight(semibold ? QFont::DemiBold : QFont::Normal); return result; }
int peer_color_ascent(const QFont& shaped) { auto normal=shaped; normal.setStyleName({}); normal.setWeight(QFont::Normal); return qRound(QFontMetricsF(normal).ascent()); }
void paint_peer_color_circle(QPainter& painter,QRectF rect,const QVector<QColor>& palette) {
    if(palette.isEmpty()) return;
    const auto originalCenter=rect.center(); const auto originalWidth=rect.width();
    painter.save(); painter.setPen(Qt::NoPen);
    if(palette.size()>=2) { const QPointF center=rect.center(); painter.translate(center); painter.rotate(-45); rect.translate(-center); painter.setClipRect(QRectF(-rect.width(),0,3*rect.width(),rect.height())); painter.setBrush(palette[1]); painter.drawEllipse(rect); painter.setClipRect(QRectF(-rect.width(),-rect.height(),3*rect.width(),rect.height())); }
    painter.setBrush(palette[0]); painter.drawEllipse(rect); painter.restore();
    if(palette.size()>=3) { painter.save(); painter.setPen(Qt::NoPen); painter.setBrush(palette[2]); const qreal side=originalWidth*.3; const QPointF center=originalCenter; painter.drawRoundedRect(QRectF(center.x()-side/2,center.y()-side/2,side,side),originalWidth*.1,originalWidth*.1); painter.restore(); }
}
class PeerColorHitButton final : public QAbstractButton {
public:
    PeerColorHitButton(QString label,QWidget* parent):QAbstractButton(parent) { setText(label); setAccessibleName(label); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::StrongFocus); }
protected:
    void paintEvent(QPaintEvent*) override {}
};
class PeerColorSwatch final : public QAbstractButton {
public:
    PeerColorSwatch(NativePeerColorChoice choice,QWidget* parent):QAbstractButton(parent),choice_(std::move(choice)),motion_(this) {
        setObjectName("peerColorSwatch"); setProperty("peerColorId",choice_.id); setAccessibleName(choice_.label.isEmpty() ? "Color" : choice_.label); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::StrongFocus);
        motion_.setObjectName("nativePeerColorSelection"); motion_.setDuration(150); motion_.setEasingCurve(QEasingCurve::Linear);
        connect(&motion_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { level_=value.toReal(); update(); });
    }
    void select(bool selected,bool instant=false) { if(selected_==selected && !instant) return; selected_=selected; motion_.stop(); if(instant || !isVisible()) { level_=selected ? 1. : 0.; update(); } else { motion_.setStartValue(level_); motion_.setEndValue(selected ? 1. : 0.); motion_.start(); } }
protected:
    void paintEvent(QPaintEvent*) override { QPainter painter(this); painter.setRenderHint(QPainter::Antialiasing); if(!isEnabled()) painter.setOpacity(.5); paint_peer_color_circle(painter,QRectF(rect()),choice_.palette); if(level_>0.) { painter.setPen(QPen(QColor(design::active_theme().surface),2*level_)); painter.setBrush(Qt::NoBrush); painter.drawEllipse(QRectF(rect()).adjusted(3,3,-3,-3)); } }
    void hideEvent(QHideEvent* event) override { motion_.stop(); level_=selected_ ? 1. : 0.; QAbstractButton::hideEvent(event); }
private:
    NativePeerColorChoice choice_; NativeVariantAnimation motion_; qreal level_=0.; bool selected_=false;
};
}

NativePeerColorRow::NativePeerColorRow(QIcon icon,QWidget* parent):NativeSettingsRow("Your name color",{},std::move(icon),parent) { setProperty("nativeSettingsRightPadding",48); setObjectName("accountInformationColor"); }
void NativePeerColorRow::setSample(QString name,NativePeerColorChoice nameColor,NativePeerColorChoice profileColor) { peer_name_=std::move(name); name_color_=std::move(nameColor); profile_color_=std::move(profileColor); update(); }
void NativePeerColorRow::paintEvent(QPaintEvent* event) {
    NativeSettingsRow::paintEvent(event); QPainter painter(this); painter.setRenderHint(QPainter::Antialiasing);
    const auto labelFont=peer_color_font(14); const auto badgeFont=peer_color_font(10,true); const int badgeWidth=qCeil(QFontMetricsF(badgeFont).horizontalAdvance("NEW"))+8;
    auto badgeNormal=badgeFont; badgeNormal.setWeight(QFont::Normal); const int badgeHeight=qRound(QFontMetricsF(badgeNormal).height())+2;
    const int badgeLeft=60+qRound(QFontMetricsF(labelFont).horizontalAdvance(text()))+qRound(QFontMetricsF(labelFont).horizontalAdvance(QStringLiteral(" ")));
    const int badgeTop=10+peer_color_ascent(labelFont)-peer_color_ascent(badgeFont)-1;
    if(width()-badgeLeft-48>=badgeWidth) { const QRect badge(badgeLeft,badgeTop,badgeWidth,badgeHeight); painter.setPen(Qt::NoPen); painter.setBrush(QColor(design::native_settings_colors().checkbox_active)); painter.drawRoundedRect(badge,4,4); painter.setFont(badgeFont); painter.setPen(Qt::white); painter.drawText(QPointF(badgeLeft+4,badgeTop+1+peer_color_ascent(badgeFont)),"NEW"); }
    const auto sampleFont=peer_color_font(13,true); auto normal=sampleFont; normal.setWeight(QFont::Normal);
    const bool profile=!profile_color_.palette.isEmpty(); const bool hasColor=!name_color_.id.isEmpty() && name_color_.id!="0";
    if(profile) {
        const int right=14; const QRectF nameCircle(width()-right-20,(height()-20)/2.,20,20); const QRectF profileCircle=nameCircle.translated(hasColor ? -16 : 0,0); paint_peer_color_circle(painter,profileCircle,profile_color_.palette);
        if(hasColor) { painter.save(); QPainterPath clip; clip.addEllipse(nameCircle); QPainterPath cut; cut.addEllipse(nameCircle.translated(-13,0)); painter.setClipPath(clip.subtracted(cut)); paint_peer_color_circle(painter,nameCircle,name_color_.palette); painter.restore(); }
    } else if(name_color_.name.isValid()) {
        const int available=std::max(0,width()-60-48+20-qRound(QFontMetricsF(labelFont).horizontalAdvance(text()))-23);
        const int pillHeight=qRound(QFontMetricsF(normal).height())+4; const int pillWidth=std::min(qCeil(QFontMetricsF(sampleFont).horizontalAdvance(peer_name_))+16,available);
        if(pillWidth>16) { const QRect pill(width()-14-pillWidth,(height()-pillHeight)/2,pillWidth,pillHeight); painter.setPen(Qt::NoPen); painter.setBrush(name_color_.background); painter.drawRoundedRect(pill,pillHeight/2.,pillHeight/2.); painter.setFont(sampleFont); painter.setPen(name_color_.name); painter.drawText(QPointF(pill.left()+8,pill.top()+2+peer_color_ascent(sampleFont)),QFontMetrics(sampleFont).elidedText(peer_name_,Qt::ElideRight,pillWidth-16)); }
    }
}

namespace {
void paint_peer_profile_background(QPainter& painter,const QRect& rect,const NativePeerColorChoice& color,const QColor& fallback,int heightLimit=0) {
    if(color.profileBackground.isEmpty()) painter.fillRect(rect,fallback);
    else if(color.profileBackground.size()==1) painter.fillRect(rect,color.profileBackground.front());
    else { const int fullHeight=heightLimit>0?heightLimit:rect.height();const int top=(rect.height()-fullHeight)/2;QRadialGradient gradient(QPointF(rect.width()/2,fullHeight/2-30+top),fullHeight/2); gradient.setColorAt(0.,color.profileBackground[1]); gradient.setColorAt(1.,color.profileBackground[0]); painter.fillRect(rect,gradient); }
}
}
NativePeerColorBackground::NativePeerColorBackground(QWidget* parent):QWidget(parent) {}
void NativePeerColorBackground::setProfileColor(NativePeerColorChoice color) { color_=std::move(color); update(); }
void NativePeerColorBackground::setProfileHeightLimit(int height) { profile_height_limit_=std::max(0,height); update(); }
void NativePeerColorBackground::paintEvent(QPaintEvent*) { QPainter painter(this); paint_peer_profile_background(painter,rect(),color_,QColor(design::native_settings_colors().divider),profile_height_limit_); }

NativePeerColorCover::NativePeerColorCover(QWidget* parent):QWidget(parent) { setFixedHeight(184); setAttribute(Qt::WA_TransparentForMouseEvents); }
void NativePeerColorCover::setIdentity(QPixmap avatar,QString name,QString status) { avatar_=std::move(avatar); name_=std::move(name); status_=std::move(status); update(); }
void NativePeerColorCover::setProfileColor(NativePeerColorChoice color) { color_=std::move(color); update(); }
void NativePeerColorCover::paintEvent(QPaintEvent*) {
    QPainter painter(this); painter.setRenderHint(QPainter::Antialiasing); const auto variant=design::active_theme_variant(); const int scheme=int(variant);
    paint_peer_profile_background(painter,rect(),color_,QColor(design::active_theme().surface));
    const QRect avatar((width()-80)/2,24,80,80); if(!avatar_.isNull()) { painter.save(); QPainterPath clip; clip.addEllipse(avatar); painter.setClipPath(clip); painter.drawPixmap(avatar,avatar_,avatar_.rect()); painter.restore(); }
    const char* foreground[]={"#222222","#222222","#e9e8e8","#e9e8e8"};
    const QColor titleInk=color_.profileBackground.isEmpty() ? design::colorize_theme_color(QColor(foreground[scheme]),variant) : color_.name;
    const auto titleFont=peer_color_font(14,true); painter.setFont(titleFont); painter.setPen(titleInk); const auto name=QFontMetrics(titleFont).elidedText(name_,Qt::ElideRight,std::max(0,width()-44));
    const int x=(width()-qCeil(QFontMetricsF(titleFont).horizontalAdvance(name)))/2; painter.drawText(QPointF(x,113+peer_color_ascent(titleFont)),name);
    const auto statusFont=peer_color_font(13); painter.setFont(statusFont); painter.setPen(color_.profileBackground.isEmpty() ? QColor(design::native_settings_colors().active_text) : titleInk); const int statusX=(width()-qCeil(QFontMetricsF(statusFont).horizontalAdvance(status_)))/2; painter.drawText(QPointF(statusX,134+peer_color_ascent(statusFont)),status_);
}

struct NativePeerColorTabs::Impl {
    explicit Impl(NativePeerColorTabs* owner):owner(owner),motion(owner) { motion.setObjectName("nativePeerColorTabAnimation"); motion.setDuration(300); motion.setEasingCurve(QEasingCurve::OutQuint); QObject::connect(&motion,&QVariantAnimation::valueChanged,owner,[this](const QVariant& value) { position=value.toReal(); this->owner->update(); }); for(int i=0;i<2;++i) { auto* button=new PeerColorHitButton(i ? "Name" : "Profile",owner); button->setObjectName(i ? "peerColorNameTab" : "peerColorProfileTab"); buttons.push_back(button); QObject::connect(button,&QAbstractButton::clicked,owner,[owner,i] { owner->setCurrentIndex(i); }); } }
    NativePeerColorTabs* owner; NativeVariantAnimation motion; QVector<PeerColorHitButton*> buttons; int current=0; qreal position=0.;
};
NativePeerColorTabs::NativePeerColorTabs(QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>(this)) { setFixedHeight(36); }
NativePeerColorTabs::~NativePeerColorTabs()=default;
int NativePeerColorTabs::currentIndex() const { return impl_->current; }
void NativePeerColorTabs::setCurrentIndex(int index,bool animated) { if(index<0 || index>1 || impl_->current==index) return; impl_->current=index; impl_->motion.stop(); if(animated && isVisible()) { impl_->motion.setStartValue(impl_->position); impl_->motion.setEndValue(qreal(index)); impl_->motion.start(); } else { impl_->position=index; update(); } emit currentChanged(index); }
void NativePeerColorTabs::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); impl_->buttons[0]->setGeometry(0,0,width()/2,36); impl_->buttons[1]->setGeometry(width()/2,0,width()-width()/2,36); }
void NativePeerColorTabs::paintEvent(QPaintEvent*) {
    QPainter painter(this); painter.setRenderHint(QPainter::Antialiasing); const auto variant=design::active_theme_variant(); const int scheme=int(variant); const char* frame[]={"#f1f1f1","#f1f1f1","#232e3c","#313b43"}; const char* active[]={"#e5e5e5","#e5e5e5","#24303d","#3f4850"}; const char* muted[]={"#999999","#999999","#708499","#82868a"}; const char* bold[]={"#222222","#222222","#e9e8e8","#e9e8e8"};
    painter.setPen(Qt::NoPen); painter.setBrush(design::colorize_theme_color(QColor(frame[scheme]),variant)); painter.drawRoundedRect(QRectF(rect()),18,18);
    const qreal tabWidth=(width()-12)/2.; const qreal left=std::max(6.,6+impl_->position*tabWidth-6); const qreal right=std::min(width()-6.,6+impl_->position*tabWidth+tabWidth+6);
    painter.setBrush(design::colorize_theme_color(QColor(active[scheme]),variant)); painter.drawRoundedRect(QRectF(left,6,std::max(0.,right-left),24),12,12);
    painter.setFont(peer_color_font(13,true)); for(int i=0;i<2;++i) { painter.setPen(design::colorize_theme_color(QColor((impl_->current==i ? bold : muted)[scheme]),variant)); painter.drawText(QRect(i*width()/2,0,width()/2,36),Qt::AlignCenter,i ? "Name" : "Profile"); }
}

struct NativePeerColorSwatches::Impl { explicit Impl(bool profile):profile(profile) {} bool profile; QString current; QVector<NativePeerColorChoice> choices; QVector<PeerColorSwatch*> buttons; };
NativePeerColorSwatches::NativePeerColorSwatches(bool profile,QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>(profile)) { setFixedHeight(0); }
NativePeerColorSwatches::~NativePeerColorSwatches()=default;
void NativePeerColorSwatches::setChoices(QVector<NativePeerColorChoice> choices) {
    for(auto* button:impl_->buttons) delete button; impl_->buttons.clear(); impl_->choices=std::move(choices);
    for(const auto& choice:impl_->choices) { auto* button=new PeerColorSwatch(choice,this); button->select(choice.id==impl_->current,true); impl_->buttons.push_back(button); connect(button,&QAbstractButton::clicked,this,[this,id=choice.id] { if(impl_->current==id) return; setCurrentId(id); emit chosen(id); }); button->show(); } relayout();
}
void NativePeerColorSwatches::setCurrentId(QString id) { impl_->current=std::move(id); for(int i=0;i<impl_->buttons.size();++i) impl_->buttons[i]->select(impl_->choices[i].id==impl_->current); }
QString NativePeerColorSwatches::currentId() const { return impl_->current; }
void NativePeerColorSwatches::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); relayout(); }
void NativePeerColorSwatches::relayout() {
    if(width()<=0 || impl_->buttons.isEmpty()) { if(height()!=0) setFixedHeight(0); return; }
    const int columns=impl_->profile ? 8 : 7; const qreal side=std::max(1.,(width()-13.*(columns-1))/columns); const int size=qRound(side); int top=0; qreal left=0;
    for(int i=0;i<impl_->buttons.size();++i) { impl_->buttons[i]->setGeometry(qRound(left),top,size,size); left+=side+13; if((i+1)%columns==0) { top+=size+13; left=0; } }
    const int fullHeight=std::max(0,top-13+(impl_->buttons.size()%columns ? size+13 : 0)); if(height()!=fullHeight) setFixedHeight(fullHeight);
}

struct VoiceCapture::Impl {
    bool active = false;
    bool announced = false;
    bool preview = false;
    bool level_only = false;
    QString error;
    QElapsedTimer elapsed;
    int seconds = 0;
    qint64 completed_duration_ms = 0;
    int rate = 16000;
    int channels = 1;
    int sample_bytes = 2;
    bool floating = false;
    QByteArray completed;
    std::unique_ptr<CaptureBuffer> buffer;
    QTimer* timer = nullptr;
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    QAudioSource* source = nullptr;
#endif
};

VoiceCapture::VoiceCapture(QObject* parent) : QObject(parent), impl_(std::make_unique<Impl>()) {
    impl_->timer = new QTimer(this);
    impl_->timer->setSingleShot(true);
    connect(impl_->timer, &QTimer::timeout, this, [this] {
        stop(false);
    });
}

VoiceCapture::~VoiceCapture() {
    // Destruction must not send UI state/error callbacks into partially torn
    // down owners. QAudioSource is stopped before its output buffer dies.
    blockSignals(true);
    stop(true);
}

bool VoiceCapture::start(bool preview) {
    return start_impl(preview, false);
}

bool VoiceCapture::start_level_monitor(bool preview) {
    return start_impl(preview, true);
}

bool VoiceCapture::start_impl(bool preview, bool level_only) {
    auto& state = *impl_;
    if (state.active) {
        if (state.preview == preview && state.level_only == level_only) {
            return true;
        }
        const QPointer guard(this);
        stop(true);
        if (!guard) {
            return false;
        }
    }
    state.error.clear();
    state.completed.clear();
    state.seconds = 0;
    state.completed_duration_ms = 0;
    state.preview = preview;
    state.level_only = level_only;
    state.rate = 16000;
    state.channels = 1;
    state.sample_bytes = 2;
    state.floating = false;
    // This branch precedes all QMediaDevices/QAudioSource construction. UI
    // preview never enumerates hardware or requests microphone permission.
    if (preview) {
        if (level_only) {
            state.buffer = std::make_unique<CaptureBuffer>(this, 16000, 1, 4, true, false);
        }
        state.active = true;
        state.announced = true;
        state.elapsed.start();
        if (!state.level_only) {
            state.timer->start(300000);
        }
        emit activeChanged(true);
        return true;
    }
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    const auto device = selected_audio_device(true);
    if (device.isNull()) {
        state.error = tr("No microphone is available.");
    } else {
        QAudioFormat format;
        format.setSampleRate(16000);
        format.setChannelCount(1);
        format.setSampleFormat(QAudioFormat::Int16);
        if (!device.isFormatSupported(format)) {
            format = device.preferredFormat();
        }
        if (!format.isValid() || format.bytesPerSample() <= 0 || format.channelCount() > 8 ||
            format.sampleRate() > 384000) {
            state.error = tr("The microphone format is unsupported.");
        } else {
            state.rate = format.sampleRate();
            state.channels = format.channelCount();
            state.sample_bytes = format.bytesPerSample();
            state.floating = format.sampleFormat() == QAudioFormat::Float;
            state.buffer = std::make_unique<CaptureBuffer>(this, state.rate, state.channels, state.sample_bytes,
                                                           state.floating, !state.level_only);
            state.source = new QAudioSource(device, format, this);
            connect(state.source, &QAudioSource::stateChanged, this, [this](QtAudio::State) {
                if (!impl_->active || !impl_->source || impl_->source->error() == QtAudio::NoError) {
                    return;
                }
                QTimer::singleShot(0, this, [this] {
                    if (!impl_->active || !impl_->source || impl_->source->error() == QtAudio::NoError) {
                        return;
                    }
                    impl_->error = tr("Microphone capture failed. Check microphone access and device availability.");
                    const auto message = impl_->error;
                    const QPointer<VoiceCapture> guard(this);
                    stop(true);
                    if (guard) {
                        emit guard->errorOccurred(message);
                    }
                });
            });
            state.active = true;
            state.elapsed.start();
            state.source->start(state.buffer.get());
            if (state.source->error() != QtAudio::NoError) {
                state.error = tr("Microphone capture could not start. Check microphone access.");
                stop(true);
            } else {
                if (!state.level_only) {
                    state.timer->start(300000);
                }
                state.announced = true;
                emit activeChanged(true);
                return true;
            }
        }
    }
#else
    state.error = tr("Audio capture is unavailable in this build.");
#endif
    emit errorOccurred(state.error);
    return false;
}

bool VoiceCapture::active() const {
    return impl_->active;
}
QString VoiceCapture::error() const {
    return impl_->error;
}
float VoiceCapture::takeLevel() {
    return impl_->buffer ? impl_->buffer->takeLevel() : 0.f;
}
bool VoiceCapture::setPreviewLevel(float value) {
    if (!impl_->preview || !impl_->level_only || !impl_->active || !std::isfinite(value)) {
        return false;
    }
    value = std::clamp(value, 0.f, 1.f);
    return impl_->buffer && impl_->buffer->write(reinterpret_cast<const char*>(&value), sizeof(value)) == sizeof(value);
}
bool VoiceCapture::failPreviewMonitor(QString message) {
    if (!impl_->preview || !impl_->level_only || !impl_->active) {
        return false;
    }
    impl_->error = message;
    const QPointer guard(this);
    stop(true);
    if (guard) {
        emit guard->errorOccurred(message);
    }
    return true;
}
int VoiceCapture::elapsedSeconds() const {
    return impl_->active ? std::min(300, int(impl_->elapsed.elapsed() / 1000)) : impl_->seconds;
}

qint64 VoiceCapture::recorded_duration_ms() const {
    return impl_->completed_duration_ms;
}

QByteArray VoiceCapture::stop(bool discard) {
    auto& state = *impl_;
    state.timer->stop();
    if (!state.active) {
        if (discard) {
            state.completed.clear();
            state.completed_duration_ms = 0;
        }
        return state.completed;
    }
    state.seconds = elapsedSeconds();
    state.active = false;
    const bool announced = state.announced;
    state.announced = false;
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    if (state.source) {
        disconnect(state.source, nullptr, this, nullptr);
        state.source->stop();
        delete state.source;
        state.source = nullptr;
    }
#endif
    QByteArray pcm;
    if (!discard && !state.level_only) {
        if (state.preview) {
            pcm = QByteArray(std::max(1, state.seconds) * 16000 * 2, '\0');
        } else if (state.buffer) {
            pcm = state.buffer->take();
        }
    }
    state.buffer.reset();
    const auto bytes_per_second = qint64(state.rate) * state.channels * state.sample_bytes;
    state.completed_duration_ms = bytes_per_second > 0 ? qint64(pcm.size()) * 1000 / bytes_per_second : 0;
    state.completed = pcm.isEmpty()
                          ? QByteArray()
                          : waveBytes(std::move(pcm), state.rate, state.channels, state.sample_bytes, state.floating);
    const auto result = state.completed;
    if (announced) {
        emit activeChanged(false);
    }
    return result;
}

#if defined(DESKTOP_HAVE_AUDIO_CAPTURE) && QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
struct VideoNoteCapture::Recording {
    std::unique_ptr<QTemporaryDir> folder = std::make_unique<QTemporaryDir>();
    QImage camera_frame;
    QElapsedTimer startup_elapsed;
    QElapsedTimer media_elapsed;
    qint64 last_frame_start_us = -1;
    bool synthetic = false;
    bool finishing = false;
    bool send = false;
    int frames = 0;
    std::unique_ptr<QCamera> camera;
    std::unique_ptr<QAudioInput> microphone;
    QVideoSink camera_sink;
    QVideoFrameInput video_input;
    QMediaRecorder recorder;
    QMediaCaptureSession camera_session;
    QMediaCaptureSession output_session;
};
#else
struct VideoNoteCapture::Recording {};
#endif

VideoNoteCapture::VideoNoteCapture(QObject* parent) : QObject(parent), frames_(new QTimer(this)) {
    frames_->setInterval(50);
    connect(frames_, &QTimer::timeout, this, &VideoNoteCapture::captureFrame);
}

VideoNoteCapture::~VideoNoteCapture() {
    blockSignals(true);
    finish(false);
}

bool VideoNoteCapture::available() {
#if defined(DESKTOP_HAVE_AUDIO_CAPTURE) && QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QMediaFormat format(QMediaFormat::MPEG4);
    format.setVideoCodec(QMediaFormat::VideoCodec::H264);
    return format.isSupported(QMediaFormat::Encode);
#else
    return false;
#endif
}

bool VideoNoteCapture::active() const {
    return recording_ != nullptr;
}

bool VideoNoteCapture::start(bool synthetic) {
#if defined(DESKTOP_HAVE_AUDIO_CAPTURE) && QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (active()) return false;
    if (!available()) {
        emit errorOccurred(tr("Video message recording is unavailable."));
        return false;
    }
    const auto device = synthetic ? QCameraDevice() : QMediaDevices::defaultVideoInput();
    if (!synthetic && device.isNull()) {
        emit errorOccurred(tr("No camera is available."));
        return false;
    }
    auto capture = std::make_unique<Recording>();
    if (!capture->folder->isValid()) {
        emit errorOccurred(tr("Could not prepare space for the recording."));
        return false;
    }
    capture->synthetic = synthetic;
    auto& state = *capture;
    const auto revision = ++revision_;
    const auto fail = [this, revision](const QString& message) {
        QTimer::singleShot(0, this, [this, revision, message] {
            if (!active() || revision != revision_) return;
            finish(false);
            emit errorOccurred(message.isEmpty() ? tr("Could not record the video message.") : message);
        });
    };
    if (!synthetic) {
        state.camera = std::make_unique<QCamera>(device);
        state.camera_session.setCamera(state.camera.get());
        state.camera_session.setVideoSink(&state.camera_sink);
        connect(&state.camera_sink, &QVideoSink::videoFrameChanged, this, [this, revision](const QVideoFrame& frame) {
            if (active() && revision == revision_) recording_->camera_frame = native_video_frame_image(frame);
        });
        connect(state.camera.get(), &QCamera::errorOccurred, this,
            [fail](QCamera::Error error, const QString& message) { if (error != QCamera::NoError) fail(message); });
        auto audio_device = QMediaDevices::defaultAudioInput();
        if (!audio_device.isNull()) {
            state.microphone = std::make_unique<QAudioInput>(audio_device);
            state.output_session.setAudioInput(state.microphone.get());
        }
    }
    QMediaFormat format(QMediaFormat::MPEG4);
    format.setVideoCodec(QMediaFormat::VideoCodec::H264);
    if (state.microphone) format.setAudioCodec(QMediaFormat::AudioCodec::AAC);
    state.recorder.setMediaFormat(format);
    state.recorder.setVideoResolution(320, 320);
    state.recorder.setVideoFrameRate(20);
    state.recorder.setEncodingMode(QMediaRecorder::ConstantBitRateEncoding);
    state.recorder.setVideoBitRate(420000);
    state.recorder.setAudioBitRate(64000);
    state.recorder.setOutputLocation(QUrl::fromLocalFile(state.folder->filePath("video-message.mp4")));
    state.output_session.setVideoFrameInput(&state.video_input);
    state.output_session.setRecorder(&state.recorder);
    connect(&state.recorder, &QMediaRecorder::errorOccurred, this,
        [fail](QMediaRecorder::Error error, const QString& message) { if (error != QMediaRecorder::NoError) fail(message); });
    connect(&state.recorder, &QMediaRecorder::recorderStateChanged, this,
        [this, revision](QMediaRecorder::RecorderState value) {
            if (value == QMediaRecorder::StoppedState && revision == revision_
                && recording_ && recording_->finishing) completeRecording();
        }, Qt::QueuedConnection);
    recording_ = std::move(capture);
    state.startup_elapsed.start();
    state.recorder.record();
    if (state.camera) state.camera->start();
    frames_->start();
    return true;
#else
    Q_UNUSED(synthetic);
    emit errorOccurred(tr("Video message recording is unavailable."));
    return false;
#endif
}

void VideoNoteCapture::captureFrame() {
#if defined(DESKTOP_HAVE_AUDIO_CAPTURE) && QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (!recording_) {
        return;
    }
    auto& state = *recording_;
    auto image = state.camera_frame;
    if (state.synthetic) {
        image = QImage(320, 320, QImage::Format_RGB32);
        image.fill(QColor(45, 110 + (state.frames % 80), 195));
    } else if (!image.isNull()) {
        const auto size = std::min(image.width(), image.height());
        image = image.copy((image.width() - size) / 2, (image.height() - size) / 2, size, size)
                    .scaled(320, 320, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    }
    if (!image.isNull() && state.startup_elapsed.elapsed() < 60000) {
        constexpr qint64 frame_duration_us = 50000;
        constexpr qint64 maximum_duration_us = 60000000;
        // Keep the first accepted frame at zero; preserve elapsed time across dropped frames.
        const auto frame_start_us = state.media_elapsed.isValid()
            ? std::min<qint64>(state.media_elapsed.nsecsElapsed() / 1000,
                              maximum_duration_us - frame_duration_us)
            : 0;
        if (frame_start_us > state.last_frame_start_us) {
            QVideoFrame frame(image);
            frame.setStartTime(frame_start_us);
            frame.setEndTime(frame_start_us + frame_duration_us);
            if (state.video_input.sendVideoFrame(frame)) {
                if (!state.media_elapsed.isValid()) {
                    state.media_elapsed.start();
                }
                state.last_frame_start_us = frame_start_us;
                ++state.frames;
            }
        }
    }
    const auto elapsed = state.media_elapsed.isValid() ? static_cast<int>(state.media_elapsed.elapsed()) : 0;
    const auto revision = revision_;
    emit frameReady(image, elapsed, elapsed >= 400 && state.frames >= 6);
    if (active() && revision == revision_ && state.startup_elapsed.elapsed() >= 60000) {
        finish(true);
    } else if (active() && revision == revision_ && state.startup_elapsed.elapsed() >= 5000 && state.frames == 0) {
        finish(false);
        emit errorOccurred(tr("No video frames arrived from the camera."));
    }
#endif
}

void VideoNoteCapture::finish(bool send) {
    frames_->stop();
#if defined(DESKTOP_HAVE_AUDIO_CAPTURE) && QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (!recording_) return;
    auto& state = *recording_;
    if (state.finishing) {
        if (!send) state.send = false;
        return;
    }
    state.finishing = true;
    state.send = send;
    if (state.camera) state.camera->stop();
    if (state.recorder.recorderState() == QMediaRecorder::StoppedState) {
        completeRecording();
        return;
    }
    const auto revision = revision_;
    QTimer::singleShot(10000, this, [this, revision] {
        if (revision != revision_ || !recording_ || !recording_->finishing) return;
        const bool send = recording_->send;
        recording_.reset();
        ++revision_;
        if (send) emit errorOccurred(tr("Could not finish the video message."));
    });
    state.recorder.stop();
#else
    Q_UNUSED(send);
#endif
}

void VideoNoteCapture::completeRecording() {
#if defined(DESKTOP_HAVE_AUDIO_CAPTURE) && QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    ++revision_;
    auto capture = std::move(recording_);
    if (!capture->send) return;
    const auto path = capture->recorder.actualLocation().toLocalFile();
    const bool captured = capture->frames >= 6;
    if (!captured) {
        emit errorOccurred(tr("The video message was too short."));
        return;
    }
    QFile file(path);
    constexpr qint64 maximum_bytes = 8 * 1024 * 1024;
    if (!file.open(QIODevice::ReadOnly) || file.size() > maximum_bytes) {
        emit errorOccurred(tr("Could not read the recorded video message."));
        return;
    }
    const auto content = file.read(maximum_bytes + 1);
    if (content.size() < 16 || content.size() > maximum_bytes || content.mid(4, 4) != "ftyp") {
        emit errorOccurred(tr("Could not finish the video message."));
        return;
    }
    emit finished(content);
#endif
}

struct NativeCameraPreview::Impl {
    bool preview = false, active = false;
    QByteArray device;
    QString error;
    QImage frame;
    quint64 revision = 0;
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    QCamera* camera = nullptr;
    QMediaCaptureSession* session = nullptr;
    QVideoSink* sink = nullptr;
#endif
};
NativeCameraPreview::NativeCameraPreview(bool preview, QWidget* parent)
    : QWidget(parent), impl_(std::make_unique<Impl>()) {
    impl_->preview = preview;
    setObjectName("nativeCameraPreview");
    setAccessibleName("Camera preview");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setFixedHeight(0);
}
NativeCameraPreview::~NativeCameraPreview() {
    blockSignals(true);
    stop();
}
bool NativeCameraPreview::active() const {
    return impl_->active;
}
QString NativeCameraPreview::error() const {
    return impl_->error;
}
QByteArray NativeCameraPreview::deviceId() const {
    return impl_->device;
}
QImage NativeCameraPreview::frame() const {
    return impl_->frame;
}
bool NativeCameraPreview::start(QByteArray id) {
    if (impl_->active && impl_->device == id) {
        return true;
    }
    const QPointer guard(this);
    stop();
    if (!guard) {
        return false;
    }
    auto& state = *impl_;
    state.device = std::move(id);
    state.error.clear();
    // Before every QCamera/QMediaDevices call: no hardware in UI fixtures.
    if (state.preview) {
        state.active = true;
        emit activeChanged(true);
        return true;
    }
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    QCameraDevice device;
    if (state.device.isEmpty() || state.device == "default") {
        device = QMediaDevices::defaultVideoInput();
    } else {
        for (const auto& value : QMediaDevices::videoInputs()) {
            if (value.id() == state.device) {
                device = value;
                break;
            }
        }
    }
    if (device.isNull()) {
        state.error = tr("No selected camera is available. Choose another camera.");
    } else {
        state.camera = new QCamera(device, this);
        state.session = new QMediaCaptureSession(this);
        state.sink = new QVideoSink(this);
        state.session->setCamera(state.camera);
        state.session->setVideoSink(state.sink);
        const auto revision = state.revision;
        connect(state.sink, &QVideoSink::videoFrameChanged, this, [this, revision](const QVideoFrame& frame) {
            if (impl_->active && impl_->revision == revision) {
                acceptFrame(native_video_frame_image(frame));
            }
        });
        connect(state.camera, &QCamera::errorOccurred, this,
                [this, revision](QCamera::Error error, const QString& message) {
                    if (error == QCamera::NoError) {
                        return;
                    }
                    QTimer::singleShot(0, this, [this, revision, message] {
                        if (impl_->revision != revision || !impl_->active) {
                            return;
                        }
                        impl_->error = message.isEmpty()
                                           ? tr("Camera access failed. Check camera access and device availability.")
                                           : message;
                        const auto error = impl_->error;
                        const QPointer guard(this);
                        stop();
                        if (guard) {
                            emit guard->errorOccurred(error);
                        }
                    });
                });
        state.active = true;
        state.camera->start();
        emit activeChanged(true);
        return true;
    }
#else
    state.error = tr("Camera capture is unavailable in this build.");
#endif
    emit errorOccurred(state.error);
    return false;
}
void NativeCameraPreview::stop() {
    auto& state = *impl_;
    const bool was = state.active;
    state.active = false;
    ++state.revision;
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    if (state.camera) {
        disconnect(state.camera, nullptr, this, nullptr);
        state.camera->stop();
    }
    if (state.sink) {
        disconnect(state.sink, nullptr, this, nullptr);
    }
    if (state.session) {
        state.session->setCamera(nullptr);
        state.session->setVideoSink(nullptr);
    }
    delete state.camera;
    state.camera = nullptr;
    delete state.session;
    state.session = nullptr;
    delete state.sink;
    state.sink = nullptr;
#endif
    state.frame = {};
    setFixedHeight(0);
    updateGeometry();
    update();
    if (was) {
        emit activeChanged(false);
    }
}
void NativeCameraPreview::acceptFrame(QImage image) {
    if (!impl_->active || image.isNull() || qint64(image.width()) * image.height() > 64 * 1024 * 1024) {
        return;
    }
    const auto previousSize = impl_->frame.size();
    impl_->frame = std::move(image);
    const int wanted = heightForWidth(width());
    if (height() != wanted) {
        setFixedHeight(wanted);
    }
    if (previousSize != impl_->frame.size()) {
        updateGeometry();
    }
    update();
    emit frameChanged();
}
bool NativeCameraPreview::setPreviewFrame(QImage image) {
    if (!impl_->preview || !impl_->active || image.isNull() ||
        qint64(image.width()) * image.height() > 64 * 1024 * 1024) {
        return false;
    }
    const QPointer guard(this);
    acceptFrame(std::move(image));
    return guard && !guard->impl_->frame.isNull();
}
bool NativeCameraPreview::failPreview(QString error) {
    if (!impl_->preview || !impl_->active) {
        return false;
    }
    impl_->error = error;
    const QPointer guard(this);
    stop();
    if (guard) {
        emit guard->errorOccurred(error);
    }
    return true;
}
QSize NativeCameraPreview::sizeHint() const {
    return QSize(320, heightForWidth(320));
}
bool NativeCameraPreview::hasHeightForWidth() const {
    return true;
}
int NativeCameraPreview::heightForWidth(int width) const {
    const auto size = impl_->frame.size();
    return size.isEmpty() ? 0
                          : std::min(int(qint64(std::max(0, width)) * size.height() / size.width()),
                                     int(qint64(std::max(0, width)) * 480 / 640));
}
void NativeCameraPreview::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), Qt::black);
    if (impl_->frame.isNull()) {
        return;
    }
    const auto size = impl_->frame.size().scaled(this->size(), Qt::KeepAspectRatio);
    const QRect target((width() - size.width()) / 2, (height() - size.height()) / 2, size.width(), size.height());
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(target, impl_->frame);
}
void NativeCameraPreview::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    const int wanted = heightForWidth(width());
    if (height() != wanted) {
        setFixedHeight(wanted);
        emit frameChanged();
    }
}
void NativeCameraPreview::hideEvent(QHideEvent* event) {
    const QPointer guard(this);
    stop();
    if (guard) {
        QWidget::hideEvent(event);
    }
}

// Source EmojiColorPicker geometry/picking:10px shadow margins,8px padding,
// 1px separator,34x32 hover,24px atlas glyphs and200ms opacity transitions.
class NativeEmojiVariantPicker final : public QWidget {
public:
    explicit NativeEmojiVariantPicker(QWidget* parent):QWidget(parent),fade_(this) {
        setObjectName("emojiVariantsPopup"); setAttribute(Qt::WA_NoSystemBackground); setAttribute(Qt::WA_TranslucentBackground); setMouseTracking(true); setFocusPolicy(Qt::StrongFocus); setAccessibleName(tr("Choose emoji skin tone")); hide();
        fade_.setObjectName("emojiSkinFade"); fade_.setDuration(200); fade_.setStartValue(0.); fade_.setEndValue(1.); fade_.setEasingCurve(QEasingCurve::Linear);
        connect(&fade_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { opacity_=value.toReal(); update(); });
        connect(&fade_,&QVariantAnimation::finished,this,[this] { if(hiding_) { hide(); if(return_focus_ && return_focus_->isVisible()) return_focus_->setFocus(Qt::OtherFocusReason); } });
    }
    bool active() const { return isVisible() && !hiding_; }
    void setSingleSize(QSize size) {single_=size;if(!variants_.isEmpty())resize(20+single_.width()*variants_.size()+(variants_.size()-2)*8+1,36+single_.height());}
    void hideFast() { fade_.stop(); hiding_=false; opacity_=0; hide(); }
    void dismiss() { if(!isVisible() || hiding_) return; hiding_=true; fade_.stop(); fade_.setStartValue(opacity_); fade_.setEndValue(0.); fade_.start(); }
    void showFor(QStringList variants,QWidget* cell,QRect usable,int column,std::function<void(QString)> chosen) {
        variants_=std::move(variants); chosen_=std::move(chosen); return_focus_=cell; single_=cell->size(); selected_=pressed_=-1; hiding_=false;
        resize(20+single_.width()*variants_.size()+(variants_.size()-2)*8+1,36+single_.height());
        const auto cell_top=cell->mapTo(parentWidget(),QPoint()); qreal coefficient=column/qreal(std::max(1,cell->property("emojiColumns").toInt()-1)); if(layoutDirection()==Qt::RightToLeft) coefficient=1-coefficient;
        int y=cell_top.y()-height()+8; if(y<usable.top()) y=cell_top.y()+single_.height()-8;
        move(usable.x()+qRound(std::max(0,usable.width()-width())*coefficient),std::clamp(y,usable.top(),std::max(usable.top(),usable.bottom()-height()+1)));
        fade_.stop(); opacity_=0; show(); raise(); setFocus(Qt::PopupFocusReason); fade_.setStartValue(0.); fade_.setEndValue(1.); fade_.start();
    }
    void hoverGlobal(QPoint global) { setSelected(hit(mapFromGlobal(global))); }
    void releaseGlobal(QPoint global) { setSelected(hit(mapFromGlobal(global))); if(selected_>=0 && (pressed_<0 || pressed_==selected_)) finish(selected_); else dismiss(); }
protected:
    void mouseMoveEvent(QMouseEvent* event) override { hoverGlobal(event->globalPosition().toPoint()); event->accept(); }
    void mousePressEvent(QMouseEvent* event) override { if(event->button()==Qt::LeftButton) { setSelected(hit(event->position().toPoint())); pressed_=selected_; event->accept(); } }
    void mouseReleaseEvent(QMouseEvent* event) override { if(event->button()==Qt::LeftButton) { releaseGlobal(event->globalPosition().toPoint()); event->accept(); } }
    void leaveEvent(QEvent* event) override { setSelected(-1); QWidget::leaveEvent(event); }
    void keyPressEvent(QKeyEvent* event) override {
        if(event->key()==Qt::Key_Escape) dismiss();
        else if(event->key()==Qt::Key_Home) setSelected(0);
        else if(event->key()==Qt::Key_End) setSelected(variants_.size()-1);
        else if(event->key()==Qt::Key_Left || event->key()==Qt::Key_Right) { int step=event->key()==Qt::Key_Right ? 1 : -1; if(layoutDirection()==Qt::RightToLeft) step=-step; setSelected(selected_<0 ? 0 : (selected_+step+variants_.size())%variants_.size()); }
        else if(event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter || event->key()==Qt::Key_Space) finish(selected_<0 ? 0 : selected_);
        else { QWidget::keyPressEvent(event); return; } event->accept();
    }
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this); painter.setRenderHint(QPainter::Antialiasing); painter.setOpacity(opacity_); paintShadow(painter);
        const auto& theme=design::active_theme(); painter.setPen(Qt::NoPen); painter.setBrush(QColor(theme.surface)); painter.drawRoundedRect(rect().adjusted(10,10,-10,-10),8,8);
        const int scheme=static_cast<int>(design::active_theme_variant()); const QColor separators[]={QColor(0,0,0,24),QColor(0,0,0,24),QColor(4,8,14,86),QColor(0,0,0,24)};
        int separator=10+16+single_.width(); if(layoutDirection()==Qt::RightToLeft) separator=width()-separator-1;
        painter.fillRect(separator,18,1,single_.height(),separators[scheme]);
        for(int i=0;i<variants_.size();++i) { int x=18+i*single_.width()+(i ? 17 : 0); if(layoutDirection()==Qt::RightToLeft) x=width()-x-single_.width(); const int y=18;
            if(selected_==i) { painter.setBrush(QColor(theme.hover)); painter.drawRoundedRect(QRectF(x+(single_.width()-34)/2,y+(single_.height()-32)/2,34,32),8,8); }
            painter.drawPixmap(QPoint(x+(single_.width()-24)/2,y+(single_.height()-24)/2),desktop_assets::native_emoji_pixmap(variants_[i],24,devicePixelRatioF()));
        }
    }
private:
    int hit(QPoint point) const {
        if(point.y()<18 || point.y()>=18+single_.height()) return -1;
        int x=(layoutDirection()==Qt::RightToLeft ? width()-point.x() : point.x())-18;
        if(x>=0 && x<single_.width()) return 0; x-=single_.width()+17;
        return x>=0 && x<single_.width()*(variants_.size()-1) ? x/single_.width()+1 : -1;
    }
    void setSelected(int index) { if(index==selected_) return; selected_=index; setAccessibleDescription(index<0 ? QString() : tr("Skin tone %1 of %2").arg(index+1).arg(variants_.size())); setCursor(index<0 ? Qt::ArrowCursor : Qt::PointingHandCursor); update(); }
    void finish(int index) { if(index<0 || index>=variants_.size()) return; const auto token=variants_[index]; const auto callback=chosen_; hideFast(); if(callback) callback(token); }
    void paintShadow(QPainter& painter) {
        const int scale=std::clamp(qCeil(devicePixelRatioF()),1,3); struct Parts { QPixmap left,top,bottom,tl,bl,right,tr,br; }; static std::array<Parts,3> cached; auto& p=cached[scale-1];
        if(p.left.isNull()) { const auto load=[scale](const QString& name) { const auto suffix=scale==1 ? QString() : QString("@%1x").arg(scale); const QImage source(":/native/icons/round_shadow_box_"+name+suffix+".png"); QImage coverage(source.size(),QImage::Format_ARGB32_Premultiplied); coverage.fill(Qt::transparent); for(int y=0;y<source.height();++y) for(int x=0;x<source.width();++x) { const auto pixel=source.pixel(x,y); coverage.setPixel(x,y,qRgba(0,0,0,qGray(pixel)*qAlpha(pixel)/255)); } auto image=QPixmap::fromImage(coverage); image.setDevicePixelRatio(scale); return image; };
            p.left=load("left"); p.top=load("top"); p.bottom=load("bottom"); p.tl=load("top_left"); p.bl=load("bottom_left"); const auto mirror=[](const QPixmap& image) { auto result=QPixmap::fromImage(image.toImage().flipped(Qt::Horizontal)); result.setDevicePixelRatio(image.devicePixelRatio()); return result; }; p.right=mirror(p.left); p.tr=mirror(p.tl); p.br=mirror(p.bl);
        }
        painter.drawPixmap(0,0,p.tl); painter.drawPixmap(width()-23,0,p.tr); painter.drawPixmap(0,height()-23,p.bl); painter.drawPixmap(width()-23,height()-23,p.br);
        if(height()>46) { painter.drawPixmap(QRect(0,23,10,height()-46),p.left); painter.drawPixmap(QRect(width()-10,23,10,height()-46),p.right); }
        if(width()>46) { painter.drawPixmap(QRect(23,0,width()-46,10),p.top); painter.drawPixmap(QRect(23,height()-10,width()-46,10),p.bottom); }
    }
    NativeVariantAnimation fade_; qreal opacity_=0; bool hiding_=false; QStringList variants_; QSize single_{40,40}; int selected_=-1,pressed_=-1; QPointer<QWidget> return_focus_; std::function<void(QString)> chosen_;
};

class NativeEmojiCell final : public QPushButton {
public:
    NativeEmojiCell(QString text,QWidget* parent,NativeEmojiVariantPicker* picker,bool preferred):QPushButton(text,parent),picker_(picker),preferred_(preferred),hold_(this) { hold_.setSingleShot(true); hold_.setInterval(500); connect(&hold_,&QTimer::timeout,this,[this] { openVariants(); }); }
    void setVariantCallback(std::function<void()> callback) { open_=std::move(callback); }
    void setPreferredVariant(bool preferred){preferred_=preferred;}
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        if(underMouse()||isDown()||property("emojiKeyboardSelected").toBool()) {p.setPen(Qt::NoPen);p.setBrush(native_theme_color("emojiPanHover",QColor("#f1f1f1")));p.drawRoundedRect(QRectF((width()-34)/2,(height()-32)/2,34,32),8,8);}
        const QRect glyph((width()-24)/2,(height()-24)/2,24,24);
        if(!icon().isNull())p.drawPixmap(glyph.topLeft(),desktop_assets::native_emoji_pixmap(property("token").toString(),24,p.device()->devicePixelRatioF()));else{QFont font("Segoe UI Emoji");font.setPixelSize(24);p.setFont(font);p.setPen(native_theme_color("windowFg",Qt::black));p.drawText(rect(),Qt::AlignCenter,text());}
    }
    void mousePressEvent(QMouseEvent* event) override {
        if(event->button()!=Qt::LeftButton) { QPushButton::mousePressEvent(event); return; }
        suppressed_=false; if(picker_ && picker_->active()) { suppressed_=true; picker_->dismiss(); setDown(false); event->accept(); return; }
        QPushButton::mousePressEvent(event); if(open_) { if(preferred_) hold_.start(); else openVariants(); }
    }
    void mouseMoveEvent(QMouseEvent* event) override { if(suppressed_ && picker_ && picker_->active()) { picker_->hoverGlobal(event->globalPosition().toPoint()); event->accept(); } else QPushButton::mouseMoveEvent(event); }
    void mouseReleaseEvent(QMouseEvent* event) override {
        hold_.stop(); if(event->button()==Qt::LeftButton && suppressed_) { suppressed_=false; setDown(false); if(picker_ && picker_->active()) { const auto global=event->globalPosition().toPoint(); if(picker_->rect().contains(picker_->mapFromGlobal(global))) picker_->releaseGlobal(global); else if(preferred_) picker_->dismiss(); } event->accept(); return; } QPushButton::mouseReleaseEvent(event);
    }
    void leaveEvent(QEvent* event) override { hold_.stop(); QPushButton::leaveEvent(event); }
    void hideEvent(QHideEvent* event) override {hold_.stop();suppressed_=false;setDown(false);QPushButton::hideEvent(event);}
    void contextMenuEvent(QContextMenuEvent* event) override { if(open_) { openVariants(); event->accept(); } else QPushButton::contextMenuEvent(event); }
    void keyPressEvent(QKeyEvent* event) override { if(open_ && (event->key()==Qt::Key_Menu || (event->key()==Qt::Key_F10 && event->modifiers().testFlag(Qt::ShiftModifier)) || (!preferred_ && (event->key()==Qt::Key_Space || event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter)))) { openVariants(); event->accept(); } else QPushButton::keyPressEvent(event); }
private:
    void openVariants() { if(!open_) return; hold_.stop(); suppressed_=true; setDown(false); open_(); }
    QPointer<NativeEmojiVariantPicker> picker_; bool preferred_=false,suppressed_=false; QTimer hold_; std::function<void()> open_;
};

// emojiScroll keeps a7px reservation but paints only a3px rounded rail.
// Its hiding override is0: overflow, not a timer, determines visibility.
class NativeEmojiScrollBar final : public QScrollBar {
public:
    explicit NativeEmojiScrollBar(QWidget* parent):QScrollBar(Qt::Vertical,parent),background_(this),thumb_(this) {
        setObjectName("emojiPanelScrollBar");setFixedWidth(7);setFocusPolicy(Qt::NoFocus);setContextMenuPolicy(Qt::NoContextMenu);setAutoFillBackground(false);setMouseTracking(true);
        background_.setObjectName("emojiScrollBackgroundMotion");thumb_.setObjectName("emojiScrollThumbMotion");
        for(auto* motion:{&background_,&thumb_}){motion->setDuration(150);motion->setEasingCurve(QEasingCurve::Linear);}
        connect(&background_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){background_level_=value.toReal();update();});
        connect(&thumb_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){thumb_level_=value.toReal();update();});
        connect(this,&QAbstractSlider::valueChanged,this,[this]{update();});
        connect(this,&QAbstractSlider::rangeChanged,this,[this]{if(!hasThumb()){moving_=over_=over_bar_=false;setSliderDown(false);syncHover();}update();});
    }
    QSize sizeHint() const override{return QSize(7,QScrollBar::sizeHint().height());}
protected:
    void paintEvent(QPaintEvent*) override {
        if(!hasThumb())return;QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);
        // anim::color quantizes the ratio to1..256, then truncates channels.
        const auto blend=[](QColor a,QColor b,qreal level){const int weight=std::clamp(qRound(255*level),0,255)+1;const auto channel=[weight](int from,int to){return (from*(256-weight)+to*weight)>>8;};return QColor(channel(a.red(),b.red()),channel(a.green(),b.green()),channel(a.blue(),b.blue()),channel(a.alpha(),b.alpha()));};
        const auto qrInk=property("qrForeground").value<QColor>();const auto palette=[&](const char* key,QColor fallback,double alpha){if(!qrInk.isValid())return native_theme_color(key,fallback);auto color=qrInk;color.setAlphaF(color.alphaF()*alpha);return color;};p.setBrush(blend(palette("scrollBg",QColor(0,0,0,26),0.),palette("scrollBgOver",QColor(0,0,0,44),.16),background_level_));p.drawRoundedRect(QRectF(2,3,3,std::max(0,height()-6)),1.5,1.5);
        p.setBrush(blend(palette("scrollBarBg",QColor(0,0,0,83),.6),palette("scrollBarBgOver",QColor(0,0,0,122),.8),thumb_level_));p.drawRoundedRect(thumbRect(),1.5,1.5);
    }
    void enterEvent(QEnterEvent*) override{over_=true;syncHover();}
    void leaveEvent(QEvent*) override{over_=over_bar_=false;syncHover();}
    void mouseMoveEvent(QMouseEvent* event) override {
        if(!hasThumb()){event->ignore();return;}over_bar_=thumbRect().contains(event->position().toPoint());syncHover();
        if(moving_){const int denominator=height()-thumbRect().height();if(denominator>0)setValue(start_value_+int((qint64(event->globalPosition().toPoint().y()-drag_start_.y())*(maximum()-minimum()))/denominator));}event->accept();
    }
    void mousePressEvent(QMouseEvent* event) override {
        if(!hasThumb()){event->ignore();return;}drag_start_=event->globalPosition().toPoint();moving_=true;setSliderDown(true);
        if(over_bar_)start_value_=value();
        else {
            // Original overlay widget starts3px below the area, then applies
            // its style's deltat once more when mapping a track press.
            const int position=std::max(0,event->position().toPoint().y()-6),denominator=std::max(1,height()-12);
            start_value_=minimum()+int(qint64(position)*(maximum()-minimum())/denominator);setValue(start_value_);over_bar_=true;
        }
        syncHover();event->accept();
    }
    void mouseReleaseEvent(QMouseEvent* event) override{moving_=false;setSliderDown(false);syncHover();event->accept();}
    void hideEvent(QHideEvent* event) override{moving_=over_=over_bar_=false;setSliderDown(false);background_.stop();thumb_.stop();background_level_=thumb_level_=0.;background_target_=thumb_target_=false;QScrollBar::hideEvent(event);}
private:
    bool hasThumb() const{const int track=height()-6;const qint64 content=qint64(pageStep())+maximum()-minimum();return maximum()>minimum()&&track>=20&&content>0&&(qint64(track)*pageStep()/content)<track;}
    QRect thumbRect() const{const int track=std::max(0,height()-6);const qint64 content=qint64(pageStep())+maximum()-minimum();const int length=std::max(20,content>0?int(qint64(track)*pageStep()/content):0);const int span=maximum()-minimum();const int top=span>0?int(qint64(track-length)*(value()-minimum())/span):0;return QRect(2,3+top,3,length);}
    void syncHover(){const bool bg=over_||moving_,bar=over_bar_||moving_;const auto start=[](NativeVariantAnimation& motion,bool target){motion.stop();motion.setStartValue(target?0.:1.);motion.setEndValue(target?1.:0.);motion.start();};if(bg!=background_target_){background_target_=bg;start(background_,bg);}if(bar!=thumb_target_){thumb_target_=bar;start(thumb_,bar);}}
    NativeVariantAnimation background_,thumb_;qreal background_level_=0.,thumb_level_=0.;bool over_=false,over_bar_=false,moving_=false,background_target_=false,thumb_target_=false;QPoint drag_start_;int start_value_=0;
};

// SettingsSlider(defaultTabsSlider): retain QTabBar's keyboard/accessibility
// contract while painting the source label range and press/release feedback.
class NativeEmojiTabs final : public QTabBar {
public:
    explicit NativeEmojiTabs(QWidget* parent):QTabBar(parent),motion_(this) {
        QFont f("Open Sans");f.setPixelSize(13);f.setWeight(QFont::DemiBold);setFont(f);setCursor(Qt::PointingHandCursor);
        motion_.setObjectName("emojiTabsSelectionMotion");motion_.setDuration(150);motion_.setEasingCurve(QEasingCurve::Linear);
        for(auto& ripple:ripples_)ripple=std::make_unique<NativeRippleAnimation>(this);
        commit_.setSingleShot(true);connect(&commit_,&QTimer::timeout,this,[this]{if(pending_>=0&&pending_<count())setCurrentIndex(std::exchange(pending_,-1));});
        connect(&motion_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){level_=value.toReal();update();});
        connect(this,&QTabBar::currentChanged,this,[this](int index){commit_.stop();pending_=-1;select(index);});
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        const auto range=currentRange();const auto inactive=native_theme_color("windowSubTextFg",QColor("#999999")),active=native_theme_color("lightButtonFg",QColor("#168acd"));
        p.setFont(font());
        for(int index=0;index<count();++index){
            const auto section=sectionRect(index);const auto target=labelRange(index);
            const qreal blend=1-std::clamp(std::abs(range.x()-target.x())/qreal(std::max(1,std::min(range.width(),target.width()))),0.,1.);
            // anim::color uses an 8-bit weight and truncates each channel.
            const auto mix=[blend](QColor a,QColor b){const int weight=std::clamp(qRound(255.*blend),0,255)+1;const auto channel=[weight](int from,int to){return (from*(256-weight)+to*weight)>>8;};return QColor(channel(a.red(),b.red()),channel(a.green(),b.green()),channel(a.blue(),b.blue()),channel(a.alpha(),b.alpha()));};
            p.save();QPainterPath mask;mask.addRoundedRect(QRectF(0,0,width(),height()+9),8,8);p.setClipPath(mask);p.setClipRect(section.adjusted(0,0,0,-1),Qt::IntersectClip);
            ripples_[index]->paint(p,mix(native_theme_color("windowBgOver",QColor("#f1f1f1")),native_theme_color("lightButtonBgOver",QColor("#e9f5fd"))));p.restore();
            // anim::pen(style::color, style::color) keeps exact endpoint inks;
            // the ripple's direct anim::color call above has no such shortcut.
            p.setPen(blend<=0?inactive:blend>=1?active:mix(inactive,active));p.drawText(QPoint(target.x(),12+QFontMetrics(font()).ascent()),tabText(index));
        }
        const int left=std::max(0,range.x()-3),right=std::min(width(),range.x()+range.width()+3);
        if(right>left){p.setPen(Qt::NoPen);p.setBrush(native_theme_color("sliderBgActive",active));p.drawRoundedRect(QRectF(left,40,right-left,6),2,2);}
    }
    void resizeEvent(QResizeEvent* event) override{QTabBar::resizeEvent(event);motion_.stop();level_=1.;from_=to_=labelRange(selected_);update();}
    void mousePressEvent(QMouseEvent* event) override {
        if(event->button()!=Qt::LeftButton){QTabBar::mousePressEvent(event);return;}
        commit_.stop();pending_=-1;pressed_=hit(event->position().toPoint());press_time_.start();
        if(pressed_>=0){select(pressed_);ripples_[pressed_]->start(event->position(),sectionRect(pressed_));}event->accept();
    }
    void mouseMoveEvent(QMouseEvent* event) override{if(pressed_>=0)event->accept();else QTabBar::mouseMoveEvent(event);}
    void mouseReleaseEvent(QMouseEvent* event) override {
        if(event->button()!=Qt::LeftButton){QTabBar::mouseReleaseEvent(event);return;}
        const int pressed=std::exchange(pressed_,-1);if(pressed>=0)ripples_[pressed]->stop();
        if(pressed>=0&&hit(event->position().toPoint())==pressed){pending_=pressed;const int remaining=native_animation_allowed(NativeAnimationCategory::Interface)?std::max(0,150-int(press_time_.elapsed())):0;if(remaining)commit_.start(remaining);else{pending_=-1;setCurrentIndex(pressed);}}
        event->accept();
    }
    void hideEvent(QHideEvent* event) override{commit_.stop();pending_=-1;pressed_=-1;motion_.stop();selected_=currentIndex();level_=1.;for(auto& ripple:ripples_)ripple->clear();QTabBar::hideEvent(event);}
private:
    QRect sectionRect(int index) const{if(index<0||index>=count())return {};const qreal step=width()/qreal(count());const int left=int(std::floor(index*step));return QRect(left,0,qRound((index+1)*step)-left,43);}
    QRect labelRange(int index) const{const auto section=sectionRect(index);if(section.isEmpty())return {};const int length=std::min(section.width(),QFontMetrics(font()).horizontalAdvance(tabText(index)));return QRect(section.x()+(section.width()-length)/2,0,length,43);}
    QRect currentRange() const{if(motion_.state()==QAbstractAnimation::Stopped)return labelRange(selected_);return QRect(qRound(from_.x()+(to_.x()-from_.x())*level_),0,qRound(from_.width()+(to_.width()-from_.width())*level_),43);}
    int hit(QPoint point) const{if(!rect().contains(point))return -1;for(int index=0;index<count();++index)if(point.x()<sectionRect(index).right()+1)return index;return -1;}
    void select(int index){if(index<0||index>=count()||index==selected_)return;from_=labelRange(selected_);selected_=index;to_=labelRange(index);motion_.stop();if(!isVisible()||from_.isEmpty()){level_=1.;update();return;}level_=0.;motion_.setStartValue(0.);motion_.setEndValue(1.);motion_.start();update();}
    NativeVariantAnimation motion_;std::array<std::unique_ptr<NativeRippleAnimation>,3> ripples_;QTimer commit_;QElapsedTimer press_time_;QRect from_,to_;qreal level_=1.;int selected_=-1,pressed_=-1,pending_=-1;
};

class NativeEmojiCategoryButton final : public QPushButton {
public:
    using QPushButton::QPushButton;
protected:
    void paintEvent(QPaintEvent*) override{QPainter p(this);icon().paint(&p,QRect((width()-24)/2,6,24,24));}
};

class NativeEmojiFooter final : public QWidget {
public:
    explicit NativeEmojiFooter(QWidget* parent):QWidget(parent),motion_(this){
        motion_.setObjectName("emojiFooterSelectionMotion");motion_.setDuration(400);motion_.setEasingCurve(QEasingCurve::OutCubic);
        connect(&motion_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){position_=value.toReal();update();});
    }
    void watch(QPushButton* button){connect(button,&QPushButton::toggled,this,[this,button](bool checked){if(checked)select(button->property("category").toInt());});}
protected:
    void resizeEvent(QResizeEvent* event) override{
        QWidget::resizeEvent(event);motion_.stop();const int single=std::max(1,(width()-6)/8);
        for(auto* button:findChildren<QPushButton*>("emojiCategory")){const int index=button->property("category").toInt();button->setGeometry(3+index*single,0,single,36);if(button->isChecked())selected_=index;}
        position_=selected_*single;update();
    }
    void paintEvent(QPaintEvent*) override{
        QPainter p(this);p.fillRect(rect(),native_theme_color("emojiPanCategories",QColor("#f7f7f7")));
        if(selected_>=0){const int single=std::max(1,(width()-6)/8);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);p.setBrush(native_theme_color("windowBgRipple",QColor("#e5e5e5")));p.drawRoundedRect(QRectF(3+qRound(position_)+(single-28)/2,4,28,28),8,8);}
    }
private:
    void select(int index){if(index==selected_)return;selected_=index;const qreal target=index*std::max(1,(width()-6)/8);motion_.stop();if(!isVisible()){position_=target;update();return;}motion_.setStartValue(position_);motion_.setEndValue(target);motion_.start();update();}
    NativeVariantAnimation motion_;qreal position_=0.;int selected_=-1;
};

static void updateEmojiCategoryIcons(QWidget* categories) {
    static const char* keys[]={"emoji_recent","emoji_smile","emoji_nature","emoji_food","emoji_activities","emoji_travel","emoji_objects","emoji_love"};
    // The legacy resolved map omits palette literals with a `|` fallback.
    // palette::compute uses #666666 by default, or an explicitly loaded
    // windowBoldFg in the bundled Day/Tinted/Night themes.
    const int scheme=int(design::active_theme_variant());
    const QColor selectedFallback(scheme==0?"#666666":scheme==1?"#222222":"#e9e8e8");
    for(auto* button:categories->findChildren<QPushButton*>("emojiCategory")) { const int category=button->property("category").toInt(); if(category>=0 && category<8) button->setIcon(desktop_assets::native_icon(keys[category],24,native_theme_color(button->isChecked()?"emojiSubIconFgActive":"emojiIconFg",button->isChecked()?selectedFallback:QColor("#999999")))); }
}

// SearchWithGroups uses a plain InputField, not a line edit. Each tab owns its
// document, including the native emoji objects, cursor and undo history.
class NativeEmojiSearchEdit final : public NativeTaggedTextEdit {
public:
    explicit NativeEmojiSearchEdit(QWidget* parent):NativeTaggedTextEdit(parent) {
        setFormattingEnabled(false);setPrivateMimeFormattingEnabled(false);
        setPrivateMimeReceptionEnabled(false);setNoNewlines(true);setMaximumLength(-1);
        setFrameShape(QFrame::NoFrame);setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);setLineWrapMode(QTextEdit::NoWrap);
        setViewportMargins(2,7,2,0);document()->setDocumentMargin(0);
        QFont f("Open Sans");f.setPixelSize(13);setFont(f);
        setStyleSheet("background:transparent;border:none;padding:0;");
        viewport()->setAutoFillBackground(false);setAccessibleName(tr("Search"));
    }
};

class NativeEmojiSearchBar final : public QWidget {
public:
    explicit NativeEmojiSearchBar(QWidget* parent):QWidget(parent),cross_(this) {
        setObjectName("emojiSearchBar");setFixedHeight(33);
        editor_=new NativeEmojiSearchEdit(this);editor_->installEventFilter(this);
        search_=new QPushButton(this);search_->setObjectName("emojiSearchFocus");
        search_->setAccessibleName(tr("Search"));search_->setFocusPolicy(Qt::NoFocus);
        clear_=new QPushButton(this);clear_->setObjectName("emojiSearchClear");
        clear_->setAccessibleName(tr("Clear search"));clear_->setFocusPolicy(Qt::NoFocus);
        for(auto* button:{search_,clear_}){button->setStyleSheet("background:transparent;border:none;");button->installEventFilter(this);}
        connect(search_,&QPushButton::clicked,this,[this]{editor_->setFocus(Qt::MouseFocusReason);});
        connect(clear_,&QPushButton::clicked,this,[this]{editor_->setFocus(Qt::MouseFocusReason);editor_->setPlainText({});});
        cross_.setDuration(150);cross_.setObjectName("emojiSearchClearMotion");
        connect(&cross_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){clear_level_=value.toReal();clear_->setVisible(filled_||clear_level_>0.);clear_->update();});
        connect(editor_,&QTextEdit::textChanged,this,[this]{
            const bool filled=!query().isEmpty();
            if(filled!=filled_){filled_=filled;cross_.stop();cross_.setStartValue(clear_level_);cross_.setEndValue(filled?1.:0.);cross_.start();}
            clear_->setEnabled(filled);layoutChildren();update();
            // MakeSearch subscribes to queryValue(), not the optional400ms
            // debouncedQueryValue() producer. Keep the actual caller immediate.
            publish();
        });
        clear_->setEnabled(false);
    }
    NativeTaggedTextEdit* editor() const{return editor_;}
    QString query() const{return editor_->toPlainText().trimmed();}
    void cancel(){editor_->setPlainText({});}
    std::function<void(QString)> queryChanged;
    std::function<void()> escaped;
protected:
    void resizeEvent(QResizeEvent* event) override{QWidget::resizeEvent(event);layoutChildren();}
    bool eventFilter(QObject* watched,QEvent* event) override {
        if(watched==editor_&&(event->type()==QEvent::FocusIn||event->type()==QEvent::FocusOut)&&property("qrForeground").value<QColor>().isValid()){update();search_->update();clear_->update();}
        if(watched==editor_ && event->type()==QEvent::KeyPress){
            auto* key=static_cast<QKeyEvent*>(event);
            if(key->key()==Qt::Key_Return || key->key()==Qt::Key_Enter){key->accept();return true;}
            if(key->key()==Qt::Key_Escape){auto callback=escaped;key->accept();if(callback)callback();return true;}
        }
        if(event->type()==QEvent::Paint && (watched==search_ || watched==clear_)){
            auto* target=static_cast<QWidget*>(watched);QPainter p(target);p.setRenderHint(QPainter::Antialiasing);
            const auto qrInk=property("qrForeground").value<QColor>();auto weak=qrInk;if(weak.isValid()&&!editor_->hasFocus())weak.setAlphaF(weak.alphaF()*.88);const auto ink=qrInk.isValid()?weak:native_theme_color(watched==search_?"emojiIconFg":"menuIconFg",QColor("#999999"));
            if(watched==search_)desktop_assets::application_grayscale_icon(":/controls/emoji_search_input",ink).paint(&p,QRect(7,-1,24,24));
            else if(clear_level_>0.){
                p.setOpacity(clear_level_);
                const auto scale=.3+.7*clear_level_,skip=scale*8+(1-scale)*13.5;
                const qreal left=1+skip,top=3+skip,size=27-2*skip,stroke=1/std::sqrt(2.);
                const std::array<QPointF,12> points{{{0,stroke},{stroke,0},{size/2,size/2-stroke},{size-stroke,0},{size,stroke},{size/2+stroke,size/2},{size,size-stroke},{size-stroke,size},{size/2,size/2+stroke},{stroke,size},{0,size-stroke},{size/2-stroke,size/2}}};
                p.translate(left+size/2,top+size/2);p.rotate(90*(1-clear_level_));p.translate(-size/2,-size/2);
                QPainterPath path;path.moveTo(points[0]);for(int index=1;index<12;++index)path.lineTo(points[index]);path.closeSubpath();p.fillPath(path,ink);
            }
            return true;
        }
        return QWidget::eventFilter(watched,event);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);
        auto qrInk=property("qrForeground").value<QColor>();auto fill=qrInk;if(fill.isValid())fill.setAlphaF(fill.alphaF()*(editor_->hasFocus()?.4:.2));p.setBrush(qrInk.isValid()?fill:native_theme_color("emojiPanHover",QColor(design::active_theme().hover)));p.drawRoundedRect(rect(),16.5,16.5);
        if(editor_->toPlainText().isEmpty()){p.setFont(editor_->font());auto weak=qrInk;if(weak.isValid())weak.setAlphaF(weak.alphaF()*.88);p.setPen(qrInk.isValid()?weak:native_theme_color("emojiPanHeaderFg",QColor("#999999")));p.drawText(QPoint(37,7+QFontMetrics(editor_->font()).ascent()),tr("Search"));}
    }
private:
    void layoutChildren(){const int left=filled_?31:33;editor_->setGeometry(left,0,std::max(1,width()-left-(filled_?33:0)),32);search_->setGeometry(0,0,33,33);clear_->setGeometry(width()-33,0,33,33);search_->raise();clear_->setVisible(filled_||clear_level_>0.);clear_->raise();}
    void publish(){const auto value=query();auto callback=queryChanged;if(callback)callback(value);}
    NativeEmojiSearchEdit* editor_=nullptr;QPushButton* search_=nullptr;QPushButton* clear_=nullptr;
    NativeVariantAnimation cross_;qreal clear_level_=0.;bool filled_=false;
};

// Source BoxShadow(defaultPanelAnimation): blur5,offset(0,1),opacity.25.
// The scalar blue-mask blur is the exact separable triangular kernel used by
// BlurLargeImage: floor weighted/(radius+1)^2 per pass (radius<=213).
class NativeEmojiPanelShadow final : public QWidget {
public:
    explicit NativeEmojiPanelShadow(QWidget* parent):QWidget(parent){setObjectName("emojiPanelShadow");setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_NoSystemBackground);setFocusPolicy(Qt::NoFocus);}
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);if(paintFrame&&paintFrame(p))return;
        const int scale=std::clamp(qCeil(devicePixelRatioF()),1,3);static std::array<QImage,3> caches;
        auto& image=caches[scale-1];if(image.isNull())image=native_panel_shadow_cache(scale);
        const auto box=rect().adjusted(10,10,-10,-10),outer=box.marginsAdded(QMargins(5,4,5,6));const int cw=std::max(0,outer.width()-26),ch=std::max(0,outer.height()-26);
        p.setOpacity(.25);
        const auto fill=[&](QRect target,QRect source){if(target.width()>0&&target.height()>0)p.drawImage(target,image,QRect(source.topLeft()*scale,source.size()*scale));};
        fill({outer.x(),outer.y(),13,12},{0,0,13,12});fill({outer.x()+13+cw,outer.y(),13,12},{15,0,13,12});
        fill({outer.x(),outer.y()+12+ch,13,14},{0,14,13,14});fill({outer.x()+13+cw,outer.y()+12+ch,13,14},{15,14,13,14});
        fill({outer.x()+13,outer.y(),cw,12},{13,0,2,12});fill({outer.x()+13,outer.y()+12+ch,cw,14},{13,14,2,14});
        fill({outer.x(),outer.y()+12,13,ch},{0,12,13,2});fill({outer.x()+13+cw,outer.y()+12,13,ch},{15,12,13,2});
    }
public:
    std::function<bool(QPainter&)> paintFrame;

};

NativeIntroCrossFadePart prepare_native_intro_crossfade_part(const NativeIntroCrossFadeData& data,int index,int other_line_width){
    NativeIntroCrossFadePart result;
    if(index<0||data.pixel_ratio<1)return result;
    int lineWidth=index<data.line_widths.size()?data.line_widths[index]:-1;
    if(lineWidth<0)lineWidth=other_line_width;
    const int ratio=data.pixel_ratio,fullWidth=data.full.width()/ratio;
    const int top=index*data.line_height+data.line_add_top;
    int left=0;
    if(data.alignment&Qt::AlignHCenter)left+=(fullWidth-lineWidth)/2;
    else if(data.alignment&Qt::AlignRight)left+=fullWidth-lineWidth;
    const auto rect=data.full.rect().intersected(QRect(left*ratio,top*ratio,lineWidth*ratio,data.font_height*ratio));
    if(!rect.isEmpty()){
        result.snapshot=QPixmap::fromImage(data.full.copy(rect));
        result.snapshot.setDevicePixelRatio(ratio);
    }
    result.position=data.position+QPoint(data.margin.left()+left,data.margin.top()+top);
    return result;
}

void paint_native_intro_crossfade(QPainter& p,const NativeIntroCrossFadePart& was,
    const NativeIntroCrossFadePart& now,QColor background,int pixel_ratio,
    qreal positionReady,qreal alphaWas,qreal alphaNow){
    if(pixel_ratio<1||!std::isfinite(positionReady)||!std::isfinite(alphaWas)||!std::isfinite(alphaNow))return;
    const auto interpolate=[](int a,int b,qreal progress){return qRound(a+(b-a)*progress);};
    auto &snapshotWas = was.snapshot;
	auto &snapshotNow = now.snapshot;
	if (snapshotWas.isNull() && snapshotNow.isNull()) {
		// This can happen if both labels have an empty line or if one
		// label has an empty line where the second one already ended.
		// In this case lineWidth is zero and snapshot is null.
		return;
	}

	p.save();
	const auto pixelRatio = pixel_ratio;
	auto positionWas = was.position;
	auto positionNow = now.position;
	auto left = interpolate(positionWas.x(), positionNow.x(), positionReady);
	auto topDelta = (snapshotNow.height() / pixelRatio) - (snapshotWas.height() / pixelRatio);
	auto widthDelta = (snapshotNow.width() / pixelRatio) - (snapshotWas.width() / pixelRatio);
	auto topWas = interpolate(positionWas.y(), positionNow.y() + topDelta, positionReady);
	auto topNow = topWas - topDelta;

	p.setOpacity(alphaWas);
	if (!snapshotWas.isNull()) {
		p.drawPixmap(left, topWas, snapshotWas);
		if (topDelta > 0) {
			p.fillRect(left, topWas - topDelta, snapshotWas.width() / pixelRatio, topDelta, background);
		}
		if (widthDelta > 0) {
			p.fillRect(left + (snapshotWas.width() / pixelRatio), topNow, widthDelta, snapshotNow.height() / pixelRatio, background);
		}
	}

	p.setOpacity(alphaNow);
	if (!snapshotNow.isNull()) {
		p.drawPixmap(left, topNow, snapshotNow);
		if (topDelta < 0) {
			p.fillRect(left, topNow + topDelta, snapshotNow.width() / pixelRatio, -topDelta, background);
		}
		if (widthDelta < 0) {
			p.fillRect(left + (snapshotNow.width() / pixelRatio), topWas, -widthDelta, snapshotWas.height() / pixelRatio, background);
		}
	}

    p.restore();
}

void paint_native_intro_content(QPainter& p,const QPixmap& snapshot,int content_left,
    int height,qreal alpha,qreal hidden){
    if(snapshot.isNull()||!std::isfinite(alpha)||!std::isfinite(hidden))return;
    const int ratio=std::max(1,qRound(snapshot.devicePixelRatio()));
    const int top=qRound(height-snapshot.height()/ratio+(snapshot.height()/ratio)*hidden);
    if(top>=height)return;
    p.save();p.setOpacity(alpha);
    p.drawPixmap(QPoint(content_left,top),snapshot,QRect(0,0,snapshot.width(),(height-top)*ratio));
    p.restore();
}

void paint_native_intro_cover(QPainter& p,const NativeIntroCoverArtwork& art,int width,int top,bool arriving_cover){
    const int ratio=std::max(1,qRound(art.gradient.devicePixelRatio()));
    const int coverHeight=top+208;
    if(width<=0||top>0||top< -208)return;
    p.save();
    if(coverHeight>0&&!art.gradient.isNull())p.drawPixmap(QRect(0,0,width,coverHeight),art.gradient,
        QRect(0,-top*ratio,art.gradient.width(),coverHeight*ratio));
    const auto logical=[](const QPixmap& pixmap){return QSize(pixmap.width()/std::max(1,qRound(pixmap.devicePixelRatio())),pixmap.height()/std::max(1,qRound(pixmap.devicePixelRatio())));};
    const auto leftSize=logical(art.left),rightSize=logical(art.right);
    int left=0,right=0;
    if(width<880){
        const int maxSkip=880-leftSize.width()-rightSize.width();
        const int skip=120+(maxSkip-120)*(width-380)/(880-380);
        const int outside=skip+leftSize.width()+rightSize.width()-width;
        left=-outside/2;right=-outside-left;
    }
    if(top<0){
        const qreal shown=qreal(coverHeight)/208;
        left=qRound(shown*(left+leftSize.width()))-leftSize.width();
        right=qRound(shown*(right+rightSize.width()))-rightSize.width();
    }
    p.drawPixmap(left,coverHeight-leftSize.height(),art.left);
    p.drawPixmap(width-right-rightSize.width(),coverHeight-rightSize.height(),art.right);
    int planeLeft=(width-202)/2-50;
    // Source float64(int48 / int38) intentionally divides before conversion.
    if(top<0&&!arriving_cover)planeLeft-=qRound(qreal(48/38)*top);
    for(const auto& layer:art.plane)p.drawPixmap(planeLeft,top+46,layer);
    p.restore();
}

bool paint_native_intro_slide(QPainter& painter,const QPixmap& departing,const QPixmap& arriving,QPoint origin,bool back,qreal progress){
    if(departing.isNull()||arriving.isNull()||!std::isfinite(progress))return false;
    progress=std::clamp(progress,qreal(0),qreal(1));
    const int ratio=std::max(1,qRound(departing.devicePixelRatio()));
    const auto& left=back?arriving:departing;const auto& right=back?departing:arriving;
    const int leftWidth=left.width()/ratio,rightWidth=right.width()/ratio;
    // Original animation_value.cpp easing, delta1; keep the arithmetic order.
    const auto easeIn=-(std::sqrt(1-progress*progress)-1);
    const auto t=progress-1;const auto easeOut=std::sqrt(1-t*t);
    const auto leftProgress=back?easeOut:easeIn,rightProgress=back?easeIn:easeOut;
    const auto leftAlpha=back?easeIn:1-easeOut,rightAlpha=back?1-easeOut:easeIn;
    const auto interpolate=[](int a,int b,qreal p){return qRound(a+(b-a)*p);};
    const int leftCoord=back?interpolate(-leftWidth,0,leftProgress):interpolate(0,-leftWidth,leftProgress);
    const int rightCoord=back?interpolate(0,rightWidth,rightProgress):interpolate(rightWidth,0,rightProgress);
    painter.save();painter.setOpacity(leftAlpha);painter.drawPixmap(origin+QPoint(leftCoord,0),left);
    painter.setOpacity(rightAlpha);painter.drawPixmap(origin+QPoint(rightCoord,0),right);painter.restore();return true;
}

bool paint_native_emoji_toggle_fade(QPainter& painter,const QPixmap& cache,QSize size,qreal opacity){
    if(cache.isNull()||size.isEmpty())return false;
    // Ui::FadeAnimation::paint with the factory's scale=.5 and opacity=1.
    painter.save();painter.setOpacity(opacity);painter.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform|QPainter::TextAntialiasing);
    const QRect target(-2*size.width(),-2*size.height(),5*size.width(),5*size.height());
    const qreal scale=opacity+(1.-opacity)*.5;
    const int x=qRound(-2*size.width()+(2*size.width())*scale),y=qRound(-2*size.height()+(2*size.height())*scale);
    painter.drawPixmap(target.marginsAdded(QMargins(x,y,x,y)),cache);painter.restore();return true;
}

struct NativeFieldEmojiToggle::Impl {
    explicit Impl(NativeFieldEmojiToggle* button):motion(button){motion.setObjectName("emojiToggleFocusFade");motion.setDuration(120);motion.setEasingCurve(QEasingCurve::Linear);}
    NativeVariantAnimation motion;QPixmap cache;QSize captured;bool enabled=false,target=true,capturing=false; qreal level=1.;Qt::FocusPolicy previous_focus=Qt::TabFocus;
};
NativeFieldEmojiToggle::NativeFieldEmojiToggle(QWidget* parent):QToolButton(parent),fade_(std::make_unique<Impl>(this)){
    setCursor(Qt::PointingHandCursor);setFocusPolicy(Qt::NoFocus);
    connect(&fade_->motion,&QVariantAnimation::valueChanged,this,[this](const QVariant& value){fade_->level=value.toReal();update();});
    connect(&fade_->motion,&QVariantAnimation::finished,this,[this]{fade_->cache={};if(fade_->enabled&&!fade_->target)hide();update();});
}
NativeFieldEmojiToggle::~NativeFieldEmojiToggle()=default;
void NativeFieldEmojiToggle::setFocusFadeEnabled(bool enabled){
    if(fade_->enabled==enabled)return;fade_->motion.stop();fade_->cache={};fade_->enabled=enabled;
    if(enabled){fade_->previous_focus=focusPolicy();setFocusPolicy(Qt::NoFocus);fade_->target=false;fade_->level=0.;hide();}
    else{setFocusPolicy(fade_->previous_focus);fade_->target=true;fade_->level=1.;show();}
    update();
}
void NativeFieldEmojiToggle::captureFade(){
    const int ratio=std::clamp(qCeil(devicePixelRatioF()),1,3);fade_->captured=size();
    QImage content(size()*ratio,QImage::Format_ARGB32_Premultiplied);content.setDevicePixelRatio(ratio);content.fill(Qt::transparent);
    fade_->capturing=true;{QPainter painter(&content);render(&painter,QPoint(),QRegion(),QWidget::DrawChildren|QWidget::IgnoreMask);}fade_->capturing=false;
    QImage wide(size()*5*ratio,QImage::Format_ARGB32_Premultiplied);wide.setDevicePixelRatio(ratio);wide.fill(Qt::transparent);
    {QPainter painter(&wide);painter.drawImage(QPoint(width()*2,height()*2),content);}fade_->cache=QPixmap::fromImage(wide);
}
void NativeFieldEmojiToggle::setFieldFocused(bool focused){
    if(!fade_->enabled||fade_->target==focused)return;
    fade_->target=focused;const qreal from=fade_->level;fade_->motion.stop();
    if(size().isEmpty())return;if(fade_->cache.isNull()||fade_->captured!=size())captureFade();
    show();fade_->motion.setStartValue(from);fade_->motion.setEndValue(focused?1.:0.);fade_->motion.start();update();
}
void NativeFieldEmojiToggle::paintEvent(QPaintEvent* event){
    if(!fade_->enabled||fade_->capturing||fade_->cache.isNull()){QToolButton::paintEvent(event);return;}
    QPainter painter(this);painter.fillRect(event->rect(),QColor(design::active_theme().surface));paint_native_emoji_toggle_fade(painter,fade_->cache,fade_->captured,fade_->level);
}
void NativeFieldEmojiToggle::resizeEvent(QResizeEvent* event){QToolButton::resizeEvent(event);if(fade_->enabled&&fade_->motion.state()!=QAbstractAnimation::Stopped&&fade_->captured!=size())captureFade();}

struct NativeEmojiPanel::Embedded {
    explicit Embedded(NativeEmojiPanel* panel):timer(panel),hide_timer(panel),reveal(panel),opacity(panel){
        shadow=new NativeEmojiPanelShadow(panel->parentWidget());shadow->hide();timer.setInterval(100);
        reveal.setObjectName("emojiPanelReveal");opacity.setObjectName("emojiPanelOpacity");
        reveal.setDuration(200);opacity.setDuration(200);reveal.setEasingCurve(QEasingCurve::Linear);opacity.setEasingCurve(QEasingCurve::Linear);
        QObject::connect(&timer,&QTimer::timeout,panel,[panel]{if(!panel->presentationContextValid())panel->hide();});
        hide_timer.setObjectName("emojiPanelHoverHide");hide_timer.setSingleShot(true);
        QObject::connect(&hide_timer,&QTimer::timeout,panel,[panel]{if(panel->embedded_&&panel->embedded_->hover_enabled&&!panel->isDocked()&&!(panel->embedded_->menu&&panel->embedded_->menu->isVisible()))panel->hideAnimated();});
        const auto update=[panel]{if(panel->embedded_&&panel->embedded_->shadow)panel->embedded_->shadow->update();};
        QObject::connect(&reveal,&QVariantAnimation::valueChanged,panel,update);QObject::connect(&opacity,&QVariantAnimation::valueChanged,panel,update);
        QObject::connect(&reveal,&QVariantAnimation::finished,panel,[panel]{if(panel->embedded_->opacity.state()==QAbstractAnimation::Stopped)panel->finishPresentation();});
        QObject::connect(&opacity,&QVariantAnimation::finished,panel,[panel]{if(panel->embedded_->hiding)panel->hide();else if(panel->embedded_->reveal.state()==QAbstractAnimation::Stopped)panel->finishPresentation();});
        shadow->paintFrame=[panel](QPainter& painter){auto& state=*panel->embedded_;if(state.capturing||!state.renderer)return false;
            const auto progress=state.reveal.state()==QAbstractAnimation::Stopped?1.:state.reveal.currentValue().toDouble();
            const auto level=state.opacity.state()==QAbstractAnimation::Stopped?1.:state.opacity.currentValue().toDouble();
            if(state.reveal.state()!=QAbstractAnimation::Stopped)state.renderer->paintFrame(painter,0,0,state.shadow->width(),progress,level);
            else {painter.setOpacity(level);painter.drawImage(QPoint(),state.cache);}
            return true;};
    }
    ~Embedded(){if(tracking_parent)tracking_parent->setMouseTracking(previous_tracking);delete shadow.data();}
    QPointer<NativeEmojiPanelShadow> shadow;QPointer<QWidget> return_focus,animation_focus,tracking_parent;QPointer<QMenu> menu;QRect anchor_in_parent;QTimer timer,hide_timer;
    NativeVariantAnimation reveal,opacity;std::unique_ptr<NativePanelAnimation> renderer;QImage cache;
    QVector<QPointer<QWidget>> children;bool capturing=false,hiding=false,docked=false,hover_enabled=false,previous_tracking=false,drop_down=false;int hover_region=0;QPoint hover_position;
    FieldPlacement field_placement=FieldPlacement::Automatic;
    bool anchor_fades=false;
    qreal height_ratio=.75;
    int min_content_height=278,max_content_height=640;
};

bool NativeEmojiPanel::setDesiredHeightValues(qreal ratio,int minimum,int maximum){
    if(mode_!=Mode::Full||!embedded_||!std::isfinite(ratio)||ratio<=0.||ratio>1.
        ||minimum<=0||maximum<minimum||maximum>QWIDGETSIZE_MAX-78)return false;
    const QPointer<NativeEmojiPanel> self(this);const bool visible=isVisible();
    if(visible)finishPresentation();
    if(!self||!embedded_)return false;
    embedded_->height_ratio=ratio;embedded_->min_content_height=minimum;embedded_->max_content_height=maximum;
    if(visible&&tracked_anchor_)showAt(tracked_anchor_);
    return bool(self);
}
void NativeEmojiPanel::setHoverEnabled(bool enabled){if(!embedded_)return;embedded_->hover_enabled=enabled;if(!enabled){embedded_->hide_timer.stop();embedded_->hover_region=0;}syncHoverTracking();}
void NativeEmojiPanel::setFieldAnchor(QWidget* anchor,FieldPlacement placement,bool anchorFades){
    if((mode_!=Mode::EmojiOnly&&mode_!=Mode::PeerTitle)||!embedded_)return;
    embedded_->field_placement=placement;
    embedded_->anchor_fades=anchorFades;
    if(tracked_anchor_)tracked_anchor_->removeEventFilter(this);
    if(tracked_window_)tracked_window_->removeEventFilter(this);
    tracked_anchor_=anchor;tracked_window_=anchor?anchor->window():nullptr;
    if(tracked_anchor_)tracked_anchor_->installEventFilter(this);
    if(tracked_window_)tracked_window_->installEventFilter(this);
}
bool NativeEmojiPanel::belongsToFieldOwner(const QWidget* owner) const{
    return embedded_&&!isDocked()&&isVisible()&&owner&&tracked_anchor_&&(tracked_anchor_==owner||owner->isAncestorOf(tracked_anchor_))&&selectionContextValid();
}
void NativeEmojiPanel::syncHoverTracking(){
    if(!embedded_)return;auto& state=*embedded_;const bool needed=state.hover_enabled&&!isDocked()&&isVisible();
    if(state.tracking_parent&&(!needed||state.tracking_parent!=parentWidget())){state.tracking_parent->setMouseTracking(state.previous_tracking);state.tracking_parent=nullptr;}
    if(needed&&!state.tracking_parent&&parentWidget()){state.tracking_parent=parentWidget();state.previous_tracking=parentWidget()->hasMouseTracking();parentWidget()->setMouseTracking(true);}
}
void NativeEmojiPanel::hoverAnchorEntered(QPoint point){
    if(!embedded_||!embedded_->hover_enabled||isDocked()||!isVisible())return;if(!selectionContextValid()){hide();return;}
    embedded_->hover_position=point;embedded_->hover_region=1;embedded_->hide_timer.stop();if(isHiding())startOpacity(false);
}
void NativeEmojiPanel::hoverAnchorLeft(QPoint point){
    if(!embedded_||!embedded_->hover_enabled||isDocked()||!isVisible())return;
    embedded_->hover_position=point;
    if(QRect(mapToGlobal(QPoint(-10,-10)),size()+QSize(20,20)).contains(point)){updateHoverPosition(point);return;}
    embedded_->hover_region=0;scheduleHoverLeave(true);
}
void NativeEmojiPanel::scheduleHoverLeave(bool fromAnchor){
    if(!embedded_||!embedded_->hover_enabled||isDocked()||!isVisible()||(embedded_->menu&&embedded_->menu->isVisible()))return;
    if(!fromAnchor&&(embedded_->reveal.state()!=QAbstractAnimation::Stopped||embedded_->opacity.state()!=QAbstractAnimation::Stopped)){hideAnimated();return;}
    if(fromAnchor&&embedded_->opacity.state()!=QAbstractAnimation::Stopped){hideAnimated();return;}
    embedded_->hide_timer.start(fromAnchor&&native_animation_allowed(NativeAnimationCategory::Interface)?0:300);
}
void NativeEmojiPanel::updateHoverPosition(QPoint point){
    if(!embedded_||!embedded_->hover_enabled||isDocked()||!isVisible())return;auto& state=*embedded_;state.hover_position=point;
    const auto anchor=QRect(parentWidget()->mapToGlobal(state.anchor_in_parent.topLeft()),state.anchor_in_parent.size());
    const bool anchorActive=!state.anchor_fades||!tracked_anchor_||tracked_anchor_->isVisible();
    const int next=anchorActive&&anchor.contains(point)?1:QRect(mapToGlobal(QPoint(-10,-10)),size()+QSize(20,20)).contains(point)?2:0;
    const int previous=std::exchange(state.hover_region,next);
    if(next){state.hide_timer.stop();if(isHiding())startOpacity(false);}
    else if(previous)scheduleHoverLeave(previous==1);
}

// TabbedPanel captures its final image before hiding children. The sibling
// paints the complete animation frame, including the original shadow padding.
void NativeEmojiPanel::startPresentation(){
    if(!embedded_||!isVisible()||isDocked())return;auto& state=*embedded_;finishPresentation();
    if(!native_animation_allowed(NativeAnimationCategory::Interface)||width()<32||height()<32)return;
    const int ratio=std::clamp(qCeil(devicePixelRatioF()),1,3);state.capturing=true;
    state.cache=QImage((size()+QSize(20,20))*ratio,QImage::Format_ARGB32_Premultiplied);state.cache.setDevicePixelRatio(ratio);state.cache.fill(Qt::transparent);
    {QPainter painter(&state.cache);state.shadow->render(&painter);painter.translate(10,10);render(&painter);}
    state.capturing=false;state.renderer=std::make_unique<NativePanelAnimation>(QColor(design::active_theme().surface),ratio,state.drop_down?NativePanelAnimation::Origin::TopRight:NativePanelAnimation::Origin::BottomRight,layoutDirection()==Qt::RightToLeft);
    QImage mask(QSize(24,24)*ratio,QImage::Format_ARGB32_Premultiplied);mask.fill(Qt::transparent);
    {QPainter painter(&mask);painter.setRenderHint(QPainter::Antialiasing);painter.setRenderHint(QPainter::SmoothPixmapTransform);painter.setPen(Qt::NoPen);painter.setBrush(Qt::white);painter.drawRoundedRect(0,0,24*ratio,24*ratio,8*ratio,8*ratio);}
    std::array<QImage,4> corners;for(int i=0;i<4;++i){corners[i]=mask.copy((i%2)*16*ratio,(i/2)*16*ratio,8*ratio,8*ratio);corners[i].setDevicePixelRatio(ratio);}
    state.renderer->setCornerMasks(corners);state.renderer->setFinalImage(QImage(state.cache),QRect(QPoint(10,10)*ratio,size()*ratio),8);state.renderer->start();
    const auto focus=QApplication::focusWidget();if(focus&&isAncestorOf(focus))state.animation_focus=focus;
    for(auto* child:findChildren<QWidget*>(QString(),Qt::FindDirectChildrenOnly))if(!child->isHidden()){state.children.push_back(child);child->hide();}
    state.shadow->raise();state.reveal.setStartValue(0.);state.reveal.setEndValue(1.);state.reveal.start();update();
}

void NativeEmojiPanel::finishPresentation(){
    if(!embedded_)return;auto& state=*embedded_;state.reveal.stop();state.opacity.stop();state.hiding=false;state.renderer.reset();state.cache={};
    const auto children=std::exchange(state.children,{});for(const auto& child:children)if(child)child->show();
    if(isVisible()&&state.animation_focus&&selectionContextValid()&&!QApplication::focusWidget())state.animation_focus->setFocus(Qt::OtherFocusReason);state.animation_focus=nullptr;
    if(tabs_)updateTab(); // Restore the current tab, not the animation snapshot tab.
    updateEmbeddedShadow();update();
}

bool NativeEmojiPanel::isHiding() const{return embedded_&&embedded_->hiding;}
void NativeEmojiPanel::hideAnimated(){if(!embedded_){hide();return;}if(!isVisible()||isHiding())return;if(!selectionContextValid()){hide();return;}startOpacity(true);}
void NativeEmojiPanel::startOpacity(bool hiding){
    if(!embedded_||!isVisible())return;auto& state=*embedded_;
    if(!native_animation_allowed(NativeAnimationCategory::Interface)){if(hiding)hide();else finishPresentation();return;}
    if(!state.renderer){startPresentation();if(!state.renderer){if(hiding)hide();return;}state.reveal.stop();}
    // anim::Simple::start restarts from the current value when interrupted.
    const auto from=state.opacity.state()==QAbstractAnimation::Stopped?(hiding?1.:0.):state.opacity.currentValue().toDouble();
    state.opacity.stop();state.hiding=hiding;state.opacity.setStartValue(from);state.opacity.setEndValue(hiding?0.:1.);state.opacity.start();
}


// QR reaction data is supplied by the peer/session adapter. It is separate
// from the ordinary Unicode picker catalogue and never invents custom media.
class NativeQrReactionCell final:public QPushButton {
public:
    using QPushButton::QPushButton;
    std::function<void(QPainter&)> draw;
protected:
    void paintEvent(QPaintEvent*)override{QPainter p(this);p.setRenderHint(QPainter::Antialiasing);if(draw)draw(p);}
};
class NativeQrPicksStrip final:public QWidget {
public:
    using QWidget::QWidget;
    std::function<void(QPainter&)> draw;
protected:
    void paintEvent(QPaintEvent*)override{QPainter p(this);p.setRenderHint(QPainter::Antialiasing);if(draw)draw(p);}
};
struct NativeEmojiPanel::QrReactions {
    explicit QrReactions(NativeEmojiPanel* owner):owner(owner),timer(owner),width(owner){
        clock.start();timer.setInterval(16);timer.setTimerType(Qt::PreciseTimer);
        scroll=new QScrollArea(owner);scroll->setObjectName("qrReactionScroll");scroll->setFrameShape(QFrame::NoFrame);scroll->setWidgetResizable(true);scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);scroll->setVerticalScrollBar(new NativeEmojiScrollBar(scroll));scroll->viewport()->setAutoFillBackground(false);scroll->viewport()->installEventFilter(owner);
        body=new QWidget;body->setObjectName("qrReactionBody");body->setAutoFillBackground(false);scroll->setWidget(body);
        search=new NativeEmojiSearchBar(body);search->editor()->setObjectName("qrReactionSearch");search->queryChanged=[this](QString value){query=std::move(value);rebuild();};search->escaped=[this]{if(this->owner->qrEscape)this->owner->qrEscape();};
        status=new QLabel(body);status->setObjectName("qrReactionStatus");status->setAlignment(Qt::AlignCenter);status->setWordWrap(true);
        footer=new QWidget(owner);footer->setObjectName("qrReactionFooter");footer->setAttribute(Qt::WA_NoSystemBackground);footer->setStyleSheet("background:transparent;border:0;");
        strip=new NativeQrPicksStrip(owner);strip->setObjectName("qrReactionPicks");strip->setAttribute(Qt::WA_TransparentForMouseEvents);strip->draw=[this](QPainter& p){paintStrip(p);};
        QObject::connect(&timer,&QTimer::timeout,owner,[this]{for(auto* cell:cells)cell->update();strip->update();if(clock.elapsed()-lastPick>=110&&width.state()!=QAbstractAnimation::Running)timer.stop();});
        width.setDuration(110);width.setEasingCurve(QEasingCurve::Linear);QObject::connect(&width,&QVariantAnimation::valueChanged,owner,[this]{strip->update();});
        refreshColors();rebuild();
    }
    NativeEmojiPanel* owner;QScrollArea* scroll=nullptr;QWidget* body=nullptr;NativeEmojiSearchBar* search=nullptr;QLabel* status=nullptr;NativeQrPicksStrip* strip=nullptr;QWidget* footer=nullptr;std::vector<NativeQrReactionCell*> groups;QHash<QString,int> groupTops;QString activeGroup;
    std::vector<NativeQrReactionItem> items;std::vector<NativeQrReactionCell*> cells;std::vector<QLabel*> headers;QStringList picks;QString query,error;bool loaded=false,layingOut=false;QColor ink=Qt::white;QElapsedTimer clock;QTimer timer;QVariantAnimation width;QHash<QString,qint64> shownAt;qint64 lastPick=-110;
    QColor alpha(double value)const{auto color=ink;color.setAlphaF(color.alphaF()*value);return color;}
    QImage imageFor(const NativeQrReactionItem& item,int side)const{if(!item.image.isNull())return item.image;if(item.key.startsWith("default:"))return desktop_assets::native_emoji_pixmap(item.key.mid(8),side,owner->devicePixelRatioF()).toImage();return {};}
    QImage imageFor(const QString& key,int side)const{const auto it=std::find_if(items.begin(),items.end(),[&](const auto& item){return item.key==key;});return it!=items.end()?imageFor(*it,side):key.startsWith("default:")?desktop_assets::native_emoji_pixmap(key.mid(8),side,owner->devicePixelRatioF()).toImage():QImage();}
    double pop(const QString& key)const{if(!shownAt.contains(key)||!native_animation_allowed(NativeAnimationCategory::Interface))return 1.;const auto value=std::clamp((clock.elapsed()-shownAt.value(key))/110.,0.,1.);return 1.-std::pow(1.-value,3.);}
    void refreshColors(){
        owner->setAttribute(Qt::WA_NoSystemBackground);owner->setAutoFillBackground(false);owner->setStyleSheet("background:transparent;border:none;padding:0;");scroll->setStyleSheet("QScrollArea,QWidget#qrReactionBody {background:transparent;border:0;}");
        search->setProperty("qrForeground",ink);auto palette=search->editor()->palette();palette.setColor(QPalette::Text,ink);search->editor()->setPalette(palette);search->update();status->setStyleSheet(QString("background:transparent;color:%1;font-family:'Open Sans';font-size:13px;").arg(alpha(.88).name(QColor::HexArgb)));
        for(auto* header:headers)header->setStyleSheet(QString("background:transparent;color:%1;font-family:'Open Sans';font-size:13px;").arg(ink.name()));
        scroll->verticalScrollBar()->setProperty("qrForeground",ink);strip->update();for(auto* cell:cells)cell->update();for(auto* group:groups)group->update();
    }
    void badge(QPainter& p,QRect area,int order,double shown){
        if(shown<=0.)return;const auto x=owner->layoutDirection()==Qt::RightToLeft?area.x()+6:area.x()+area.width()-6;const QRect disc(-7,-7,14,14);p.save();p.translate(x,area.y()+6);p.scale(shown,shown);p.setOpacity(p.opacity()*shown);p.setPen(Qt::NoPen);p.setBrush(QColor(0,0,0,153));p.drawEllipse(disc);p.setPen(Qt::white);QFont font("Open Sans");font.setPixelSize(11);font.setWeight(QFont::DemiBold);p.setFont(font);p.drawText(disc,Qt::AlignCenter,QString::number(order));p.restore();
    }
    void rebuild(){
        for(auto* cell:cells)delete cell;cells.clear();for(auto* label:headers)delete label;headers.clear();
        for(const auto& item:items){if(!query.isEmpty()&&!item.label.contains(query,Qt::CaseInsensitive)&&!item.key.contains(query,Qt::CaseInsensitive))continue;
            auto* cell=new NativeQrReactionCell(body);cell->setObjectName("qrReactionItem");cell->setProperty("reactionKey",item.key);cell->setProperty("reactionGroup",item.group);cell->setAccessibleName(item.label.isEmpty()?item.key:item.label);cell->setToolTip(cell->accessibleName());cell->setFocusPolicy(Qt::StrongFocus);cell->setCursor(Qt::PointingHandCursor);cell->setEnabled(item.selectable);cell->setStyleSheet("background:transparent;border:0;padding:0;");
            cell->draw=[this,cell,item](QPainter& p){const auto index=picks.indexOf(item.key);if(index>=0||cell->underMouse()||cell->isDown()||cell->hasFocus()){p.setPen(Qt::NoPen);p.setBrush(alpha(index>=0?.16:.08));p.drawRoundedRect(cell->rect(),8,8);}const auto image=imageFor(item,32);if(!image.isNull())p.drawImage(QRectF((cell->width()-32)/2.,(cell->height()-32)/2.,32,32),image);if(index>=0)badge(p,cell->rect(),index+1,pop(item.key));};
            QObject::connect(cell,&QPushButton::clicked,owner,[this,key=item.key]{if(owner->selectionContextValid()&&owner->qrReactionChosen)owner->qrReactionChosen(key);});cells.push_back(cell);cell->show();
        }
        for(auto* group:groups)delete group;groups.clear();QStringList names{QString()};for(const auto& item:items)if(!item.group.isEmpty()&&!names.contains(item.group))names.push_back(item.group);
        for(const auto& name:names){auto* button=new NativeQrReactionCell(footer);button->setObjectName("qrReactionGroup");button->setProperty("reactionGroup",name);button->setAccessibleName(name.isEmpty()?QStringLiteral("Recent"):name);button->setToolTip(button->accessibleName());button->setFocusPolicy(Qt::StrongFocus);button->setCursor(Qt::PointingHandCursor);button->setStyleSheet("background:transparent;border:0;padding:0;");
            button->draw=[this,button,name](QPainter& p){if(activeGroup==name||button->underMouse()){p.setPen(Qt::NoPen);p.setBrush(alpha(.16));p.drawRoundedRect(QRectF(1,4,28,28),8,8);}if(name.isEmpty())desktop_assets::native_icon("emoji_recent",24,ink).paint(&p,QRect(3,6,24,24));};
            QObject::connect(button,&QPushButton::clicked,owner,[this,name]{if(!owner->selectionContextValid())return;activeGroup=name;search->cancel();scroll->verticalScrollBar()->setValue(groupTops.value(name,0));for(auto* group:groups)group->update();});groups.push_back(button);button->show();}
        status->setText(!error.isEmpty()?error:!loaded?QStringLiteral("Loading…"):query.isEmpty()?QStringLiteral("No reactions available"):QStringLiteral("No matching emoji"));status->setVisible(cells.empty());layout();refreshColors();
    }
    void layout(){
        if(layingOut)return;layingOut=true;const auto reset=qScopeGuard([this]{layingOut=false;});
        footer->setGeometry(0,0,owner->width(),36);footer->raise();for(int i=0;i<int(groups.size());++i)groups[i]->setGeometry(3+i*30,0,30,36);scroll->setGeometry(8,36,std::max(0,owner->width()-8),std::max(0,owner->height()-36));search->setGeometry(1,11,std::max(0,body->width()-3),33);
        // Source defaultEmojiPan desired37, padding7/4 and verticalSub1.
        const int inner=std::max(1,body->width()+3),columns=std::max(1,inner/37),single=inner/columns,left=(inner-columns*single)/2;
        int top=49,column=0;QString group;groupTops.clear();groupTops[QString()]=0;
        for(auto* label:headers)delete label;headers.clear();
        for(auto* cell:cells){const auto next=cell->property("reactionGroup").toString();if(next!=group){if(column){top+=single-2;column=0;}group=next;groupTops[group]=top;if(!group.isEmpty()){auto* title=new QLabel(group,body);title->setStyleSheet(QString("background:transparent;color:%1;font-family:'Open Sans';font-size:13px;").arg(ink.name()));title->setGeometry(14,top+10,std::max(0,body->width()-28),20);title->show();headers.push_back(title);top+=33;}}
            cell->setGeometry(left+column*single,top,single,single-2);if(++column==columns){column=0;top+=single-2;}}
        if(column)top+=single-2;body->setMinimumHeight(std::max(scroll->viewport()->height(),top+7));status->setGeometry(14,49,std::max(0,body->width()-28),std::max(0,owner->height()-98));strip->setGeometry(0,owner->height()-18-44,owner->width(),44);strip->raise();
    }
    void setPicks(QStringList keys,bool animated){
        keys.removeAll(QString());keys.removeDuplicates();keys=keys.mid(0,6);if(picks==keys)return;const auto now=clock.elapsed();for(const auto& key:keys)if(!picks.contains(key)&&animated)shownAt[key]=now;lastPick=now;const auto from=width.state()==QAbstractAnimation::Running?width.currentValue().toDouble():18.+picks.size()*34.;picks=std::move(keys);width.stop();if(animated&&native_animation_allowed(NativeAnimationCategory::Interface)){width.setStartValue(from);width.setEndValue(18.+picks.size()*34.);width.start();timer.start();}else{shownAt.clear();timer.stop();}for(auto* cell:cells)cell->update();strip->update();
    }
    void paintStrip(QPainter& p){
        if(picks.isEmpty())return;const auto capsuleWidth=width.state()==QAbstractAnimation::Running?width.currentValue().toDouble():18.+picks.size()*34.;const QRectF capsule((strip->width()-capsuleWidth)/2.,0,capsuleWidth,44);QPainterPath clip;clip.addRoundedRect(capsule,22,22);p.fillPath(clip,alpha(.2));p.setClipPath(clip);p.setRenderHint(QPainter::SmoothPixmapTransform);
        for(int i=0;i<picks.size();++i){const auto size=26*pop(picks[i]);const auto image=imageFor(picks[i],26);if(!image.isNull())p.drawImage(QRectF(capsule.x()+9+17+i*34-size/2.,22-size/2.,size,size),image);}
    }
};


NativeEmojiPanel::NativeEmojiPanel(QWidget* parent,Mode mode)
    : QFrame(parent, mode==Mode::QrReactions?Qt::Widget:Qt::Popup | Qt::FramelessWindowHint),mode_(mode) {
    setObjectName("emojiPanelPopup");
    if(mode_==Mode::QrReactions){
        setAttribute(Qt::WA_DeleteOnClose,false);setFocusPolicy(Qt::StrongFocus);setAccessibleName(tr("QR code emoji"));qr_=std::make_unique<QrReactions>(this);return;
    }
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_TranslucentBackground);
    setAccessibleName(mode_!=Mode::Full ? tr("Emoji") : tr("Emoji, stickers and GIFs"));
    if (mode_ == Mode::EmojiStatus) {
        setAccessibleName(tr("Emoji Status"));
    }
    setFocusPolicy(Qt::StrongFocus);
    variant_picker_=new NativeEmojiVariantPicker(this);
    resize(360, 420);

    tabs_ = new NativeEmojiTabs(this);
    tabs_->setObjectName("emojiPanelTabs");
    tabs_->setExpanding(true);
    tabs_->setDrawBase(false);
    tabs_->addTab(tr("Emoji"));
    if(mode_==Mode::Full) { tabs_->addTab(tr("Stickers")); tabs_->addTab(tr("GIFs")); }
    tabs_->setVisible(mode_==Mode::Full);
    tabs_->setFixedHeight(43);

    scroll_ = new QScrollArea(this);
    scroll_->setObjectName("emojiPanelScroll");
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(true);
    scroll_->viewport()->installEventFilter(this);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget(scroll_);
    body->setObjectName("emojiPanelGrid");
    scroll_->setWidget(body);
    body->setAutoFillBackground(false);
    scroll_->viewport()->setAutoFillBackground(false);
    scroll_->setVerticalScrollBar(new NativeEmojiScrollBar(scroll_));
    scroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    connect(scroll_->verticalScrollBar(),&QScrollBar::valueChanged,this,[this]{updateCategoryFromScroll();});
    empty_ = new QLabel(this);
    empty_->setObjectName("emojiPanelEmpty");
    empty_->setTextFormat(Qt::PlainText);
    empty_->setAlignment(Qt::AlignCenter);
    empty_->setWordWrap(true);
    empty_->setMargin(20);

    if(mode_==Mode::Full){gifs_=new NativeGifPanel(this);gifs_->hide();stickers_=new NativeStickerPanel(this);stickers_->setObjectName("nativeStickerCatalog");stickers_->hide();}
    if (mode_ == Mode::EmojiStatus) {
        stickers_ = new NativeStickerPanel(this);
        stickers_->setObjectName("nativeStickerCatalog");
        stickers_->hide();
    }
    categories_ = new NativeEmojiFooter(this);
    categories_->setObjectName("emojiPanelCategories");
    const QStringList labels {tr("Recent"),tr("Emoji & People"),tr("Nature"),tr("Food & Drink"),tr("Activity"),tr("Travel and Places"),tr("Objects"),tr("Symbols and Flags")};
    for (int index = 0; index < labels.size(); ++index) {
        auto* button = new NativeEmojiCategoryButton(categories_); button->setToolTip(labels[index]); button->setIconSize(QSize(24,24));
        button->setObjectName("emojiCategory");
        button->setProperty("category", index);
        button->setAccessibleName(labels[index]);
        button->setCheckable(true);
        button->setAutoExclusive(true);
        button->setChecked(index == category_);
        button->setFixedHeight(36);
        static_cast<NativeEmojiFooter*>(categories_)->watch(button);
        connect(button, &QPushButton::clicked, this, [this, index] {
            scrollToCategory(index);
        });
    }
    categories_->setFixedHeight(36);
    connect(tabs_, &QTabBar::currentChanged, this, [this] { updateTab(); });
    if(mode_!=Mode::PeerTitle) {
        category_=0;
        for(int index=0;index<((mode_==Mode::Full||mode_==Mode::EmojiStatus)?3:1);++index){
            if (mode_ == Mode::EmojiStatus && index != 1) {
                continue;
            }
            auto* bar=new NativeEmojiSearchBar(index?this:body);searches_[index]=bar;
            bar->editor()->setObjectName(index==0?"emojiPanelSearch":index==1?"stickerPanelSearch":"gifPanelSearch");
            bar->escaped=[this]{if(!isDocked())close();};
            bar->queryChanged=[this,index](QString query){
                if(index==0){
                    if(variant_picker_)variant_picker_->hideFast();
                    emoji_search_query_=std::move(query);refreshKeywordSearch(true);
                    scroll_->verticalScrollBar()->setValue(0);
                }
                if(index==2&&gifs_)gifs_->setQuery(query);
                if(index==1&&stickers_)stickers_->setQuery(query);
                updateTab();
            };
        }
    }
    if(searches_[0])searches_[0]->editor()->installEventFilter(this);
    keyword_timer_=new QTimer(this);keyword_timer_->setInterval(250);
    connect(keyword_timer_,&QTimer::timeout,this,[this]{if(isVisible()&&tabs_->currentIndex()==0&&!emoji_search_query_.isEmpty())refreshKeywordSearch();});
    if (mode_ != Mode::EmojiStatus) {
        rebuildGrid();
    }
    updateTab();
}

NativeEmojiPanel::~NativeEmojiPanel() {
    if (qApp) {
        qApp->removeEventFilter(this);
    }
    if (tracked_anchor_) {
        tracked_anchor_->removeEventFilter(this);
    }
    if (tracked_window_) {
        tracked_window_->removeEventFilter(this);
    }
    if (parentWidget()) {
        parentWidget()->removeEventFilter(this);
    }
    for (auto* child : findChildren<QObject*>()) {
        child->removeEventFilter(this);
    }
    // Embedded teardown sends events while the panel's guards and anchors must still be alive.
    embedded_.reset();
}
void NativeEmojiPanel::setQrReactions(std::vector<NativeQrReactionItem> items,bool loaded,QString error){if(!qr_)return;qr_->items=std::move(items);qr_->loaded=loaded;qr_->error=std::move(error);qr_->rebuild();}
void NativeEmojiPanel::setQrPicks(QStringList keys,bool animated){if(qr_)qr_->setPicks(std::move(keys),animated&&isVisible());}
void NativeEmojiPanel::setQrColors(QColor foreground){if(!qr_||!foreground.isValid())return;qr_->ink=foreground;qr_->refreshColors();}


void NativeEmojiPanel::setEmbedded(bool enabled){
    if(qr_)return;
    if(enabled==bool(embedded_) || (enabled&&!parentWidget()))return;
    hide();
    if(enabled){setWindowFlags(Qt::Widget);setAttribute(Qt::WA_DeleteOnClose,false);setFocusPolicy(Qt::NoFocus);embedded_=std::make_unique<Embedded>(this);parentWidget()->installEventFilter(this);qApp->installEventFilter(this);}
    else{qApp->removeEventFilter(this);if(parentWidget())parentWidget()->removeEventFilter(this);embedded_.reset();setWindowFlags(Qt::Popup|Qt::FramelessWindowHint);setAttribute(Qt::WA_DeleteOnClose);setFocusPolicy(Qt::StrongFocus);}
    refreshVariantPreferences();
}

void NativeEmojiPanel::setSelectionGuard(std::function<bool()> guard){selection_guard_=std::move(guard);}
bool NativeEmojiPanel::selectionContextValid() const{const QPointer<NativeEmojiPanel> self(const_cast<NativeEmojiPanel*>(this));const auto check=selection_guard_;const bool valid=!check||check();return self&&valid;}
void NativeEmojiPanel::setPresentationGuard(std::function<bool()> guard){presentation_guard_=std::move(guard);}
bool NativeEmojiPanel::presentationContextValid() const{if(!isDocked()||!presentation_guard_)return selectionContextValid();const QPointer<NativeEmojiPanel> self(const_cast<NativeEmojiPanel*>(this));const auto check=presentation_guard_;const bool valid=check();return self&&valid;}
bool NativeEmojiPanel::isDocked() const{return embedded_&&embedded_->docked;}
void NativeEmojiPanel::setDocked(bool docked){
    if(mode_!=Mode::Full||!embedded_||embedded_->docked==docked)return;finishPresentation();if(variant_picker_)variant_picker_->hideFast();embedded_->docked=docked;
    if(docked)clearMask();else{QPainterPath outline;outline.addRoundedRect(QRectF(rect()),8.,8.);setMask(QRegion(outline.toFillPolygon().toPolygon()));}
    embedded_->hide_timer.stop();embedded_->hover_region=0;syncHoverTracking();updateEmbeddedShadow();updateTab();update();
}

void NativeEmojiPanel::setStickerProvider(NativeStickerProvider provider){
    if(!stickers_)return;const auto check=std::move(provider.valid);QPointer<NativeEmojiPanel> self(this);
    provider.valid=[self,check]{if(!self||self->isHiding()||!self->selectionContextValid())return false;return !check||check();};
    stickers_->setProperty("stickerProviderConfigured",true);stickers_->configure(std::move(provider));
}
void NativeEmojiPanel::setGifProvider(NativeGifProvider provider){
    if(!gifs_)return;const auto check=std::move(provider.valid);QPointer<NativeEmojiPanel> self(this);
    provider.valid=[self,check]{if(!self||self->isHiding()||!self->selectionContextValid())return false;const bool valid=!check||check();return self&&valid;};
    gifs_->setProperty("gifProviderConfigured",true);gifs_->configure(std::move(provider));
}
void NativeEmojiPanel::setKeywordSearchProvider(KeywordSearchProvider provider){keyword_provider_=std::move(provider);if(!qr_)refreshKeywordSearch(true);}
void NativeEmojiPanel::refreshKeywordSearch(bool force){
    if(qr_||!scroll_)return;const QPointer<NativeEmojiPanel> self(this);
    const bool eligible=!emoji_search_query_.isEmpty()&&keyword_provider_&&selectionContextValid();if(!self)return;
    NativeEmojiKeywordResults response;if(eligible){const auto provider=keyword_provider_;response=provider(emoji_search_query_);if(!self)return;}
    if(!force&&response==keyword_results_)return;
    keyword_results_=std::move(response);emoji_search_selected_=-1;
    if(variant_picker_)variant_picker_->hideFast();qDeleteAll(emoji_search_cells_);emoji_search_cells_.clear();
    QStringList tokens;const auto preferences=QSettings().value("emoji/variants").toMap();
    const int length=desktop_assets::native_emoji_length(emoji_search_query_);if(length>0)tokens.push_back(emoji_search_query_.left(length));
    if(keyword_results_.state==NativeEmojiKeywordResults::State::Ready)for(const auto& match:keyword_results_.matches){
        if(tokens.size()>=32)break;
        if(!match.token.isEmpty()&&desktop_assets::native_emoji_length(match.token)==match.token.size()&&!tokens.contains(match.token))tokens.push_back(match.token);
    }
    for(int index=0;index<tokens.size();++index){const bool literal=length>0&&index==0;auto* cell=makeEmojiCell(tokens[index],-1,index,literal?QVariantMap{}:preferences);cell->setProperty("emojiLiteralSearch",literal);cell->installEventFilter(this);emoji_search_cells_.push_back(cell);}
    setProperty("emojiKeywordState",int(keyword_results_.state));setProperty("emojiKeywordRevision",QVariant::fromValue<qulonglong>(keyword_results_.revision));
    updateTab();
}

void NativeEmojiPanel::finishSelection(QString token,QString variantBase){
    const QPointer<NativeEmojiPanel> self(this);if(!isVisible()||!selectionContextValid()){if(self&&!isDocked())hide();return;}
    if(!emoji_search_query_.isEmpty()){
        const int length=desktop_assets::native_emoji_length(emoji_search_query_);const auto literal=emoji_search_query_.left(length);
        const bool local=length>0&&(literal==token||desktop_assets::native_emoji_variants(literal).contains(token));
        if(!local){
            const auto provider=keyword_provider_;const auto fresh=provider?provider(emoji_search_query_):NativeEmojiKeywordResults{};if(!self)return;
            const bool present=std::any_of(fresh.matches.cbegin(),fresh.matches.cend(),[&](const auto& match){return match.token==token||desktop_assets::native_emoji_variants(match.token).contains(token);});
            if(!selectionContextValid()||fresh.state!=NativeEmojiKeywordResults::State::Ready||fresh.scope!=keyword_results_.scope||fresh.revision!=keyword_results_.revision||!present){refreshKeywordSearch(true);return;}
        }
    }
    if(!variantBase.isEmpty()){QSettings settings;auto choices=settings.value("emoji/variants").toMap();choices[variantBase]=token;settings.setValue("emoji/variants",choices);refreshVariantPreferences();}
    emit tokenSelected(token);if(self&&!embedded_)close();
}

QWidget* NativeEmojiPanel::makeEmojiCell(const QString& token,int section,int index,const QVariantMap& preferences){
    const auto variants=desktop_assets::native_emoji_variants(token);const auto base=variants.isEmpty()?token:variants.front();const auto preferred=preferences.value(base).toString();const bool hasPreferred=variants.contains(preferred);const auto selection=section==0||!hasPreferred?token:preferred;
    auto* cell=new NativeEmojiCell(selection,scroll_->widget(),variant_picker_,section<0||hasPreferred);cell->setObjectName("emojiToken");cell->setProperty("token",selection);cell->setProperty("sourceToken",token);cell->setProperty("baseToken",base);cell->setProperty("emojiSection",section);cell->setProperty("emojiIndex",index);cell->setProperty("emojiSearchResult",section<0);cell->setAccessibleName(selection);cell->setToolTip(selection);cell->setCursor(Qt::PointingHandCursor);if(embedded_)cell->setFocusPolicy(Qt::NoFocus);
    const auto glyph=desktop_assets::native_emoji_pixmap(selection,24,devicePixelRatioF());if(!glyph.isNull()){cell->setText({});cell->setIcon(QIcon(glyph));cell->setIconSize(QSize(24,24));}
    if(variants.size()>1)cell->setVariantCallback([this,cell,base,variants]{
        if(!selectionContextValid()){if(!isDocked())hide();return;}
        const auto usable=QRect(scroll_->viewport()->mapTo(this,QPoint()),scroll_->viewport()->size());
        variant_picker_->showFor(variants,cell,usable,cell->property("emojiColumn").toInt(),[guard=QPointer<NativeEmojiPanel>(this),base](const QString& selected){if(guard)guard->finishSelection(selected,base);});
    });
    connect(cell,&QPushButton::clicked,this,[this,cell]{finishSelection(cell->property("token").toString());});cell->show();return cell;
}

void NativeEmojiPanel::refreshVariantPreferences(){
    const auto preferences=QSettings().value("emoji/variants").toMap();
    auto cells=emoji_cells_;cells+=emoji_search_cells_;
    for(auto* widget:cells){auto* cell=static_cast<NativeEmojiCell*>(widget);const int section=cell->property("emojiSection").toInt();const auto base=cell->property("baseToken").toString();const auto variants=desktop_assets::native_emoji_variants(base);const auto preferred=preferences.value(base).toString();const bool chosen=variants.contains(preferred);cell->setPreferredVariant(chosen);cell->setFocusPolicy(embedded_?Qt::NoFocus:Qt::StrongFocus);if(section==0||cell->property("emojiLiteralSearch").toBool())continue;
        const auto token=chosen?preferred:cell->property("sourceToken").toString();if(token==cell->property("token").toString())continue;cell->setProperty("token",token);cell->setAccessibleName(token);cell->setToolTip(token);cell->setIcon(QIcon(desktop_assets::native_emoji_pixmap(token,24,devicePixelRatioF())));
    }
}

void NativeEmojiPanel::updateEmbeddedShadow(){if(embedded_&&embedded_->shadow){if(isDocked()){embedded_->shadow->hide();return;}embedded_->shadow->setGeometry(geometry().adjusted(-10,-10,10,10));if(embedded_->renderer&&!embedded_->capturing)embedded_->shadow->raise();else embedded_->shadow->stackUnder(this);embedded_->shadow->setVisible(isVisible());}}
void NativeEmojiPanel::moveEvent(QMoveEvent* event){QFrame::moveEvent(event);updateEmbeddedShadow();}
void NativeEmojiPanel::showEvent(QShowEvent* event){const QPointer<NativeEmojiPanel> self(this);QFrame::showEvent(event);if(keyword_timer_)keyword_timer_->start();if(!emoji_search_query_.isEmpty())refreshKeywordSearch();if(!self)return;if(embedded_){updateEmbeddedShadow();embedded_->timer.start();syncHoverTracking();}}
void NativeEmojiPanel::hideEvent(QHideEvent* event){
    if(keyword_timer_)keyword_timer_->stop();
    if(variant_picker_)variant_picker_->hideFast();
    if(embedded_&&embedded_->menu){const QPointer<NativeEmojiPanel> alive(this);const auto menu=embedded_->menu;embedded_->menu=nullptr;menu->close();if(!alive)return;}
    if(embedded_){embedded_->hide_timer.stop();embedded_->hover_region=0;finishPresentation();embedded_->timer.stop();syncHoverTracking();if(embedded_->shadow)embedded_->shadow->hide();const auto focus=QApplication::focusWidget();if(focus&&(focus==this||isAncestorOf(focus))&&embedded_->return_focus&&selectionContextValid())embedded_->return_focus->setFocus(Qt::OtherFocusReason);}
    QFrame::hideEvent(event);
}

void NativeEmojiPanel::setRecentTokensProvider(std::function<QStringList()> provider){recent_provider_=std::move(provider);}
void NativeEmojiPanel::setRecentTokens(QStringList tokens){
    tokens.removeAll(QString());tokens.removeDuplicates();tokens=tokens.mid(0,64);if(recent_==tokens)return;
    const int savedCategory=std::clamp(category_,0,7),savedOffset=scroll_->verticalScrollBar()->value(),savedTop=emoji_section_top_[savedCategory];
    if(embedded_&&embedded_->renderer)finishPresentation();
    recent_=std::move(tokens);if(variant_picker_)variant_picker_->hideFast();
    for(int index=emoji_cells_.size()-1;index>=0;--index)if(emoji_cells_[index]->property("emojiSection").toInt()==0){delete emoji_cells_[index];emoji_cells_.removeAt(index);}
    const auto preferences=QSettings().value("emoji/variants").toMap();for(int index=0;index<recent_.size();++index)emoji_cells_.push_back(makeEmojiCell(recent_[index],0,index,preferences));
    updateTab();if(emoji_search_query_.isEmpty())scroll_->verticalScrollBar()->setValue(savedOffset+emoji_section_top_[savedCategory]-savedTop);else refreshKeywordSearch();
}

void NativeEmojiPanel::rebuildGrid() {
    if(variant_picker_) variant_picker_->hideFast();
    qDeleteAll(emoji_cells_);emoji_cells_.clear();qDeleteAll(emoji_headers_);emoji_headers_.clear();
    const auto preferences=QSettings().value("emoji/variants").toMap();
    const QStringList titles{tr("Recent"),tr("Emoji & People"),tr("Nature"),tr("Food & Drink"),tr("Activity"),tr("Travel & Places"),tr("Objects"),tr("Symbols & Flags")};
    for(int section=0;section<8;++section) {
        auto* heading=new QLabel(titles[section],scroll_->widget());heading->setObjectName("emojiSectionHeader");heading->setProperty("emojiSection",section);heading->setAlignment(Qt::AlignLeft|Qt::AlignTop);heading->setTextFormat(Qt::PlainText);heading->setAttribute(Qt::WA_TransparentForMouseEvents);QFont headerFont("Open Sans");headerFont.setPixelSize(13);headerFont.setWeight(QFont::DemiBold);heading->setFont(headerFont);heading->setStyleSheet("background:transparent;color:"+native_theme_color("emojiPanHeaderFg",QColor("#999999")).name()+";");heading->setContentsMargins(0,10,0,0);heading->setVisible(section!=0);emoji_headers_.push_back(heading);
        const auto tokens=section==0?recent_:desktop_assets::native_emoji_category(section-1);
        for(int index=0;index<tokens.size();++index) {
            emoji_cells_.push_back(makeEmojiCell(tokens[index],section,index,preferences));
        }
    }
    layoutEmojiGrid();scrollToCategory(category_);updateTab();
}

void NativeEmojiPanel::layoutEmojiGrid() {
    if(!scroll_||emoji_layout_active_)return;QScopedValueRollback guard(emoji_layout_active_,true);
    const int viewportWidth=scroll_->viewport()->width();if(viewportWidth<=0)return;
    // EmojiListWidget::countDesiredHeight: margin7+7, padding7+4,
    // desired37 and verticalSizeSub1. Overflow is intentional: glyphs stay
    // within the viewport while the source hover area reaches the gutter.
    const int innerWidth=viewportWidth+3,columns=std::max(1,innerWidth/37),cellWidth=innerWidth/columns,cellHeight=std::max(1,cellWidth-2),left=(innerWidth-columns*cellWidth)/2;
    emoji_columns_=columns;setProperty("emojiColumns",columns);int top=mode_==Mode::PeerTitle?0:49;
    if(searches_[0])searches_[0]->setGeometry(1,11,std::max(1,viewportWidth-3),33);
    for(int section=0;section<8;++section){
        emoji_section_top_[section]=top;
        if(section && section<emoji_headers_.size()){emoji_headers_[section]->setGeometry(7,top,std::max(0,viewportWidth-7),33);top+=33;}
        int count=0;for(auto* cell:emoji_cells_)if(cell->property("emojiSection").toInt()==section){const int index=cell->property("emojiIndex").toInt();cell->setProperty("emojiColumn",index%columns);cell->setProperty("emojiColumns",columns);cell->setGeometry(left+(index%columns)*cellWidth,top+(index/columns)*cellHeight,cellWidth,cellHeight);++count;}
        top+=((count+columns-1)/columns)*cellHeight;emoji_section_end_[section]=top;
    }
    if(variant_picker_)variant_picker_->setSingleSize(QSize(cellWidth,cellHeight));
    if(!emoji_search_query_.isEmpty()){
        int count=0;
        for(auto* cell:emoji_search_cells_){const int index=count++;cell->setProperty("emojiColumn",index%columns);cell->setProperty("emojiColumns",columns);cell->setGeometry(left+(index%columns)*cellWidth,49+(index/columns)*cellHeight,cellWidth,cellHeight);cell->setVisible(tabs_->currentIndex()==0);}
        empty_->setVisible(tabs_->currentIndex()!=0||count==0);scroll_->widget()->setMinimumSize(viewportWidth,std::max(scroll_->viewport()->height(),49+((count+columns-1)/columns)*cellHeight+7));return;
    }

    const int lastTop=emoji_section_top_[7],lastHeight=emoji_section_end_[7]-lastTop;
    scroll_->widget()->setMinimumSize(viewportWidth,lastTop+std::max(lastHeight,std::max(0,scroll_->viewport()->height()-7))+7);
}

void NativeEmojiPanel::updateCategoryFromScroll() {
    if(emoji_layout_active_||tabs_->currentIndex()!=0||!emoji_search_query_.isEmpty())return;const int offset=scroll_->verticalScrollBar()->value();int selected=7;for(int section=0;section<8;++section)if(offset<emoji_section_end_[section]){selected=section;break;}category_=selected;
    for(auto* button:categories_->findChildren<QPushButton*>("emojiCategory"))button->setChecked(button->property("category").toInt()==selected);updateEmojiCategoryIcons(categories_);
}

void NativeEmojiPanel::scrollToCategory(int category) {
    if(searches_[0]&&!searches_[0]->query().isEmpty())searches_[0]->cancel();
    category_=std::clamp(category,0,7);if(variant_picker_)variant_picker_->hideFast();scroll_->verticalScrollBar()->setValue(category_==0?0:emoji_section_top_[category_]);
    for(auto* button:categories_->findChildren<QPushButton*>("emojiCategory"))button->setChecked(button->property("category").toInt()==category_);updateEmojiCategoryIcons(categories_);
}

void NativeEmojiPanel::updateTab() {
    if (mode_ == Mode::EmojiStatus) {
        tabs_->hide();
        categories_->hide();
        scroll_->hide();
        empty_->hide();
        searches_[1]->setGeometry(9, 11, std::max(1, width() - 19), 33);
        searches_[1]->show();
        stickers_->setGeometry(8, 49, std::max(1, width() - 16), std::max(1, height() - 49));
        stickers_->setVisible(stickers_->property("stickerProviderConfigured").toBool());
        return;
    }
    const bool emoji=tabs_->currentIndex()==0;
    const bool searching=emoji&&!emoji_search_query_.isEmpty();
    categories_->setVisible(emoji);scroll_->setVisible(emoji);empty_->setVisible(!emoji||searching);
    for(int index=0;index<3;++index)if(searches_[index])searches_[index]->setVisible(tabs_->currentIndex()==index);
    for(auto* cell:emoji_cells_)cell->setVisible(!searching);
    for(int index=0;index<emoji_headers_.size();++index)emoji_headers_[index]->setVisible(index!=0&&!searching);
    if(searching){
        if(keyword_results_.state==NativeEmojiKeywordResults::State::Ready)empty_->setText(nativePromoSourceLabel("lng_emoji_nothing_found"));
        else if(keyword_results_.state==NativeEmojiKeywordResults::State::Loading)empty_->setText(nativePromoSourceLabel("lng_contacts_loading"));
        else empty_->setText(keyword_results_.error.isEmpty()?tr("Emoji keyword search is unavailable for this account service."):keyword_results_.error);
    }
    else if(!emoji)empty_->setText(tabs_->currentIndex()==1?tr("No sticker provider is connected. Sticker search is unavailable."):tr("No GIF provider is connected. GIF search is unavailable."));
    const bool footerTop=mode_==Mode::PeerTitle||(embedded_&&mode_==Mode::EmojiOnly&&embedded_->drop_down);
    const int tabsTop=mode_==Mode::Full?42:0,top=footerTop?36:tabsTop,bottom=footerTop?0:36;
    tabs_->setGeometry(0,0,width(),43);categories_->setGeometry(0,footerTop?0:height()-36,width(),36);
    scroll_->setGeometry(8,top,std::max(1,width()-8),std::max(1,height()-top-bottom));
    for(int index=1;index<3;++index)if(searches_[index])searches_[index]->setGeometry(9,tabsTop+11,std::max(1,width()-19),33);
    empty_->setGeometry(8,tabsTop+49,std::max(1,width()-16),std::max(1,height()-tabsTop-49-bottom));
    layoutEmojiGrid();
    if(stickers_){const bool active=tabs_->currentIndex()==1&&stickers_->property("stickerProviderConfigured").toBool();auto area=empty_->geometry();area.setHeight(area.height()+bottom);stickers_->setGeometry(area);stickers_->setVisible(active);if(active)empty_->hide();}
    if(gifs_){const bool active=tabs_->currentIndex()==2&&gifs_->property("gifProviderConfigured").toBool();gifs_->setGeometry(empty_->geometry());gifs_->setVisible(active);if(active)empty_->hide();}
    if(mode_==Mode::Full)tabs_->raise();
}

void NativeEmojiPanel::showAt(const QRect& globalAnchor) {
    showAtImpl(globalAnchor,std::nullopt);
}
void NativeEmojiPanel::showAtImpl(const QRect& globalAnchor,std::optional<QRect> localAnchor) {
    const bool alreadyVisible=isVisible();
    if(!presentationContextValid())return;
    if(!alreadyVisible&&recent_provider_){const QPointer<NativeEmojiPanel> self(this);const auto provider=recent_provider_;const auto tokens=provider();if(!self||!selectionContextValid())return;setRecentTokens(tokens);if(!self)return;}
    refreshVariantPreferences();
    const auto variant=design::active_theme_variant(); const auto index=static_cast<int>(variant);
    const auto native=[variant](const char* value) { return design::colorize_theme_color(QColor(value),variant).name(); };
    const QString text=QString::fromLatin1(design::active_theme().text_primary),hover=QString::fromLatin1(design::active_theme().hover);
    const char* mutedColors[]={"#999999","#999999","#6c7883","#6c7278"};
    const char* categoryColors[]={"#f7f7f7","#f7f7f7","#17212b","#20262b"};
    const QString muted=native(mutedColors[index]),categories=native(categoryColors[index]);
    const QString active=index==2 ? native("#51a0e5") : index==3 ? native("#36cdb9") : QString::fromLatin1(design::native_settings_colors().active_text);
    setStyleSheet(QStringLiteral(
        "QFrame#emojiPanelPopup { border:none; }"
        "QWidget#emojiPanelGrid, QScrollArea#emojiPanelScroll, QWidget#emojiPanelCategories { background:transparent; border:none; }"
        "QWidget#emojiPanelCategories { background:%5; }"
        "QTabBar#emojiPanelTabs::tab { background:transparent; color:%1; border:none; padding:8px 12px; font-size:13px; }"
        "QTabBar#emojiPanelTabs::tab:selected { color:%4; border-bottom:2px solid %4; }"
        "QPushButton#emojiToken { background:transparent; border:none; border-radius:8px; padding:0; font-family:'Segoe UI Emoji'; font-size:24px; }"
        "QPushButton#emojiToken:hover, QPushButton#emojiToken:focus { background:%2; }"
        "QPushButton#emojiCategory { background:transparent; border:none; color:%3; padding:0; font-size:10px; }"
        "QPushButton#emojiCategory:checked { color:%4; }"
        "QPushButton#emojiCategory:hover, QPushButton#emojiCategory:focus { background:%2; border-radius:4px; }"
        "QLineEdit#emojiPanelSearch { background:%2; color:%1; border:none; border-radius:14px; padding:7px 12px; }"
        "QLabel#emojiPanelEmpty { background:transparent; color:%3; font-size:13px; }")
        .arg(text, hover, muted, active, categories));
    if(mode_==Mode::PeerTitle) categories_->setStyleSheet(QString("QWidget#emojiPanelCategories {background:%1;border:0;border-top-left-radius:8px;border-top-right-radius:8px;}").arg(categories));
    updateEmojiCategoryIcons(categories_);
    if(isDocked()){show();return;}
    auto* screen = QGuiApplication::screenAt(globalAnchor.center());
    if (!screen) screen = QGuiApplication::primaryScreen();
    const auto available = screen ? screen->availableGeometry() : QRect(globalAnchor.topLeft(), QSize(1000, 800));
    if(mode_==Mode::PeerTitle||mode_==Mode::EmojiStatus) {
        // TabbedPanel's selector surface, excluding its10px external shadow:
        // footer36 + radius8; content ratio1/min139/max278, parent-bounded.
        auto owner=parentWidget()?QRect(parentWidget()->mapToGlobal(QPoint()),parentWidget()->size()).intersected(available):available;
        if(owner.width()<21 || owner.height()<21) owner=available;
        const int surfaceWidth=std::max(1,std::min(345,owner.width()-20));
        const int outerWidth=surfaceWidth+20;
        const int outerTop = globalAnchor.bottom() + 1
            - (mode_ == Mode::EmojiStatus ? fontMetrics().height() / 2 : 0);
        const int content=44+std::clamp(owner.bottom()+1-outerTop-44-20,139,278);
        const int outerLeft=std::clamp(globalAnchor.left()+globalAnchor.width()*3-outerWidth,owner.left(),std::max(owner.left(),owner.right()+1-outerWidth));
        const int top=std::clamp(outerTop+10,owner.top()+10,std::max(owner.top()+10,owner.bottom()+1-content-10));
        resize(surfaceWidth,std::min(content,std::max(1,owner.height()-20)));
        if(embedded_){
            embedded_->anchor_in_parent=QRect(parentWidget()->mapFromGlobal(globalAnchor.topLeft()),globalAnchor.size());embedded_->drop_down=true;
            move(parentWidget()->mapFromGlobal(QPoint(outerLeft+10,top)));updateTab();
            show();raise();updateEmbeddedShadow();if(!alreadyVisible)startPresentation();else if(isHiding())startOpacity(false);
        }else{move(outerLeft+10,top);if(!alreadyVisible){show();raise();activateWindow();setFocus(Qt::PopupFocusReason);}}
        return;
    }
    if(embedded_){
        auto* owner=parentWidget();embedded_->anchor_in_parent=localAnchor?*localAnchor:QRect(owner->mapFromGlobal(globalAnchor.topLeft()),globalAnchor.size());
        const auto focus=QApplication::focusWidget();if(!alreadyVisible&&focus&&focus!=this&&!isAncestorOf(focus)&&focus->window()==window())embedded_->return_focus=focus;
        if(mode_==Mode::EmojiOnly){
            const auto anchor=embedded_->anchor_in_parent;
            embedded_->drop_down=embedded_->field_placement==FieldPlacement::Automatic&&anchor.top()<owner->height()/2;
            const int edge=embedded_->drop_down?anchor.bottom()+1:anchor.top();
            const int availableHeight=(embedded_->drop_down?owner->height()-edge:edge)-44;
            const int h=std::min(44+std::clamp(availableHeight-20,139,278),std::max(1,owner->height()-20));
            const int w=std::min(345,std::max(1,owner->width()-20));
            const int outerLeft=std::clamp(anchor.left()+anchor.width()*3-w-20,0,std::max(0,owner->width()-w-20));
            resize(w,h);move(outerLeft+10,std::clamp(embedded_->drop_down?edge+10:edge-10-h,0,std::max(0,owner->height()-h-10)));updateTab();
            show();raise();updateEmbeddedShadow();if(!alreadyVisible)startPresentation();else if(isHiding())startOpacity(false);return;
        }
        const int bottom=embedded_->anchor_in_parent.top(),margins=78;
        const int desired=margins+std::clamp(qRound(embedded_->height_ratio*(bottom-margins))-20,embedded_->min_content_height,embedded_->max_content_height);
        const int h=std::min(desired,std::max(1,owner->height()-20)),w=std::min(345,std::max(1,owner->width()-20));
        resize(w,h);move(std::max(0,owner->width()-10-w),std::clamp(bottom-10-h,0,std::max(0,owner->height()-h-10)));
        show();raise();updateEmbeddedShadow();if(!alreadyVisible)startPresentation();else if(isHiding())startOpacity(false);return;
    }
    // TabbedPanel::updateContentHeight:43px tabs minus the shared1px line,
    //36px footer,20px outer shadow padding and source0.75/278/640 bounds.
    // This widget paints the selector surface; external shadow padding is excluded.
    const auto ownerTop=parentWidget() ? parentWidget()->mapToGlobal(QPoint()).y() : available.top();
    const int bottom=std::max(0,globalAnchor.top()-std::max(ownerTop,available.top()));
    const int selectorMargins=42+36;
    const int desired=mode_==Mode::EmojiOnly ? 278 : selectorMargins+std::clamp(qRound(.75*(bottom-selectorMargins))-20,278,640);
    resize(std::min(345, available.width()),std::min(desired,available.height()));
    int x = globalAnchor.right() - width() + 1;
    int y = globalAnchor.top() - height() - 8;
    if (y < available.top()) y = globalAnchor.bottom() + 8;
    x = std::clamp(x, available.left(), std::max(available.left(), available.right() - width() + 1));
    y = std::clamp(y, available.top(), std::max(available.top(), available.bottom() - height() + 1));
    move(x, y);
    show();
    raise();
    activateWindow();
    setFocus(Qt::PopupFocusReason);
}

void NativeEmojiPanel::paintEvent(QPaintEvent*) {
    if(qr_)return;
    if(embedded_&&embedded_->renderer&&!embedded_->capturing)return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if(embedded_){painter.setPen(Qt::NoPen);painter.setBrush(QColor(design::active_theme().surface));painter.drawRoundedRect(QRectF(rect()),isDocked()?0.:8.,isDocked()?0.:8.);return;}
    painter.setPen(QPen(QColor(design::active_theme().border_subtle),1.));
    painter.setBrush(QColor(design::active_theme().surface));
    painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 8., 8.);
}

void NativeEmojiPanel::showAt(QWidget* anchor) {
    if(!anchor) return;
    if(tracked_anchor_!=anchor) {
        if(tracked_anchor_) tracked_anchor_->removeEventFilter(this);
        if(tracked_window_) tracked_window_->removeEventFilter(this);
        tracked_anchor_=anchor;tracked_window_=anchor->window();
        tracked_anchor_->installEventFilter(this);
        if(tracked_window_) tracked_window_->installEventFilter(this);
    }
    std::optional<QRect> localAnchor;
    if(embedded_&&mode_==Mode::Full){
        auto* owner=parentWidget();
        if(owner&&(anchor==owner||owner->isAncestorOf(anchor)))localAnchor=QRect(anchor->mapTo(owner,QPoint()),anchor->size());
    }
    showAtImpl(QRect(anchor->mapToGlobal(QPoint()),anchor->size()),localAnchor);
}

bool NativeEmojiPanel::eventFilter(QObject* watched,QEvent* event) {
    if(qr_){if(watched==qr_->scroll->viewport()&&event->type()==QEvent::Resize)QTimer::singleShot(0,this,[this]{if(qr_)qr_->layout();});return QFrame::eventFilter(watched,event);}
    if(isVisible()&&tabs_&&tabs_->currentIndex()==0&&!emoji_search_query_.isEmpty()&&!emoji_search_cells_.isEmpty()&&event->type()==QEvent::KeyPress){
        const bool editor=searches_[0]&&watched==searches_[0]->editor();const auto widget=qobject_cast<QWidget*>(watched);const int cellIndex=emoji_search_cells_.indexOf(widget);
        if(editor||cellIndex>=0){auto* key=static_cast<QKeyEvent*>(event);int next=emoji_search_selected_;const int columns=std::max(1,emoji_columns_);bool navigate=true;
            if(key->key()==Qt::Key_Down)next=next<0?0:next+columns;
            else if(key->key()==Qt::Key_Up)next=next<0?int(emoji_search_cells_.size())-1:next-columns;
            else if(!editor&&key->key()==Qt::Key_Left)next=cellIndex-1;
            else if(!editor&&key->key()==Qt::Key_Right)next=cellIndex+1;
            else navigate=false;
            if(navigate){emoji_search_selected_=std::clamp(next,0,int(emoji_search_cells_.size())-1);for(int index=0;index<emoji_search_cells_.size();++index){auto* cell=emoji_search_cells_[index];cell->setProperty("emojiKeyboardSelected",index==emoji_search_selected_);cell->update();}scroll_->ensureWidgetVisible(emoji_search_cells_[emoji_search_selected_],0,0);event->accept();return true;}
            if(editor&&(key->key()==Qt::Key_Return||key->key()==Qt::Key_Enter)){const int selected=std::clamp(emoji_search_selected_,0,int(emoji_search_cells_.size())-1);static_cast<QPushButton*>(emoji_search_cells_[selected])->click();event->accept();return true;}
        }
    }
    if(embedded_&&(mode_==Mode::EmojiOnly||mode_==Mode::PeerTitle)&&embedded_->hover_enabled&&watched==tracked_anchor_){
        if(event->type()==QEvent::Enter){showAt(tracked_anchor_);hoverAnchorEntered(static_cast<QEnterEvent*>(event)->globalPosition().toPoint());}
        else if(event->type()==QEvent::Leave){
            // A focus-faded toggle can leave while the user is typing in its
            // selector. Real pointer moves/window leaves still use the normal
            // outer-frame policy; cosmetic anchor loss alone must not close it.
            const auto focus=window()->focusWidget();const bool cosmetic=embedded_->anchor_fades&&focus&&(focus==this||isAncestorOf(focus));
            if(!cosmetic)hoverAnchorLeft(QCursor::pos());
        }
    }
    if(embedded_&&isVisible()){
        if(!presentationContextValid()){hide();return false;}
        if(embedded_->hover_enabled&&!isDocked()){
            const auto owned=[this](QObject* object){for(auto* owner=object;owner;owner=owner->parent())if(owner==this)return true;return false;};
            // QWidget::isAncestorOf stops at a window. QMenu is a popup window
            // while its QObject ownership still belongs to this selector.
            if(auto* menu=qobject_cast<QMenu*>(watched);menu&&owned(menu)){
                if(event->type()==QEvent::Show){embedded_->menu=menu;embedded_->hide_timer.stop();}
                else if(event->type()==QEvent::Hide){if(embedded_->menu==menu)embedded_->menu=nullptr;updateHoverPosition(QCursor::pos());if(!embedded_->hover_region)scheduleHoverLeave(false);}
            }
        }
        if(auto* widget=qobject_cast<QWidget*>(watched);widget&&widget->window()==window()){
            if(embedded_->hover_enabled&&!isDocked()){
                if(event->type()==QEvent::MouseMove)updateHoverPosition(static_cast<QMouseEvent*>(event)->globalPosition().toPoint());
                else if(event->type()==QEvent::Enter)updateHoverPosition(static_cast<QEnterEvent*>(event)->globalPosition().toPoint());
                else if(event->type()==QEvent::Leave&&(widget==this||widget==window()))updateHoverPosition(QCursor::pos());
            }
            if(event->type()==QEvent::MouseButtonPress){const auto point=static_cast<QMouseEvent*>(event)->globalPosition().toPoint();const auto anchor=QRect(parentWidget()->mapToGlobal(embedded_->anchor_in_parent.topLeft()),embedded_->anchor_in_parent.size());if(!QRect(mapToGlobal(QPoint()),size()).contains(point)&&!anchor.contains(point)){
                if (mode_ == Mode::EmojiStatus) {
                    hideAnimated();
                    return true;
                }
                if(!isDocked())hide();else if(variant_picker_)variant_picker_->dismiss();}}
            else if(event->type()==QEvent::KeyPress&&static_cast<QKeyEvent*>(event)->key()==Qt::Key_Escape){if(variant_picker_&&variant_picker_->active())variant_picker_->dismiss();else if(!isDocked())hide();else return QFrame::eventFilter(watched,event);event->accept();return true;}
            else if(event->type()==QEvent::Show&&qobject_cast<QDialog*>(widget)){if(!isDocked())hide();else if(variant_picker_)variant_picker_->dismiss();}
        }
    }
    if(scroll_ && watched==scroll_->viewport() && event->type()==QEvent::Resize) layoutEmojiGrid();
    if(variant_picker_ && variant_picker_->active() && watched==scroll_->viewport() && event->type()==QEvent::Wheel) return true;
    const auto watchedWidget=qobject_cast<QWidget*>(watched);
    // The outer-container panel is a sibling of the box. Scrolling/reordering
    // its field row changes global anchor geometry without moving the toggle
    // inside that row; follow those ancestor events through our app filter.
    const bool fieldAncestor=embedded_&&(mode_==Mode::EmojiOnly||mode_==Mode::PeerTitle)&&!isDocked()&&tracked_anchor_&&watchedWidget&&watchedWidget!=tracked_anchor_&&watchedWidget->isAncestorOf(tracked_anchor_);
    if((mode_==Mode::PeerTitle||embedded_) && (fieldAncestor || watched==tracked_anchor_ || watched==tracked_window_ || (embedded_&&watched==parentWidget()))) {
        if(event->type()==QEvent::Destroy || (fieldAncestor&&event->type()==QEvent::Hide) || (!isDocked()&&watched==tracked_anchor_ && event->type()==QEvent::Hide&&!(embedded_&&embedded_->anchor_fades))) close();
        else if(isVisible() && !anchor_update_pending_ && (event->type()==QEvent::Move || event->type()==QEvent::Resize)) {
            anchor_update_pending_=true;QTimer::singleShot(0,this,[this] {anchor_update_pending_=false;if(isVisible() && tracked_anchor_) showAt(QRect(tracked_anchor_->mapToGlobal(QPoint()),tracked_anchor_->size()));});
        }
    }
    return QFrame::eventFilter(watched,event);
}

void NativeEmojiPanel::keyPressEvent(QKeyEvent* event) {
    if(qr_&&event->key()==Qt::Key_Escape){if(qrEscape)qrEscape();event->accept();return;}
    if (event->key() == Qt::Key_Escape && (!isDocked()||(variant_picker_&&variant_picker_->active()))) { if(variant_picker_ && variant_picker_->active()) variant_picker_->dismiss(); else close(); event->accept(); }
    else QFrame::keyPressEvent(event);
}

void NativeEmojiPanel::resizeEvent(QResizeEvent* event) {
    if(qr_){QFrame::resizeEvent(event);qr_->layout();return;}
    if(embedded_&&embedded_->renderer)finishPresentation();
    QFrame::resizeEvent(event);
    if(scroll_) updateTab();
    QPainterPath outline;
    if(isDocked())clearMask();else{outline.addRoundedRect(QRectF(rect()), 8., 8.);setMask(QRegion(outline.toFillPolygon().toPolygon()));}
    updateEmbeddedShadow();
}

DesktopCaption::DesktopCaption(QMainWindow* window, QWidget* parent)
    : QWidget(parent ? parent : window), window_(window) {
    setObjectName("desktopCaption");
    setFixedHeight(24);
    setMouseTracking(true);
    auto* minimum = new CaptionButton(CaptionButton::Minimize, window, this);
    auto* maximum = new CaptionButton(CaptionButton::Maximize, window, this);
    auto* close = new CaptionButton(CaptionButton::Close, window, this);
    minimize_ = minimum; maximize_ = maximum; close_ = close;
    minimum->setAccessibleName(tr("Minimize")); minimum->setToolTip(tr("Minimize"));
    maximum->setAccessibleName(tr("Maximize or restore")); maximum->setToolTip(tr("Maximize or restore"));
    close->setAccessibleName(tr("Close")); close->setToolTip(tr("Close"));
    connect(minimum, &QToolButton::clicked, this, [this] { if (window_) window_->showMinimized(); });
    connect(maximum, &QToolButton::clicked, this, &DesktopCaption::toggleMaximized);
    connect(close, &QToolButton::clicked, this, [this] { if (window_) window_->close(); });
    if (window) connect(window, &QWidget::windowTitleChanged, this, [this] { update(); });
    if (window_) window_->setMouseTracking(true);
    qApp->installEventFilter(this);
}

DesktopCaption::~DesktopCaption() {
    qApp->removeEventFilter(this);
    if (resize_cursor_ && window_) window_->unsetCursor();
}

QSize DesktopCaption::sizeHint() const { return QSize(240, 24); }

void DesktopCaption::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    const bool callDark = window_ && window_->property("callPanelDark").toBool();
    const bool dark = callDark || palette().color(QPalette::Window).lightness() < 100;
    painter.fillRect(rect(), callDark ? QColor("#1b1f23")
        : dark ? QColor("#292e33") : QColor("#f0f0f0"));
    if (window_ && window_->property("uiPreview").toBool()) {
        QFont titleFont(font());
        titleFont.setPixelSize(11);
        titleFont.setWeight(QFont::Normal);
        painter.setFont(titleFont);
        painter.setPen(dark ? QColor("#aeb8c1") : QColor("#767e85"));
        const QRect label(8, 0, std::max(0, width() - 124), height());
        painter.drawText(label, Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetrics(titleFont).elidedText(window_->windowTitle(), Qt::ElideRight, label.width()));
    }
}

void DesktopCaption::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    minimize_->setGeometry(width() - 108, 0, 36, 24);
    maximize_->setGeometry(width() - 72, 0, 36, 24);
    close_->setGeometry(width() - 36, 0, 36, 24);
}

void DesktopCaption::toggleMaximized() {
    if (!window_) return;
    if (window_->isMaximized()) window_->showNormal();
    else window_->showMaximized();
}

void DesktopCaption::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        dragging_ = true;
        drag_origin_ = event->globalPosition().toPoint();
        event->accept();
    } else QWidget::mousePressEvent(event);
}

void DesktopCaption::mouseMoveEvent(QMouseEvent* event) {
    if (dragging_ && window_ && (event->buttons() & Qt::LeftButton)
        && (event->globalPosition().toPoint() - drag_origin_).manhattanLength() >= QApplication::startDragDistance()) {
        dragging_ = false;
        if (auto* handle = window_->windowHandle()) handle->startSystemMove();
        event->accept();
    } else QWidget::mouseMoveEvent(event);
}

void DesktopCaption::mouseReleaseEvent(QMouseEvent* event) {
    dragging_ = false;
    QWidget::mouseReleaseEvent(event);
}

void DesktopCaption::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        dragging_ = false;
        toggleMaximized();
        event->accept();
    } else QWidget::mouseDoubleClickEvent(event);
}

bool DesktopCaption::eventFilter(QObject* watched, QEvent* event) {
    if (watched == window_ && (event->type() == QEvent::WindowStateChange
        || event->type() == QEvent::PaletteChange || event->type() == QEvent::DynamicPropertyChange)) {
        if (resize_cursor_ && window_ && (window_->isMaximized() || window_->isFullScreen())) {
            window_->unsetCursor();
            resize_cursor_ = false;
        }
        update();
        maximize_->update();
        minimize_->update();
        close_->update();
    }
    auto* widget = qobject_cast<QWidget*>(watched);
    if (!window_ || !isVisible() || !(window_->windowFlags() & Qt::FramelessWindowHint)
        || window_->isMaximized() || window_->isFullScreen() || !widget
        || (widget != window_ && !window_->isAncestorOf(widget)))
        return QWidget::eventFilter(watched, event);
    if (event->type() == QEvent::MouseMove || event->type() == QEvent::MouseButtonPress) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        const auto point = window_->mapFromGlobal(mouse->globalPosition().toPoint());
        Qt::Edges edges;
        if (point.x() >= 0 && point.x() < 4) edges |= Qt::LeftEdge;
        if (point.x() < window_->width() && point.x() >= window_->width() - 4) edges |= Qt::RightEdge;
        if (point.y() >= 0 && point.y() < 4) edges |= Qt::TopEdge;
        if (point.y() < window_->height() && point.y() >= window_->height() - 4) edges |= Qt::BottomEdge;
        if (edges) {
            const bool horizontal = edges.testFlag(Qt::LeftEdge) || edges.testFlag(Qt::RightEdge);
            const bool vertical = edges.testFlag(Qt::TopEdge) || edges.testFlag(Qt::BottomEdge);
            const auto cursor = horizontal && vertical
                ? ((edges.testFlag(Qt::LeftEdge) == edges.testFlag(Qt::TopEdge))
                    ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor)
                : horizontal ? Qt::SizeHorCursor : Qt::SizeVerCursor;
            window_->setCursor(cursor);
            resize_cursor_ = true;
            if (event->type() == QEvent::MouseButtonPress && mouse->button() == Qt::LeftButton
                && window_->windowHandle() && window_->windowHandle()->startSystemResize(edges)) return true;
        } else if (resize_cursor_) {
            window_->unsetCursor();
            resize_cursor_ = false;
        }
    }
    return QWidget::eventFilter(watched, event);
}

NativeIndicatorMotion::NativeIndicatorMotion(QAbstractButton* button)
    :button_(button),animation_(button),ripple_(button),target_(button->isChecked()) {
    animation_.setObjectName("nativeIndicatorToggleAnimation"); animation_.setDuration(120); animation_.setEasingCurve(QEasingCurve::Linear); settle();
    connect(&animation_,&QVariantAnimation::valueChanged,this,[this] { button_->update(); });
    connect(button_,&QAbstractButton::toggled,this,[this](bool checked) { toggled(checked); });
    connect(button_,&QAbstractButton::released,this,[this] { ripple_.stop(); }); button_->installEventFilter(this);
}
void NativeIndicatorMotion::settle() { target_=button_->isChecked(); animation_.stop(); animation_.setStartValue(target_ ? 1. : 0.); animation_.setEndValue(target_ ? 1. : 0.); }
void NativeIndicatorMotion::toggled(bool checked) {
    target_=checked; animation_.stop();
    if(!button_->isVisible()) { settle(); return; }
    animation_.setStartValue(checked ? 0. : 1.); animation_.setEndValue(checked ? 1. : 0.); animation_.start();
}
qreal NativeIndicatorMotion::progress() {
    // Signal-blocked model synchronization still paints its real Qt state.
    if(target_!=button_->isChecked()) settle();
    return std::clamp(animation_.currentValue().toReal(),0.,1.);
}
bool NativeIndicatorMotion::eventFilter(QObject* watched,QEvent* event) {
    if(watched==button_) {
        if(event->type()==QEvent::MouseButtonPress && button_->isEnabled()) {
            const auto* mouse=static_cast<QMouseEvent*>(event); const auto mask=nativeIndicatorRect(button_,22).adjusted(-8,-8,8,8);
            if(mouse->button()==Qt::LeftButton && mask.contains(mouse->position().toPoint())) ripple_.start(mouse->position()-mask.topLeft(),QRectF(0,0,38,38));
        } else if(event->type()==QEvent::MouseButtonRelease) ripple_.stop();
        else if(event->type()==QEvent::Hide || (event->type()==QEvent::EnabledChange && !button_->isEnabled())) { ripple_.clear(); settle(); }
    }
    return QObject::eventFilter(watched,event);
}
void NativeIndicatorMotion::paintRipple(QPainter& painter,const QRect& indicator,qreal level) {
    const auto variant=design::active_theme_variant(); const int scheme=static_cast<int>(variant);
    const char* over[]={"#f1f1f1","#f1f1f1","#232e3c","#313b43"}; const char* active[]={"#e3f1fa","#e3f1fa","#1d2a39","#313b43"};
    const auto from=design::colorize_theme_color(QColor(over[scheme]),variant),to=design::colorize_theme_color(QColor(active[scheme]),variant);
    const QColor ink=button_->property("nativeCallDeviceRadio").toBool() ? QColor("#39424f") : QColor(qRound(from.red()+(to.red()-from.red())*level),qRound(from.green()+(to.green()-from.green())*level),qRound(from.blue()+(to.blue()-from.blue())*level));
    painter.save(); painter.translate(indicator.topLeft()-QPoint(8,8)); QPainterPath clip; clip.addEllipse(QRectF(0,0,38,38)); painter.setClipPath(clip,Qt::IntersectClip); ripple_.paint(painter,ink); painter.restore();
}

NativeCheckBox::NativeCheckBox(QWidget* parent):NativeCheckBox(QString(),parent) {}
NativeCheckBox::NativeCheckBox(const QString& text,QWidget* parent):QCheckBox(text,parent),motion_(std::make_unique<NativeIndicatorMotion>(this)) {}
NativeCheckBox::~NativeCheckBox()=default;
NativeRadioButton::NativeRadioButton(QWidget* parent):NativeRadioButton(QString(),parent) {}
NativeRadioButton::NativeRadioButton(const QString& text,QWidget* parent):QRadioButton(text,parent),motion_(std::make_unique<NativeIndicatorMotion>(this)) {}
NativeRadioButton::~NativeRadioButton()=default;

QSize NativeCheckBox::sizeHint() const { return nativeButtonSize(this, 22); }
QSize NativeCheckBox::minimumSizeHint() const { return sizeHint(); }
bool NativeCheckBox::hitButton(const QPoint& position) const { return rect().contains(position); }
void NativeCheckBox::paintEvent(QPaintEvent*) { paintNativeButton(this, 22, false, checkState(),motion_.get()); }

QSize NativeRadioButton::sizeHint() const { return nativeButtonSize(this, 22); }
QSize NativeRadioButton::minimumSizeHint() const { return sizeHint(); }
bool NativeRadioButton::hitButton(const QPoint& position) const { return rect().contains(position); }
void NativeRadioButton::nextCheckState() {
    if (!property("privacyPremiumLocked").toBool()) QRadioButton::nextCheckState();
}
void NativeRadioButton::paintEvent(QPaintEvent*) {
    paintNativeButton(this, 22, true, isChecked() ? Qt::Checked : Qt::Unchecked,motion_.get());
}

namespace {
// Same separable triangular weights and integer division as pinned
// lib_ui image_prepare.cpp BlurLargeImage. Background is reduced4x first.
QImage photoBlur(QImage image,int radius) {
    if(image.width()<=radius || image.height()<=radius) return image;
    image=image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w=image.width(),h=image.height(),div=(radius+1)*(radius+1);
    QImage horizontal(image.size(),image.format()),result(image.size(),image.format());
    const auto pass=[&](const QImage& input,QImage& output,bool across) {
        const auto* source=reinterpret_cast<const QRgb*>(input.constBits()); auto* target=reinterpret_cast<QRgb*>(output.bits());
        const int sourceStride=input.bytesPerLine()/4,targetStride=output.bytesPerLine()/4,len=across ? w : h,lines=across ? h : w;
        for(int line=0;line<lines;++line) {
            const auto sample=[&](int index) { index=std::clamp(index,0,len-1); return source[across ? line*sourceStride+index : index*sourceStride+line]; };
            int sum[3]={},incoming[3]={},outgoing[3]={};
            const auto channels=[](QRgb pixel,int* values) { values[0]=qRed(pixel); values[1]=qGreen(pixel); values[2]=qBlue(pixel); };
            for(int d=-radius;d<=radius;++d) { int values[3]; channels(sample(d),values); const int weight=radius+1-std::abs(d); for(int c=0;c<3;++c) { sum[c]+=values[c]*weight; (d>0 ? incoming[c] : outgoing[c])+=values[c]; } }
            for(int pos=0;pos<len;++pos) {
                target[across ? line*targetStride+pos : pos*targetStride+line]=qRgba(sum[0]/div,sum[1]/div,sum[2]/div,qAlpha(sample(pos)));
                int entering[3],leaving[3],center[3]; channels(sample(pos+radius+1),entering); channels(sample(pos-radius),leaving); channels(sample(pos+1),center);
                for(int c=0;c<3;++c) { sum[c]-=outgoing[c]; incoming[c]+=entering[c]; sum[c]+=incoming[c]; outgoing[c]+=center[c]-leaving[c]; incoming[c]-=center[c]; }
            }
        }
    };
    pass(image,horizontal,true); pass(horizontal,result,false);
    result.setDevicePixelRatio(image.devicePixelRatio()); return result;
}
// Connected text background adapted from Telegram Desktop690d9209 editor/scene/scene_item_text.cpp.
// Copyright Telegram Desktop contributors; GPL-3.0 (assets/native/LICENSE-GPL-3.0.txt).
struct PhotoTextLineRect {
	qreal left = 0;
	qreal top = 0;
	qreal right = 0;
	qreal bottom = 0;
	[[nodiscard]] qreal width() const { return right - left; }
};

QPainterPath photoTextBackground(
		const QTextLayout &layout,
		int contentWidth,
		int padding,
		qreal fontSize) {
	const auto linePadH = fontSize * (1. / 3.);
	const auto linePadV = fontSize * (1. / 8.);
	const auto cornerRadius = fontSize * (1. / 3.);
	const auto mergeRadius = cornerRadius * 1.5;
	const auto centerX = padding + contentWidth / 2.;

	auto rects = std::vector<PhotoTextLineRect>();
	for (auto i = 0; i < layout.lineCount(); ++i) {
		const auto line = layout.lineAt(i);
		const auto hw = qreal(line.naturalTextWidth()) / 2. + linePadH;
		rects.push_back({
			.left = centerX - hw,
			.top = padding + qreal(line.y()) - linePadV,
			.right = centerX + hw,
			.bottom = padding + qreal(line.y() + line.height()) + linePadV,
		});
	}

	if (rects.empty()) {
		return {};
	}
	if (rects.size() == 1) {
		auto path = QPainterPath();
		const auto &r = rects[0];
		path.addRoundedRect(
			QRectF(r.left, r.top, r.width(), r.bottom - r.top),
			cornerRadius,
			cornerRadius);
		return path;
	}

	for (auto i = 1; i < int(rects.size()); ++i) {
		rects[i - 1].bottom = rects[i].top;
	}

	for (auto i = 1; i < int(rects.size()); ++i) {
		auto traceback = false;
		if (std::abs(rects[i - 1].left - rects[i].left) < mergeRadius) {
			const auto v = std::min(rects[i - 1].left, rects[i].left);
			rects[i - 1].left = rects[i].left = v;
			traceback = true;
		}
		if (std::abs(rects[i - 1].right - rects[i].right) < mergeRadius) {
			const auto v = std::max(rects[i - 1].right, rects[i].right);
			rects[i - 1].right = rects[i].right = v;
			traceback = true;
		}
		if (traceback) {
			for (auto j = i; j >= 1; --j) {
				if (std::abs(rects[j - 1].left - rects[j].left)
					< mergeRadius) {
					const auto v = std::min(
						rects[j - 1].left,
						rects[j].left);
					rects[j - 1].left = rects[j].left = v;
				}
				if (std::abs(rects[j - 1].right - rects[j].right)
					< mergeRadius) {
					const auto v = std::max(
						rects[j - 1].right,
						rects[j].right);
					rects[j - 1].right = rects[j].right = v;
				}
			}
		}
	}

	struct V { qreal x, y; };
	auto verts = std::vector<V>();

	verts.push_back({ rects[0].left, rects[0].top });
	verts.push_back({ rects[0].right, rects[0].top });

	for (auto i = 1; i < int(rects.size()); ++i) {
		if (std::abs(rects[i].right - rects[i - 1].right) > 0.5) {
			verts.push_back({ rects[i - 1].right, rects[i].top });
			verts.push_back({ rects[i].right, rects[i].top });
		}
	}

	const auto last = int(rects.size()) - 1;
	verts.push_back({ rects[last].right, rects[last].bottom });
	verts.push_back({ rects[last].left, rects[last].bottom });

	for (auto i = last - 1; i >= 0; --i) {
		if (std::abs(rects[i].left - rects[i + 1].left) > 0.5) {
			verts.push_back({ rects[i + 1].left, rects[i + 1].top });
			verts.push_back({ rects[i].left, rects[i + 1].top });
		}
	}

	auto path = QPainterPath();
	const auto n = int(verts.size());
	for (auto i = 0; i < n; ++i) {
		const auto &prev = verts[(i + n - 1) % n];
		const auto &curr = verts[i];
		const auto &next = verts[(i + 1) % n];

		const auto dx1 = curr.x - prev.x;
		const auto dy1 = curr.y - prev.y;
		const auto len1 = std::sqrt(dx1 * dx1 + dy1 * dy1);

		const auto dx2 = next.x - curr.x;
		const auto dy2 = next.y - curr.y;
		const auto len2 = std::sqrt(dx2 * dx2 + dy2 * dy2);

		if (len1 < 0.1 || len2 < 0.1) {
			if (i == 0) {
				path.moveTo(curr.x, curr.y);
			} else {
				path.lineTo(curr.x, curr.y);
			}
			continue;
		}

		const auto r = std::min({
			cornerRadius,
			len1 / 2.,
			len2 / 2.,
		});
		const auto bx = curr.x - dx1 / len1 * r;
		const auto by = curr.y - dy1 / len1 * r;
		const auto ax = curr.x + dx2 / len2 * r;
		const auto ay = curr.y + dy2 / len2 * r;

		if (i == 0) {
			path.moveTo(bx, by);
		} else {
			path.lineTo(bx, by);
		}
		path.quadTo(curr.x, curr.y, ax, ay);
	}
	path.closeSubpath();
	return path;
}

class PhotoControl final : public QToolButton {
public:
    explicit PhotoControl(QString key,QWidget* parent):QToolButton(parent),key_(std::move(key)) {
        setFixedSize(48,48); setIconSize(QSize(32,32)); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::TabFocus);
        setStyleSheet("QToolButton {background:transparent;border:none;padding:0;min-width:48px;max-width:48px;min-height:48px;max-height:48px;}");
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        if(isDown()) { p.setPen(Qt::NoPen); p.setBrush(QColor(255,255,255,24)); p.drawEllipse(QRectF(4,4,40,40)); }
        const QColor ink=!isEnabled() ? QColor(255,255,255,38) : property("photoActive").toBool()
            ? design::colorize_theme_color(QColor(design::is_dark_theme() ? design::active_theme_variant()==design::ThemeVariant::Night ? "#79e8da" : "#6ab2f2" : "#168acd"),design::active_theme_variant())
            : QColor(255,255,255,!isEnabled() ? 38 : underMouse() ? 255 : 217);
        if(key_=="photo_crop_ratio") desktop_assets::native_icon(key_,23,ink).paint(&p,QRect(12,13,23,23));
        else desktop_assets::native_icon(key_,32,ink).paint(&p,QRect(8,8,32,32));
        if(hasFocus()) { p.setBrush(Qt::NoBrush); p.setPen(QPen(QColor(255,255,255,150),1,Qt::DotLine)); p.drawEllipse(QRectF(5,5,38,38)); }
    }
private:
    QString key_;
};
class PhotoEdgeControl final : public QPushButton {
public:
    PhotoEdgeControl(QString text,bool confirm,QWidget* parent):QPushButton(text,parent),confirm_(confirm) {
        QFont font("Open Sans"); font.setPixelSize(14); font.setWeight(QFont::DemiBold); setFont(font);
        const int width=QFontMetrics(font).horizontalAdvance(text)+52;
        setStyleSheet(QString("QPushButton {background:transparent;border:none;padding:0;font-size:14px;font-weight:600;min-width:%1px;max-width:%1px;min-height:48px;max-height:48px;}").arg(width));
        setFixedSize(width,48); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::TabFocus);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing); const QRectF inner(4,4,width()-8,40);
        if(isEnabled() && (underMouse() || isDown())) { p.setPen(Qt::NoPen); p.setBrush(QColor(0,0,0,24)); p.drawRoundedRect(inner,20,20); }
        const char* colors[]={"#4db8ff","#4db8ff","#70baf5","#66f7e4"};
        const auto ink=!isEnabled() ? QColor(255,255,255,60) : confirm_ ? design::colorize_theme_color(QColor(colors[int(design::active_theme_variant())]),design::active_theme_variant()) : QColor(Qt::white);
        QFont font("Open Sans"); font.setPixelSize(14); font.setWeight(QFont::DemiBold); p.setFont(font); p.setPen(ink); p.drawText(inner,Qt::AlignCenter,text());
        if(hasFocus()) { p.setBrush(Qt::NoBrush); p.setPen(QPen(QColor(255,255,255,150),1,Qt::DotLine)); p.drawRoundedRect(inner.adjusted(1,1,-1,-1),19,19); }
    }
private:
    bool confirm_;
};
class PhotoTextControl final : public QPushButton {
public:
    explicit PhotoTextControl(QWidget* parent):QPushButton("A",parent) {
        setFixedSize(42,42); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::TabFocus); setAutoDefault(false);
        setStyleSheet("QPushButton {background:transparent;border:none;padding:0;min-width:42px;max-width:42px;min-height:42px;max-height:42px;}");
    }
protected:
    void paintEvent(QPaintEvent*) override { QPainter p(this); QFont font("Open Sans"); font.setPixelSize(21); font.setWeight(QFont::DemiBold); p.setFont(font); p.setPen(QColor(255,255,255,underMouse() ? 255 : 217)); p.translate(0,3); p.drawText(rect(),Qt::AlignCenter,"A"); }
};
class PhotoBrushControl final : public QToolButton {
public:
    PhotoBrushControl(QString name,QWidget* parent):QToolButton(parent),name_(std::move(name)) {
        setFixedSize(28,28); setCheckable(true); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::TabFocus);
        setStyleSheet("QToolButton {background:transparent;border:none;padding:0;min-width:28px;max-width:28px;min-height:28px;max-height:28px;}");
        animation_.setDuration(350); animation_.setStartValue(0.); animation_.setEndValue(29.);
        QObject::connect(&animation_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { frame_=qRound(value.toReal()); update(); });
        QObject::connect(&animation_,&QVariantAnimation::finished,this,[this] { if(!underMouse()) { frame_=0; update(); } });
        selection_.setDuration(120); selection_.setEasingCurve(QEasingCurve::OutCirc);
        QObject::connect(this,&QToolButton::toggled,this,[this](bool value) { selection_.stop(); selection_.setStartValue(selected_); selection_.setEndValue(value ? 1. : 0.); selection_.start(); });
        QObject::connect(&selection_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { selected_=value.toReal(); update(); });
    }
protected:
    void enterEvent(QEnterEvent* event) override { QToolButton::enterEvent(event); animation_.stop(); animation_.start(); }
    void leaveEvent(QEvent* event) override { QToolButton::leaveEvent(event); if(animation_.state()!=QAbstractAnimation::Running) { frame_=0; update(); } }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        if(selected_>0) { p.setPen(QPen(QColor(255,255,255,qRound(89*selected_)),2)); p.setBrush(Qt::NoBrush); p.drawEllipse(QRectF(3,3,22,22)); }
        desktop_assets::native_photo_tool_icon(name_,frame_).paint(&p,QRect(4,4,20,20));
    }
private:
    void nextCheckState() override { if(!isChecked()) QToolButton::nextCheckState(); }
    QString name_; int frame_=0; qreal selected_=0; NativeVariantAnimation animation_,selection_;
};
class PhotoColorControl final : public QToolButton {
public:
    QColor color=QColor(234,39,57);
    bool spectrum=false;
    explicit PhotoColorControl(QWidget* parent,bool sample=false):QToolButton(parent) { const int side=sample ? 20 : 24; setFixedSize(side,side); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::TabFocus); setStyleSheet(QString("QToolButton {background:transparent;border:none;padding:0;min-width:%1px;max-width:%1px;min-height:%1px;max-height:%1px;}").arg(side)); }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        if(spectrum) {
            QConicalGradient gradient(QPointF(12,12),15);
            const QColor colors[]={QColor(235,75,75),QColor(255,165,0),QColor(255,255,0),QColor(143,206,0),QColor(0,255,255),QColor(96,128,228),QColor(238,130,238),QColor(235,75,75)};
            for(int i=0;i<8;++i) gradient.setColorAt(i/7.,colors[i]);
            p.setPen(QPen(QBrush(gradient),2)); p.setBrush(Qt::NoBrush); p.drawEllipse(QRectF(1,1,22,22));
            p.setPen(Qt::NoPen); p.setBrush(color); p.drawEllipse(QRectF(5,5,14,14));
        } else {
            const qreal half=isChecked() ? 1 : .5; p.setPen(QPen(Qt::white,half*2)); p.setBrush(color); p.drawEllipse(QRectF(rect()).adjusted(half,half,-half,-half));
        }
    }
};
class PhotoBrushSize final : public QWidget {
public:
    qreal ratio=.9;
    std::function<void(qreal)> changed;
    explicit PhotoBrushSize(QWidget* parent):QWidget(parent) {
        setStyleSheet("background:transparent;"); setFixedSize(87,280); setMouseTracking(true); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::TabFocus); setAccessibleName("Brush size"); setFocusPolicy(Qt::StrongFocus);
        expansion_.setEasingCurve(QEasingCurve::OutCirc);
        QObject::connect(&expansion_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { progress_=value.toReal(); update(); });
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing);
        const qreal center=27+23.5*progress_,topWidth=6+19*progress_-2,bottomWidth=6-2*progress_;
        const qreal topRadius=topWidth/2,bottomRadius=bottomWidth/2;
        const QRectF top(center-topRadius,25,topWidth,topWidth),bottom(center-bottomRadius,256-bottomWidth,bottomWidth,bottomWidth);
        QPainterPath shape; shape.moveTo(center-topRadius,25+topRadius); shape.arcTo(top,180,-180); shape.lineTo(center+bottomRadius,256-bottomRadius); shape.arcTo(bottom,0,-180); shape.lineTo(center-topRadius,25+topRadius); shape.closeSubpath();
        p.fillPath(shape,QColor(255,255,255,qRound(96+80*progress_)));
        const qreal y=254-std::clamp((ratio-.1)/.9,0.,1.)*218;
        const qreal radius=std::clamp(1+24*ratio,4.,25.)/2;
        p.setPen(Qt::NoPen); p.setBrush(QColor(244,244,244)); p.drawEllipse(QPointF(center,y),radius,radius);
    }
    void enterEvent(QEnterEvent*) override { expand(true); }
    void leaveEvent(QEvent*) override { if(!pressed_) expand(false); }
    void focusInEvent(QFocusEvent* event) override { QWidget::focusInEvent(event); expand(true); }
    void focusOutEvent(QFocusEvent* event) override { QWidget::focusOutEvent(event); if(!underMouse() && !pressed_) expand(false); }
    void mousePressEvent(QMouseEvent* event) override { if(event->button()==Qt::LeftButton) { pressed_=true; setFocus(); expand(true); change(event->position().y()); } }
    void mouseMoveEvent(QMouseEvent* event) override { if(pressed_) change(event->position().y()); }
    void mouseReleaseEvent(QMouseEvent*) override { pressed_=false; if(!underMouse() && !hasFocus()) expand(false); update(); }
    void keyPressEvent(QKeyEvent* event) override { if(event->key()==Qt::Key_Up || event->key()==Qt::Key_Down) { ratio=std::clamp(ratio+(event->key()==Qt::Key_Up ? .05 : -.05),.1,1.); if(changed) changed(ratio); update(); } else QWidget::keyPressEvent(event); }
private:
    bool pressed_=false;
    qreal progress_=0;
    NativeVariantAnimation expansion_;
    void expand(bool value) { expansion_.stop(); expansion_.setStartValue(progress_); expansion_.setEndValue(value ? 1. : 0.); expansion_.setDuration(qRound(200*std::abs((value ? 1. : 0.)-progress_))); expansion_.start(); }
    void change(qreal y) { ratio=std::clamp(1-(std::clamp(y,36.,254.)-36)/218,.1,1.); if(changed) changed(ratio); update(); }
};
class PhotoPalettePlus final : public QToolButton {
public:
    explicit PhotoPalettePlus(QWidget* parent):QToolButton(parent) { setFixedSize(20,20); setAccessibleName("Custom brush color"); setCursor(Qt::PointingHandCursor); setFocusPolicy(Qt::TabFocus); setStyleSheet("QToolButton {background:transparent;border:none;padding:0;min-width:20px;max-width:20px;min-height:20px;max-height:20px;}"); }
protected:
    void paintEvent(QPaintEvent*) override { QPainter p(this); p.setRenderHint(QPainter::Antialiasing); p.setPen(QPen(Qt::white,2,Qt::SolidLine,Qt::RoundCap)); p.drawLine(QPointF(3.5,10),QPointF(16.5,10)); p.drawLine(QPointF(10,3.5),QPointF(10,16.5)); }
};
class PhotoTextInput final : public QGraphicsTextItem {
public:
    std::function<void()> cancel,finish;
    PhotoTextInput() { setTextInteractionFlags(Qt::TextEditorInteraction); document()->setDocumentMargin(0); }
protected:
    void keyPressEvent(QKeyEvent* event) override { if(event->key()==Qt::Key_Escape && cancel) { cancel(); event->accept(); return; } QGraphicsTextItem::keyPressEvent(event); }
    void focusOutEvent(QFocusEvent* event) override { QGraphicsTextItem::focusOutEvent(event); if(finish && isVisible()) finish(); }
    void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override { event->accept(); }
};
class PhotoTextView final : public QGraphicsView {
public:
    std::function<void(QPointF)> outsideClick;
    explicit PhotoTextView(QWidget* parent):QGraphicsView(parent) {
        setFrameShape(QFrame::NoFrame); setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff); setAlignment(Qt::AlignLeft|Qt::AlignTop);
        setStyleSheet("QGraphicsView {background:transparent;border:none;padding:0;}"); setBackgroundBrush(Qt::NoBrush); viewport()->setAutoFillBackground(false); viewport()->setAttribute(Qt::WA_TranslucentBackground); setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
    }
protected:
    void mousePressEvent(QMouseEvent* event) override { if(event->button()==Qt::LeftButton && !itemAt(event->position().toPoint()) && outsideClick) { outsideClick(event->position()); event->accept(); return; } QGraphicsView::mousePressEvent(event); }
};
}

NativePhotoMenu::NativePhotoMenu(QWidget* parent):QMenu(parent) {
    setProperty("nativeWidgetMenu",true); setObjectName("photoTextMenu"); setAttribute(Qt::WA_TranslucentBackground); setWindowFlag(Qt::FramelessWindowHint);
    QFont f("Open Sans"); f.setPixelSize(13); setFont(f);
    setStyleSheet("QMenu {background:transparent;border:none;padding:8px 0;font-size:13px;} QMenu::item {min-height:18px;padding:8px 17px 8px 34px;} QMenu::separator {height:1px;margin:4px 0;}");
}
QSize NativePhotoMenu::sizeHint() const {
    int width=minimumWidth(),height=16;
    for(auto* action:actions()) { if(!action->isVisible()) continue; if(action->isSeparator()) height+=9; else { width=std::max(width,fontMetrics().horizontalAdvance(action->text())+71); height+=fontMetrics().height()+16; } }
    return QSize(width,height);
}
void NativePhotoMenu::paintEvent(QPaintEvent*) {
    QPainter p(this); p.setRenderHint(QPainter::Antialiasing); QPainterPath clip; clip.addRoundedRect(QRectF(rect()),8,8); p.setClipPath(clip);
    const auto bg=native_theme_color("groupCallMenuBg",QColor("#292d33")),over=native_theme_color("groupCallMenuBgOver",QColor("#343940"));
    p.fillRect(rect(),bg); p.setFont(font());
    for(auto* action:actions()) {
        if(!action->isVisible()) continue; auto row=actionGeometry(action); row.setLeft(0); row.setRight(width()-1);
        if(action->isSeparator()) { p.fillRect(0,row.center().y(),width(),1,over); continue; }
        if(action==activeAction()) p.fillRect(row,over);
        action->icon().paint(&p,QRect(15,row.y()+5,24,24)); p.setPen(native_theme_color(action->isEnabled()?"groupCallMembersFg":"groupCallMemberNotJoinedStatus",action->isEnabled()?QColor(Qt::white):QColor("#91979e")));
        p.drawText(QRect(54,row.y()+8,std::max(0,width()-71),fontMetrics().height()),Qt::AlignLeft|Qt::AlignVCenter,action->text());
    }
}

struct NativePhotoEditor::Impl {
    NativePhotoEditor* q;
    QImage image,background;
    QRectF crop,paint;
    bool circularCrop=true;
    bool fixedAspect=false;
    qreal cropRatio=0,originalRatio=1;
    int mediaQuarterTurns=0;
    bool videoCropOnly=false,videoFlipped=false;
    int videoRotation=0;
    qreal scale=1;
    QWidget* bar=nullptr;
    QLabel* about=nullptr;
    QPushButton* cancel=nullptr;
    QPushButton* apply=nullptr;
    PhotoControl* flip=nullptr;
    PhotoControl* rotate=nullptr;
    PhotoControl* drawing=nullptr;
    PhotoControl* ratio=nullptr;
    QWidget* paintTop=nullptr;
    QWidget* paintBottom=nullptr;
    QWidget* tools=nullptr;
    QWidget* palette=nullptr;
    PhotoControl* undo=nullptr;
    PhotoControl* redo=nullptr;
    PhotoColorControl* color=nullptr;
    PhotoBrushSize* brushSize=nullptr;
    PhotoTextInput* text=nullptr;
    PhotoTextView* textView=nullptr;
    QPointF textAnchor;
    QPointF textOrigin;
    QSizeF textExportSize;
    QColor textColor;
    int editingText=-1;
    int textGeneration=0;
    bool layingOutText=false;
    QVector<PhotoBrushControl*> brushButtons;
    QVector<PhotoColorControl*> paletteButtons;
    QVector<QWidget*> paintControls;
    struct Stroke { int tool=0; QColor color; qreal width=1; QVector<QPointF> points; QString text; QSizeF textSize; QSize canvas; QImage texture,raster; QRect rasterRect; QTransform transform; int z=0; bool removed=false; int textStyle=0; };
    QVector<Stroke> strokes,savedStrokes;
    int position=0,savedPosition=0,tool=0;
    bool painting=false,stroking=false;
    QColor colors[5]={QColor(234,39,57),QColor(252,150,77),QColor(252,222,101),Qt::black,Qt::black};
    qreal sizes[5]={.9,.9,.9,.9,.9};
    QImage layer,strokeBefore;
    QVector<QImage> displayRasters;
    QVector<int> paintOrder;
    int selectedText=-1,textDrag=0,lastZ=0;
    QPointF textDragOrigin;
    QTransform textDragTransform;
    QVector<Stroke> strokeHistoryBefore;
    int drag=0;
    QPointF origin;
    QRectF startCrop;
    QRectF textRect(int index) const { const auto& item=strokes[index]; return QRectF(item.points.front(),item.textSize); }
    void selectText(int index) {
        selectedText=index;
        color->color=index>=0 ? strokes[index].color : colors[tool]; color->setEnabled(index>=0 || tool<3); color->update();
        for(auto* button:brushButtons) button->setVisible(index<0 && !text->isVisible());
        brushSize->setVisible(painting && index<0 && !text->isVisible()); q->update();
    }
    int textHandle(QPointF point) const {
        if(selectedText<0 || selectedText>=position) return 0;
        const auto rect=textRect(selectedText); const auto& transform=strokes[selectedText].transform;
        for(int side=0;side<2;++side) { const auto center=transform.map(QPointF(side ? rect.right() : rect.left(),rect.center().y())); const qreal half=5/scale; if(QRectF(center-QPointF(half,half),QSizeF(half*2,half*2)).contains(point)) return side+2; }
        return 0;
    }
    int textAt(QPointF point) const {
        for(auto it=paintOrder.crbegin();it!=paintOrder.crend();++it) { const auto& item=strokes[*it]; if(!item.text.isEmpty() && textRect(*it).contains(item.transform.inverted().map(point))) return *it; }
        return -1;
    }
    static QPainterPath strokePath(const Stroke& stroke) {
        QPainterPath path; if(stroke.points.isEmpty()) return path;
        path.moveTo(stroke.points.front()); for(int i=1;i<stroke.points.size();++i) path.lineTo(stroke.points[i]);
        if(stroke.tool==1 && stroke.points.size()>1) {
            const auto end=stroke.points.back(); QPointF before=stroke.points.front();
            for(int i=stroke.points.size()-2;i>=0;--i) if(QLineF(stroke.points[i],end).length()>=stroke.width*1.5) { before=stroke.points[i]; break; }
            const qreal angle=std::atan2(end.y()-before.y(),end.x()-before.x());
            for(qreal offset:{-.4537856055,.4537856055}) { path.moveTo(end); path.lineTo(end-QPointF(std::cos(angle+offset),std::sin(angle+offset))*stroke.width*2.5); }
        }
        return path;
    }
    static QPainterPath strokeArea(const Stroke& stroke) {
        QPainterPathStroker stroker; stroker.setWidth(stroke.width); stroker.setCapStyle(Qt::RoundCap); stroker.setJoinStyle(Qt::RoundJoin);
        auto area=stroker.createStroke(strokePath(stroke));
        if(stroke.points.size()==1) area.addEllipse(stroke.points.front(),stroke.width/2,stroke.width/2);
        return area;
    }
    static qreal brightness(QColor color) { return (color.red()*.2126+color.green()*.7152+color.blue()*.0722)/255.; }
    static QColor textInk(QColor color,int style) { return style==1 ? QColor(brightness(color)>=.721 ? Qt::black : Qt::white) : color; }
    static QSizeF textMetrics(const Stroke& stroke,QTextLayout& layout,int& padding,int& contentWidth) {
        padding=stroke.textStyle ? int(stroke.width*.4) : 0;
        auto option=layout.textOption(); option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere); layout.setTextOption(option);
        const int maximum=std::max(20,int(std::min(stroke.canvas.width(),stroke.canvas.height())*.8)-padding*2);
        layout.beginLayout(); qreal y=0,maxWidth=0;
        while(true) { auto line=layout.createLine(); if(!line.isValid()) break; line.setLineWidth(maximum); line.setPosition(QPointF(0,y)); y+=line.height(); maxWidth=std::max(maxWidth,line.naturalTextWidth()); }
        layout.endLayout(); contentWidth=std::max(20,int(std::ceil(maxWidth))); return QSizeF(contentWidth+padding*2,std::ceil(y)+padding*2);
    }
    static void updateTextGeometry(Stroke& stroke,bool preserveWidth,qreal targetWidth=0) {
        const QRectF previous(stroke.points.front(),stroke.textSize); const auto center=previous.center();
        QFont font("Open Sans"); font.setPixelSize(std::max(1,int(stroke.width))); font.setWeight(QFont::DemiBold); QString processed=stroke.text; processed.replace(QChar('\n'),QChar::LineSeparator); QTextLayout layout(processed,font); int padding=0,contentWidth=0;
        const auto size=textMetrics(stroke,layout,padding,contentWidth); stroke.points={center-QPointF(size.width()/2,size.height()/2)}; stroke.textSize=size;
        if(preserveWidth && size.width()>0 && previous.width()>0) { const qreal ratio=(targetWidth>0 ? targetWidth : previous.width())/size.width(); stroke.transform=QTransform::fromTranslate(-center.x(),-center.y())*QTransform::fromScale(ratio,ratio)*QTransform::fromTranslate(center.x(),center.y())*stroke.transform; }
        stroke.raster={};
    }
    void rasterize(Stroke& stroke) {
        if(stroke.points.isEmpty() || stroke.tool==4) return;
        const auto area=strokeArea(stroke);
        const auto bounds=stroke.text.isEmpty() ? area.boundingRect() : QRectF(stroke.points.front(),stroke.textSize);
        stroke.rasterRect=bounds.adjusted(-2,-2,2,2).toAlignedRect().intersected(QRect(QPoint(),stroke.canvas));
        if(stroke.rasterRect.isEmpty()) return;
        const int dpr=std::max(1,qCeil(q->devicePixelRatioF()));
        stroke.raster=QImage(stroke.rasterRect.size()*dpr,QImage::Format_ARGB32_Premultiplied); stroke.raster.setDevicePixelRatio(dpr); stroke.raster.fill(Qt::transparent);
        QPainter p(&stroke.raster); p.setRenderHint(QPainter::Antialiasing); p.translate(-stroke.rasterRect.topLeft());
        p.setPen(QPen(stroke.color,stroke.width,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        if(!stroke.text.isEmpty()) {
            QFont font("Open Sans"); font.setPixelSize(std::max(1,int(stroke.width))); font.setWeight(QFont::DemiBold);
            QString processed=stroke.text; processed.replace(QChar('\n'),QChar::LineSeparator); QTextLayout layout(processed,font); int padding=0,contentWidth=0; textMetrics(stroke,layout,padding,contentWidth);
            p.translate(stroke.points.front());
            if(stroke.textStyle) { const QColor textBackground=stroke.textStyle==1 ? stroke.color : QColor(brightness(stroke.color)>=.25 ? 0 : 255,brightness(stroke.color)>=.25 ? 0 : 255,brightness(stroke.color)>=.25 ? 0 : 255,153); p.setPen(Qt::NoPen); p.setBrush(textBackground); p.drawPath(photoTextBackground(layout,contentWidth,padding,stroke.width)); }
            p.setPen(textInk(stroke.color,stroke.textStyle));
            for(int i=0;i<layout.lineCount();++i) { const auto line=layout.lineAt(i); line.draw(&p,QPointF(padding+(contentWidth-line.naturalTextWidth())/2.,padding+(i<layout.lineCount()-1 ? -stroke.width/7 : 0))); }
        } else if(stroke.tool==3) {
            const auto capture=stroke.rasterRect.adjusted(-20,-20,20,20).intersected(stroke.texture.rect());
            p.setClipPath(area); p.drawImage(capture.topLeft(),photoBlur(stroke.texture.copy(capture),20));
        } else {
            if(stroke.tool==2) p.setOpacity(.35);
            if(stroke.points.size()==1) { p.setPen(Qt::NoPen); p.setBrush(stroke.color); p.drawEllipse(stroke.points.front(),stroke.width/2,stroke.width/2); }
            else p.drawPath(strokePath(stroke));
        }
    }
    void renderStrokes() {
        QVector<QImage> rasters(position);
        for(int i=0;i<position;++i) {
            auto& stroke=strokes[i]; if(stroke.points.isEmpty() || stroke.removed) continue;
            if(stroke.tool!=4 || !stroke.text.isEmpty()) {
                if(stroke.raster.isNull()) rasterize(stroke);
                rasters[i]=stroke.raster;
                continue;
            }
            const auto area=strokeArea(stroke); const auto bounds=stroke.transform.mapRect(area.boundingRect());
            for(int j=0;j<i;++j) {
                const auto& target=strokes[j];
                if(rasters[j].isNull() || !target.text.isEmpty() || !bounds.intersects(target.transform.mapRect(QRectF(target.rasterRect)))) continue;
                QPainter p(&rasters[j]); p.setRenderHint(QPainter::Antialiasing); p.setCompositionMode(QPainter::CompositionMode_DestinationOut);
                p.setWorldTransform(stroke.transform*target.transform.inverted()*QTransform::fromTranslate(-target.rasterRect.x(),-target.rasterRect.y()));
                p.setPen(Qt::NoPen); p.setBrush(Qt::black); p.drawPath(area);
            }
        }
        paintOrder.clear(); for(int i=0;i<position;++i) if(!rasters[i].isNull()) paintOrder.push_back(i);
        std::stable_sort(paintOrder.begin(),paintOrder.end(),[&](int a,int b) { return strokes[a].z<strokes[b].z; });
        layer=QImage(image.size(),QImage::Format_ARGB32_Premultiplied); layer.fill(Qt::transparent);
        { QPainter p(&layer); p.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
          for(int i:paintOrder) { p.save(); p.setWorldTransform(strokes[i].transform,true); p.drawImage(strokes[i].rasterRect.topLeft(),rasters[i]); p.restore(); } }
        displayRasters=std::move(rasters);
        if(selectedText>=position || (selectedText>=0 && strokes[selectedText].removed)) selectText(-1);
        if(undo) { undo->setEnabled(std::any_of(strokes.cbegin(),strokes.cbegin()+position,[](const Stroke& stroke) { return !stroke.removed; })); redo->setEnabled(std::any_of(strokes.cbegin()+position,strokes.cend(),[](const Stroke& stroke) { return !stroke.removed; })); }
        q->update();
    }
    void finishStroke() {
        if(!stroking) return;
        if(strokes[position-1].tool==4 && layer==strokeBefore) { strokes=strokeHistoryBefore; --position; renderStrokes(); }
        else if(strokes[position-1].tool==3) strokes[position-1].texture={};
        stroking=false; strokeBefore={}; strokeHistoryBefore.clear();
    }
    qreal textFontSize() const { return editingText>=0 ? strokes[editingText].width : std::min(image.width(),image.height())/15.; }
    void layoutText() {
        if(!text || !text->isVisible() || layingOutText) return;
        const QScopedValueRollback guard(layingOutText,true);
        const qreal shortSide=std::min(image.width(),image.height()); const int padding=int(textFontSize()*.4);
        const int maximum=std::max(1,int(shortSide*.8)-2*padding),minimum=std::clamp(int(shortSide*.16)-2*padding,1,maximum);
        QFont font("Open Sans"); font.setPixelSize(std::max(1,int(textFontSize()))); font.setWeight(QFont::DemiBold);
        text->setFont(font); text->setDefaultTextColor(editingText>=0 && strokes[editingText].textStyle==1 ? textInk(textColor,1) : textColor); text->document()->setDocumentMargin(0);
        auto option=text->document()->defaultTextOption(); option.setAlignment(Qt::AlignHCenter); option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere); text->document()->setDefaultTextOption(option);
        text->setTextWidth(maximum); const int width=std::clamp(int(std::ceil(text->document()->idealWidth()))+2,minimum,maximum); text->setTextWidth(width);
        textExportSize=QSizeF(width,std::max<qreal>(QFontMetrics(font).height(),std::ceil(text->document()->size().height())));
        textOrigin=textAnchor-QPointF(width/2.,editingText>=0 ? textExportSize.height()/2 : 0);
        text->setTransform(QTransform::fromTranslate(textOrigin.x(),textOrigin.y())*(editingText>=0 ? strokes[editingText].transform : QTransform()));
        textView->setGeometry(paint.toAlignedRect()); textView->setSceneRect(QRectF(QPointF(),QSizeF(image.size()))); textView->setTransform(QTransform::fromScale(scale,scale));
    }
    void beginText(int index=-1) {
        finishStroke(); finishText(); editingText=index; ++textGeneration;
        textColor=index>=0 ? strokes[index].color : colors[tool]; textAnchor=index>=0 ? textRect(index).center() : QPointF(image.width()/2.,image.height()/2.);
        text->setPlainText(index>=0 ? strokes[index].text : QString()); selectText(-1); text->show(); textView->show(); layoutText(); textView->raise(); textView->setFocus(); text->setFocus();
        if(index>=0) { auto cursor=text->textCursor(); cursor.select(QTextCursor::Document); text->setTextCursor(cursor); }
        color->color=textColor; color->setEnabled(true); color->update(); for(auto* button:brushButtons) button->hide(); brushSize->hide(); q->update();
    }
    void cancelText() {
        if(!text || !text->isVisible()) return;
        const int previous=editingText; ++textGeneration; text->hide(); textView->hide(); text->setPlainText({}); editingText=-1; selectText(previous); q->setFocus(); q->update();
    }
    void finishText() {
        if(!text || !text->isVisible()) return;
        const auto value=text->toPlainText().trimmed(); const qreal fontSize=textFontSize(); const int index=editingText;
        ++textGeneration; text->hide(); textView->hide(); text->setPlainText({}); editingText=-1;
        if(index>=0) {
            if(!value.isEmpty()) { auto& item=strokes[index]; const qreal originalWidth=item.textSize.width(); item.text=value; item.color=textColor; item.points={textOrigin}; item.textSize=textExportSize; updateTextGeometry(item,true,originalWidth); }
            else strokes[index].removed=true;
            renderStrokes(); selectText(strokes[index].removed ? -1 : index);
        } else if(!value.isEmpty()) {
            strokes.resize(position); Stroke stroke; stroke.color=textColor; stroke.width=fontSize; stroke.points={textOrigin}; stroke.text=value; stroke.textSize=textExportSize; stroke.canvas=image.size(); stroke.z=++lastZ; updateTextGeometry(stroke,false); strokes.push_back(stroke); ++position; renderStrokes(); selectText(-1);
        } else selectText(-1);
    }
    void setPainting(bool value,bool keep=false) {
        finishStroke(); finishText();
        if(value && layer.isNull()) renderStrokes();
        if(value) { savedStrokes=strokes; savedPosition=position; }
        else if(!keep) { strokes=savedStrokes; position=savedPosition; renderStrokes(); }
        painting=value; stroking=false; drag=0;
        textDrag=0; selectText(-1);
        bar->setVisible(!value); paintTop->setVisible(value); paintBottom->setVisible(value); brushSize->setVisible(value); palette->hide(); tools->show();
        if(about) about->setVisible(!value);
        q->setProperty("painting",value); q->setCursor(value ? Qt::CrossCursor : Qt::ArrowCursor); q->setFocus(); layout();
    }
    QRectF visual() const { return QRectF(paint.topLeft()+crop.topLeft()*scale,crop.size()*scale); }
    qreal effectiveRatio() const { return mediaQuarterTurns%2 && cropRatio>0 ? 1/cropRatio : cropRatio; }
    void bounded(QRectF value) {
        const qreal minimum=std::min<qreal>(20/std::max<qreal>(.001,scale),std::min(image.width(),image.height()));
        if(!circularCrop) { const qreal width=std::clamp(value.width(),minimum,qreal(image.width())),height=std::clamp(value.height(),minimum,qreal(image.height())); crop=QRectF(std::clamp(value.x(),0.,image.width()-width),std::clamp(value.y(),0.,image.height()-height),width,height); q->update(); return; }
        const qreal side=std::clamp(value.width(),minimum,qreal(std::min(image.width(),image.height())));
        crop=QRectF(std::clamp(value.x(),0.,image.width()-side),std::clamp(value.y(),0.,image.height()-side),side,side);
        q->update();
    }
    void layout() {
        if(image.isNull()) return;
        if(videoCropOnly) {
            const QSizeF available(std::max(1,q->width()-40),std::max(1,q->height()-20));
            scale=std::min({1.,available.width()/image.width(),available.height()/image.height()});
            const QSizeF shown(image.width()*scale,image.height()*scale);
            paint=QRectF(QPointF((q->width()-shown.width())/2,20+(available.height()-shown.height())/2),shown);
            bar->hide(); paintTop->hide(); paintBottom->hide(); brushSize->hide(); if(about) about->hide(); q->update(); return;
        }
        const QSizeF available(std::max(1,q->width()-50),std::max(1,q->height()-176));
        scale=std::min({1.,available.width()/image.width(),available.height()/image.height()});
        const QSizeF imageSize(image.width()*scale,image.height()*scale);
        paint=QRectF(QPointF((q->width()-imageSize.width())/2,20+(q->height()-166-imageSize.height())/2),imageSize);
        const int width=std::max(1,std::min(422,q->width())-4); bar->setGeometry((q->width()-width)/2,q->height()-68,width,48);
        ratio->setVisible(!circularCrop && !fixedAspect); ratio->setProperty("photoActive",cropRatio>0); ratio->update();
        QVector<QWidget*> controls{cancel,flip,rotate,drawing}; if(!ratio->isHidden()) controls.push_back(ratio); controls.push_back(apply);
        QVector<int> widths; for(auto* control:controls) widths.push_back(control->width());
        const int edge=std::max(widths.front(),widths.back());
        if(2*edge+(controls.size()-2)*48<=width) { widths.front()=edge; widths.back()=edge; }
        int total=0; for(int value:widths) total+=value;
        const qreal step=qreal(width-total)/std::max<qsizetype>(1,controls.size()-1); qreal left=0;
        for(int i=0;i<controls.size();++i) { controls[i]->move(int(left+(i>=2 ? widths[i]-controls[i]->width() : 0)),0); left+=widths[i]+step; }
        if(paintTop) {
            paintTop->setGeometry(bar->x(),bar->y()-54,width,48); paintBottom->setGeometry(bar->geometry());
            undo->move(0,0); redo->move(width-48,0); tools->move((width-tools->width())/2,10); palette->move((width-palette->width())/2,14);
            QVector<int> slotWidths; for(auto* control:paintControls) slotWidths.push_back(control->width());
            for(int i=0;i<slotWidths.size()/2;++i) slotWidths[i]=slotWidths[slotWidths.size()-1-i]=std::max(slotWidths[i],slotWidths[slotWidths.size()-1-i]);
            int sum=0; for(int slot:slotWidths) sum+=slot;
            if(sum>width) { sum=0; for(int i=0;i<slotWidths.size();++i) { slotWidths[i]=paintControls[i]->width(); sum+=slotWidths[i]; } }
            qreal x=0; const qreal gap=qreal(width-sum)/std::max<qsizetype>(1,paintControls.size()-1);
            for(int i=0;i<paintControls.size();++i) { paintControls[i]->move(int(x+(i>=slotWidths.size()/2 ? slotWidths[i]-paintControls[i]->width() : 0)),0); x+=slotWidths[i]+gap; }
            brushSize->move(-27,std::clamp(int(paint.center().y()-140),0,std::max(0,q->height()-280)));
        }
        if(about) { const int w=std::max(1,q->width()-20); about->setGeometry(10,qRound(paint.bottom())+22,w,about->heightForWidth(w)); }
        layoutText();
        q->update();
    }
};

QImage NativePhotoEditor::prepareImage(QImage image) {
    if(image.isNull() || qint64(image.width())>qint64(image.height())*10 || qint64(image.height())>qint64(image.width())*10) return {};
    image.setDevicePixelRatio(1);
    if(image.width()<640 || image.height()<640) image=image.scaled(640,640,Qt::KeepAspectRatioByExpanding,Qt::SmoothTransformation);
    return image;
}

QImage NativePhotoEditor::prepareMediaImage(QImage image) {
    if(image.isNull() || qint64(image.width())>qint64(image.height())*20 || qint64(image.height())>qint64(image.width())*20) return {};
    image.setDevicePixelRatio(1); return image;
}

NativePhotoEditor::NativePhotoEditor(QImage image,QImage background,QString about,QString confirmText,bool canApply,QWidget* parent,bool rectangular)
    :QWidget(parent),impl_(std::make_unique<Impl>()) {
    auto& state=*impl_; state.q=this; state.image=rectangular?prepareMediaImage(std::move(image)):prepareImage(std::move(image)); state.circularCrop=!rectangular; state.originalRatio=state.image.height()>0?qreal(state.image.width())/state.image.height():1; setObjectName("nativePhotoEditor"); setFocusPolicy(Qt::StrongFocus); setMouseTracking(true);
    if(!background.isNull()) {
        const auto size=background.size(); const qreal ratio=background.devicePixelRatio();
        { QPainter p(&background); p.fillRect(QRectF(QPointF(),QSizeF(size)/ratio),QColor(16,16,16,design::is_dark_theme() ? 128 : 192)); }
        state.background=photoBlur(background.scaled(std::max(1,size.width()/4),std::max(1,size.height()/4),Qt::IgnoreAspectRatio,Qt::SmoothTransformation),24).scaled(size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    }
    const int side=std::min(state.image.width(),state.image.height()); state.crop=QRectF((state.image.width()-side)/2.,(state.image.height()-side)/2.,side,side);
    if(rectangular) { state.crop=QRectF(state.image.rect()); setProperty("rectangularPhotoMode",true); }
    state.bar=new QWidget(this); state.bar->setObjectName("photoEditorBar"); state.bar->setStyleSheet("QWidget#photoEditorBar {background:rgba(0,0,0,86);border-radius:24px;}");
    const auto edge=[&](QString text,QString name,bool confirm) { auto* button=new PhotoEdgeControl(text,confirm,state.bar); button->setObjectName(name); return button; };
    state.cancel=edge("Cancel","photoEditorCancel",false); state.apply=edge(confirmText.isEmpty() ? "Done" : confirmText,"photoEditorApply",true);
    state.apply->setEnabled(canApply && !state.image.isNull()); if(!canApply) state.apply->setToolTip("Saving contact photos is not supported by this account service.");
    const auto icon=[&](QString key,QString name,QString label) { auto* button=new PhotoControl(key,state.bar); button->setObjectName(name); button->setAccessibleName(label); button->setToolTip(label); return button; };
    state.flip=icon("photo_flip","photoEditorFlip","Flip horizontally"); state.rotate=icon("photo_rotate","photoEditorRotate","Rotate counterclockwise"); state.drawing=icon("photo_paint","photoEditorPaint","Paint");
    state.ratio=icon("photo_crop_ratio","photoEditorCropRatio","Crop aspect ratio"); state.ratio->hide();
    connect(state.ratio,&QToolButton::clicked,this,[this] {
        auto& s=*impl_; if(s.circularCrop || s.fixedAspect || s.videoCropOnly) return;
        auto* menu=new NativePhotoMenu(this); menu->setObjectName("photoEditorCropRatioMenu"); menu->setMinimumWidth(108); menu->setAttribute(Qt::WA_DeleteOnClose);
        const QList<QPair<QString,qreal>> options{{"Original",s.originalRatio},{"Square",1},{"3:2",3./2},{"16:9",16./9},{"3:4",3./4},{"9:16",9./16},{"Free",0}};
        for(const auto& option:options) {
            auto* action=menu->addAction(option.first); const bool selected=std::abs(s.cropRatio-option.second)<.01; action->setProperty("cropRatioSelected",selected); if(selected) action->setIcon(desktop_assets::native_icon("send_media_check",24,native_theme_color("mediaPlayerActiveFg",QColor("#168acd"))));
            connect(action,&QAction::triggered,this,[this,value=option.second] { setCropAspectRatio(value); });
        }
        menu->popup(s.ratio->mapToGlobal(QPoint(s.ratio->width(),0))-QPoint(menu->sizeHint().width(),menu->sizeHint().height()));
    });
    const auto makeBar=[&](const char* name) { auto* bar=new QWidget(this); bar->setObjectName(name); bar->setStyleSheet(QString("QWidget#%1 {background:rgba(0,0,0,86);border-radius:24px;}").arg(name)); bar->hide(); return bar; };
    state.paintTop=makeBar("photoEditorPaintTop"); state.paintBottom=makeBar("photoEditorPaintBottom");
    state.undo=new PhotoControl("photo_undo",state.paintTop); state.undo->setObjectName("photoEditorUndo"); state.undo->setAccessibleName("Undo"); state.undo->setToolTip("Undo"); state.undo->setEnabled(false);
    state.redo=new PhotoControl("photo_redo",state.paintTop); state.redo->setObjectName("photoEditorRedo"); state.redo->setAccessibleName("Redo"); state.redo->setToolTip("Redo"); state.redo->setEnabled(false);
    state.tools=new QWidget(state.paintTop); state.tools->setObjectName("photoEditorTools"); state.tools->setStyleSheet("background:transparent;"); state.tools->setFixedSize(222,28);
    state.color=new PhotoColorControl(state.tools); state.color->spectrum=true; state.color->setObjectName("photoEditorColor"); state.color->setAccessibleName("Brush color"); state.color->move(4,2);
    const QStringList names={"pen","arrow","marker","blur","eraser"},labels={"Pen","Arrow","Marker","Blur","Eraser"};
    for(int i=0;i<5;++i) {
        auto* tool=new PhotoBrushControl(names[i],state.tools); tool->setObjectName("photoEditorTool_"+names[i]); tool->setAccessibleName(labels[i]); tool->setToolTip(labels[i]); tool->move(42+i*38,0); tool->setChecked(i==0); state.brushButtons.push_back(tool);
        connect(tool,&QToolButton::clicked,this,[this,i] { auto& state=*impl_; state.finishText(); state.selectText(-1); state.tool=i; for(int j=0;j<state.brushButtons.size();++j) state.brushButtons[j]->setChecked(j==i); state.color->color=state.colors[i]; state.color->setEnabled(i<3); state.color->update(); state.brushSize->ratio=state.sizes[i]; state.brushSize->update(); });
    }
    state.palette=new QWidget(state.paintTop); state.palette->setObjectName("photoEditorPalette"); state.palette->setStyleSheet("background:transparent;"); state.palette->setFixedSize(280,20); state.palette->hide();
    const QColor colors[]={Qt::black,Qt::white,QColor(234,39,57),QColor(252,150,77),QColor(252,222,101),QColor(128,200,100),QColor(73,197,237),QColor(48,81,227),QColor(219,58,210),QColor(255,114,169)};
    for(int i=0;i<11;++i) { auto* swatch=new PhotoColorControl(state.palette,true); swatch->color=colors[std::min(i,9)]; swatch->setCheckable(true); swatch->move(i*26,0); swatch->setObjectName(QString("photoEditorColor_%1").arg(i)); swatch->setAccessibleName(swatch->color.name()); if(i==10) swatch->hide(); state.paletteButtons.push_back(swatch); connect(swatch,&QToolButton::clicked,this,[this,swatch] { setBrushColor(swatch->color); }); }
    auto* plus=new PhotoPalettePlus(state.palette); plus->setObjectName("photoEditorPalettePlus"); plus->move(260,0);
    connect(plus,&QToolButton::clicked,this,[this] { emit colorEditorRequested(brushColor()); });
    connect(state.color,&QToolButton::clicked,this,[this,plus] { auto& state=*impl_; bool standard=false; for(int i=0;i<10;++i) { auto* swatch=state.paletteButtons[i]; swatch->setChecked(swatch->color==brushColor()); standard|=swatch->isChecked(); } auto* custom=state.paletteButtons.back(); custom->color=brushColor(); custom->setAccessibleName(brushColor().name()); custom->setChecked(true); custom->setVisible(!standard); const int count=standard ? 10 : 11; plus->move(count*26,0); state.palette->setFixedWidth(count*26+20); state.layout(); state.tools->hide(); state.palette->show(); });
    state.brushSize=new PhotoBrushSize(this); state.brushSize->setObjectName("photoEditorBrushSize"); state.brushSize->hide(); state.brushSize->changed=[this](qreal value) { impl_->sizes[impl_->tool]=value; };
    auto* paintCancel=new PhotoEdgeControl("Cancel",false,state.paintBottom); paintCancel->setObjectName("photoEditorPaintCancel");
    auto* paintActive=new PhotoControl("photo_paint",state.paintBottom); paintActive->setProperty("photoActive",true); paintActive->setAttribute(Qt::WA_TransparentForMouseEvents); paintActive->setFocusPolicy(Qt::NoFocus);
    auto* textButton=new PhotoTextControl(state.paintBottom); textButton->setObjectName("photoEditorText"); textButton->setAccessibleName("Add text");
    auto* paintDone=new PhotoEdgeControl("Done",true,state.paintBottom); paintDone->setObjectName("photoEditorPaintDone"); state.paintControls={paintCancel,paintActive,textButton,paintDone};
    state.textView=new PhotoTextView(this); state.textView->setObjectName("photoEditorTextView"); state.textView->hide();
    auto* scene=new QGraphicsScene(state.textView); state.textView->setScene(scene); state.text=new PhotoTextInput(); state.text->setObjectName("photoEditorTextInput"); state.text->QObject::setParent(scene); scene->addItem(state.text); state.text->hide();
    state.text->cancel=[this] { impl_->cancelText(); };
    state.text->finish=[this] { const int generation=impl_->textGeneration; QTimer::singleShot(0,this,[this,generation] { if(impl_->textGeneration==generation) impl_->finishText(); }); };
    state.textView->outsideClick=[this](QPointF point) { const auto position=point+impl_->textView->pos(); impl_->finishText(); QMouseEvent press(QEvent::MouseButtonPress,position,QPointF(mapToGlobal(position.toPoint())),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier); QApplication::sendEvent(this,&press); };
    connect(state.text->document(),&QTextDocument::contentsChanged,this,[this] { impl_->layoutText(); });
    connect(textButton,&QPushButton::clicked,this,[this] { impl_->beginText(); });
    connect(paintCancel,&QPushButton::clicked,this,[this] { impl_->setPainting(false,false); });
    connect(paintDone,&QPushButton::clicked,this,[this] { impl_->setPainting(false,true); });
    connect(state.drawing,&QToolButton::clicked,this,[this] { impl_->setPainting(true); });
    connect(state.undo,&QToolButton::clicked,this,[this] { auto& state=*impl_; state.finishStroke(); state.finishText(); while(state.position>0 && state.strokes[state.position-1].removed) --state.position; if(state.position>0) --state.position; state.renderStrokes(); });
    connect(state.redo,&QToolButton::clicked,this,[this] { auto& state=*impl_; state.finishStroke(); state.finishText(); while(state.position<state.strokes.size() && state.strokes[state.position].removed) ++state.position; if(state.position<state.strokes.size()) ++state.position; state.renderStrokes(); });
    if(!about.isEmpty()) { state.about=new QLabel(about,this); state.about->setObjectName("photoEditorAbout"); state.about->setTextFormat(Qt::PlainText); state.about->setWordWrap(true); state.about->setAlignment(Qt::AlignHCenter|Qt::AlignTop); state.about->setStyleSheet("background:transparent;color:#ffffff;font-size:13px;"); }
    connect(state.cancel,&QPushButton::clicked,this,&NativePhotoEditor::cancelRequested);
    connect(state.apply,&QPushButton::clicked,this,[this] { if(impl_->apply->isEnabled()) emit applyRequested(editedImage()); });
    connect(state.flip,&QToolButton::clicked,this,&NativePhotoEditor::flipHorizontal); connect(state.rotate,&QToolButton::clicked,this,&NativePhotoEditor::rotateCounterclockwise);
}
NativePhotoEditor::~NativePhotoEditor() { disconnect(impl_->text->document(),nullptr,this,nullptr); impl_->text->cancel={}; impl_->text->finish={}; impl_->textView->outsideClick={}; }
QRectF NativePhotoEditor::visualCrop() const { return impl_->visual(); }
void NativePhotoEditor::setRectangularPhotoMode() { impl_->finishStroke(); impl_->finishText(); impl_->circularCrop=false; impl_->fixedAspect=false; impl_->cropRatio=0; impl_->crop=QRectF(impl_->image.rect()); setProperty("rectangularPhotoMode",true); impl_->layout(); }
void NativePhotoEditor::setCoverCropSize(QSize exactSize) {
    auto& s=*impl_; if(exactSize.isEmpty() || s.image.isNull()) return;
    s.finishStroke(); s.finishText(); s.circularCrop=false; s.fixedAspect=true; s.cropRatio=qreal(exactSize.width())/exactSize.height(); s.mediaQuarterTurns=0;
    const auto fitted=exactSize.scaled(s.image.size(),Qt::KeepAspectRatio);
    s.crop=QRectF((s.image.width()-fitted.width())/2,(s.image.height()-fitted.height())/2,fitted.width(),fitted.height());
    setProperty("rectangularPhotoMode",true); setProperty("fixedCoverCrop",true); s.layout();
}
qreal NativePhotoEditor::cropAspectRatio() const { return impl_->cropRatio; }
void NativePhotoEditor::setCropAspectRatio(qreal ratio) {
    auto& s=*impl_; if(s.circularCrop || s.fixedAspect || s.videoCropOnly || s.image.isNull() || !std::isfinite(ratio)) return;
    s.finishStroke(); s.finishText(); s.cropRatio=std::max<qreal>(0,ratio);
    if(s.cropRatio>0) {
        const auto effective=s.effectiveRatio(); qreal width=s.image.width(),height=width/effective;
        if(height>s.image.height()) { height=s.image.height(); width=height*effective; }
        const auto center=s.crop.center();
        s.crop=QRectF(std::clamp(center.x()-width/2,0.,std::max(0.,s.image.width()-width)),std::clamp(center.y()-height/2,0.,std::max(0.,s.image.height()-height)),width,height);
    }
    s.layout();
}
void NativePhotoEditor::setVideoCropMode(QImage frame,QRectF crop,int rotation,bool flipped) {
    auto& state=*impl_; state.finishStroke(); state.finishText(); state.videoCropOnly=true; state.circularCrop=false; state.fixedAspect=false; state.cropRatio=0; state.painting=false; state.videoRotation=(rotation%360+360)%360; state.videoFlipped=flipped; state.strokes.clear(); state.position=0; state.layer={};
    setAttribute(Qt::WA_NoSystemBackground); setStyleSheet("background:transparent;border:none;"); setVideoPreviewFrame(std::move(frame));
    auto normalized=crop.isValid()?crop.intersected(QRectF(0,0,1,1)):QRectF(0,0,1,1); if(!normalized.isValid()) normalized=QRectF(0,0,1,1);
    state.crop=QRectF(normalized.x()*state.image.width(),normalized.y()*state.image.height(),normalized.width()*state.image.width(),normalized.height()*state.image.height()); state.layout();
}
void NativePhotoEditor::setVideoPreviewFrame(QImage frame) {
    auto& state=*impl_; if(!state.videoCropOnly || frame.isNull()) return;
    auto normalized=normalizedVideoCrop(); frame.setDevicePixelRatio(1); if(state.videoRotation) frame=frame.transformed(QTransform().rotate(state.videoRotation)); if(state.videoFlipped) frame=frame.flipped(Qt::Horizontal);
    const bool resized=state.image.size()!=frame.size(); state.image=std::move(frame);
    if(resized) { if(!normalized.isValid()) normalized=QRectF(0,0,1,1); state.crop=QRectF(normalized.x()*state.image.width(),normalized.y()*state.image.height(),normalized.width()*state.image.width(),normalized.height()*state.image.height()); state.layout(); } else update();
}
QRectF NativePhotoEditor::normalizedVideoCrop() const { const auto& s=*impl_; return s.image.isNull()?QRectF():QRectF(s.crop.x()/s.image.width(),s.crop.y()/s.image.height(),s.crop.width()/s.image.width(),s.crop.height()/s.image.height()); }
int NativePhotoEditor::videoRotation() const { return impl_->videoRotation; }
bool NativePhotoEditor::videoFlipped() const { return impl_->videoFlipped; }
QImage NativePhotoEditor::videoCoverImage() const { return impl_->image.copy(impl_->crop.toRect().intersected(impl_->image.rect())); }
QRectF NativePhotoEditor::sourceCrop() const { return impl_->crop; }
QRectF NativePhotoEditor::selectedTextBounds() const { const auto& state=*impl_; if(state.selectedText<0 || state.selectedText>=state.position) return {}; const auto rect=state.strokes[state.selectedText].transform.mapRect(state.textRect(state.selectedText)); return QRectF(state.paint.topLeft()+rect.topLeft()*state.scale,rect.size()*state.scale); }
QColor NativePhotoEditor::brushColor() const { return impl_->text->isVisible() ? impl_->textColor : impl_->selectedText>=0 ? impl_->strokes[impl_->selectedText].color : impl_->colors[impl_->tool]; }
void NativePhotoEditor::setBrushColor(QColor color) { auto& state=*impl_; if(!color.isValid() || !state.painting || (state.selectedText<0 && !state.text->isVisible() && state.tool>=3)) return; if(state.text->isVisible()) state.textColor=color; else if(state.selectedText>=0) { auto& item=state.strokes[state.selectedText]; item.color=color; item.raster={}; state.renderStrokes(); } else state.colors[state.tool]=color; state.color->color=color; state.color->update(); state.layoutText(); state.palette->hide(); state.tools->show(); }

int NativePhotoEditor::selectedTextStyle() const { return impl_->selectedText>=0 ? impl_->strokes[impl_->selectedText].textStyle : -1; }
void NativePhotoEditor::setSelectedTextStyle(int style) { auto& state=*impl_; if(state.selectedText<0 || style<0 || style>2) return; auto& item=state.strokes[state.selectedText]; if(item.textStyle==style) return; item.textStyle=style; state.updateTextGeometry(item,true); state.renderStrokes(); }
void NativePhotoEditor::duplicateSelectedText() { auto& state=*impl_; if(state.selectedText<0) return; auto item=state.strokes[state.selectedText]; const qreal scale=std::hypot(item.transform.m11(),item.transform.m12()); item.transform=item.transform*QTransform::fromTranslate(item.textSize.width()*scale/3,item.textSize.height()*scale/3); item.z=++state.lastZ; state.strokes.resize(state.position); state.strokes.push_back(item); ++state.position; state.renderStrokes(); state.selectText(state.position-1); }
void NativePhotoEditor::deleteSelectedText() { auto& state=*impl_; if(state.selectedText<0) return; state.strokes[state.selectedText].removed=true; state.selectText(-1); state.renderStrokes(); }
QImage NativePhotoEditor::editedImage() const {
    const auto& state=*impl_; auto image=state.image;
    if(!state.layer.isNull()) { QPainter p(&image); p.drawImage(0,0,state.layer); }
    auto result=image.copy(state.crop.toRect().intersected(image.rect()));
    if(state.circularCrop && !result.isNull() && (result.width()<640 || result.height()<640)) result=result.scaled(640,640,Qt::KeepAspectRatio,Qt::SmoothTransformation);
    return result;
}
void NativePhotoEditor::rotateCounterclockwise() {
    auto& state=*impl_; const auto matrix=QImage::trueMatrix(QTransform().rotate(-90),state.image.width(),state.image.height());
    if(state.videoCropOnly) state.videoRotation=(state.videoRotation+(state.videoFlipped?90:270))%360;
    else state.mediaQuarterTurns=(state.mediaQuarterTurns+3)%4;
    for(auto& stroke:state.strokes) stroke.transform=stroke.transform*matrix;
    state.crop=matrix.mapRect(state.crop); state.image=state.image.transformed(QTransform().rotate(-90)); if(!state.videoCropOnly) state.renderStrokes(); state.layout(); if(state.videoCropOnly) emit geometryChanged();
}
void NativePhotoEditor::flipHorizontal() { auto& state=*impl_; const auto matrix=QImage::trueMatrix(QTransform::fromScale(-1,1),state.image.width(),state.image.height()); for(auto& stroke:state.strokes) stroke.transform=stroke.transform*matrix; state.crop.moveLeft(state.image.width()-state.crop.right()); state.image=state.image.flipped(Qt::Horizontal); if(state.videoCropOnly) state.videoFlipped=!state.videoFlipped; if(!state.videoCropOnly) state.renderStrokes(); state.layout(); if(state.videoCropOnly) emit geometryChanged(); }
void NativePhotoEditor::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); impl_->layout(); }
void NativePhotoEditor::paintEvent(QPaintEvent*) {
    auto& state=*impl_; QPainter p(this); p.setRenderHint(QPainter::Antialiasing); p.setRenderHint(QPainter::SmoothPixmapTransform);
    if(!state.videoCropOnly) { if(state.background.isNull()) p.fillRect(rect(),QColor(16,16,16)); else p.drawImage(rect(),state.background); }
    if(state.image.isNull()) return; p.drawImage(state.paint,state.image);
    // Keep source-DPR item rasters through the final viewport transform.
    // The1x composite is reserved for export/blur, never enlarged for display.
    p.save(); p.setClipRect(state.paint); p.translate(state.paint.topLeft()); p.scale(state.scale,state.scale);
    for(int i:state.paintOrder) if(i!=state.editingText || !state.text->isVisible()) { p.save(); p.setWorldTransform(state.strokes[i].transform,true); p.drawImage(state.strokes[i].rasterRect.topLeft(),state.displayRasters[i]); p.restore(); }
    if(state.painting && state.selectedText>=0 && state.selectedText<state.position) {
        p.save(); p.setWorldTransform(state.strokes[state.selectedText].transform,true);
        const auto rect=state.textRect(state.selectedText); const qreal zoom=state.scale*std::hypot(state.strokes[state.selectedText].transform.m11(),state.strokes[state.selectedText].transform.m12());
        p.setPen(QPen(hasFocus() ? Qt::white : Qt::gray,1/std::max(.001,zoom),Qt::DashLine)); p.setBrush(Qt::NoBrush); p.drawRect(rect);
        p.setPen(QPen(hasFocus() ? Qt::white : Qt::gray,1/std::max(.001,zoom))); p.setBrush(QColor("#3ccaef")); const qreal radius=5/std::max(.001,zoom);
        p.drawEllipse(QPointF(rect.left(),rect.center().y()),radius,radius); p.drawEllipse(QPointF(rect.right(),rect.center().y()),radius,radius); p.restore();
    }
    p.restore();
    const auto crop=state.visual(); QPainterPath outer,ellipse; outer.addRect(state.paint); if(state.circularCrop) ellipse.addEllipse(crop); else ellipse.addRect(crop); p.fillPath(outer.subtracted(ellipse),QColor(0,0,0,127));
    if(state.painting) return;
    p.setBrush(Qt::NoBrush); p.setPen(QPen(QColor(255,255,255,127),2)); if(state.circularCrop) p.drawEllipse(crop); else p.drawRect(crop);
    p.setPen(QPen(Qt::white,4,Qt::SolidLine,Qt::SquareCap,Qt::MiterJoin)); const qreal length=std::min({20.,crop.width()/2,crop.height()/2});
    for(int x=0;x<2;++x) for(int y=0;y<2;++y) { const QPointF point(x ? crop.right() : crop.left(),y ? crop.bottom() : crop.top()); p.drawLine(point,point+QPointF(x ? -length : length,0)); p.drawLine(point,point+QPointF(0,y ? -length : length)); }
    if(state.drag) { p.save(); p.setClipPath(ellipse); p.setPen(QPen(QColor(255,255,255,127),1)); for(int i=1;i<3;++i) { const qreal part=i/3.; p.drawLine(QPointF(crop.left()+crop.width()*part,crop.top()),QPointF(crop.left()+crop.width()*part,crop.bottom())); p.drawLine(QPointF(crop.left(),crop.top()+crop.height()*part),QPointF(crop.right(),crop.top()+crop.height()*part)); } p.restore(); }
}
void NativePhotoEditor::mousePressEvent(QMouseEvent* event) {
    if(event->button()!=Qt::LeftButton || impl_->image.isNull()) return; auto& state=*impl_; const auto crop=state.visual(); const auto pos=event->position(); state.drag=0;
    if(state.painting) {
        state.finishStroke(); state.finishText(); if(!state.paint.contains(pos)) return;
        const auto point=(pos-state.paint.topLeft())/state.scale;
        state.textDrag=state.textHandle(point);
        if(!state.textDrag) { const int hit=state.textAt(point); state.selectText(hit); if(hit>=0) state.textDrag=1; }
        if(state.textDrag) { state.textDragOrigin=point; state.textDragTransform=state.strokes[state.selectedText].transform; state.strokes[state.selectedText].z=++state.lastZ; setFocus(Qt::MouseFocusReason); state.renderStrokes(); event->accept(); return; }

        state.strokeBefore=state.layer; if(state.tool==4) state.strokeHistoryBefore=state.strokes;
        state.strokes.resize(state.position); Impl::Stroke stroke; stroke.canvas=state.image.size(); stroke.z=++state.lastZ; stroke.tool=state.tool; stroke.color=state.colors[state.tool];
        stroke.width=(1+24*state.sizes[state.tool])*(state.tool==2 ? 2.5 : state.tool==3 ? 3. : 1.)/state.scale;
        if(state.tool==3) { auto source=state.image; { QPainter p(&source); if(!state.layer.isNull()) p.drawImage(0,0,state.layer); } stroke.texture=std::move(source); }
        stroke.points.push_back((pos-state.paint.topLeft())/state.scale); state.strokes.push_back(stroke); ++state.position; state.stroking=true; state.renderStrokes(); setFocus(); event->accept(); return;
    }
    const QPointF corners[]={crop.topLeft(),crop.topRight(),crop.bottomLeft(),crop.bottomRight()};
    for(int i=0;i<4;++i) if(QRectF(corners[i]-QPointF(10,10),QSizeF(20,20)).contains(pos)) { state.drag=i+1; break; }
    if(!state.drag && crop.contains(pos)) state.drag=5;
    if(state.drag) { state.origin=(pos-state.paint.topLeft())/state.scale; state.startCrop=state.crop; setFocus(Qt::MouseFocusReason); event->accept(); update(); }
}
void NativePhotoEditor::contextMenuEvent(QContextMenuEvent* event) { if(impl_->painting && !impl_->text->isVisible()) { const int hit=impl_->textAt((event->pos()-impl_->paint.topLeft())/impl_->scale); if(hit>=0) { impl_->selectText(hit); impl_->strokes[hit].z=++impl_->lastZ; impl_->renderStrokes(); emit textMenuRequested(event->globalPos()); event->accept(); return; } } QWidget::contextMenuEvent(event); }
void NativePhotoEditor::mouseDoubleClickEvent(QMouseEvent* event) { if(event->button()==Qt::LeftButton && impl_->painting) { const int hit=impl_->textAt((event->position()-impl_->paint.topLeft())/impl_->scale); if(hit>=0) { impl_->textDrag=0; impl_->beginText(hit); event->accept(); return; } } QWidget::mouseDoubleClickEvent(event); }
void NativePhotoEditor::mouseMoveEvent(QMouseEvent* event) {
    auto& state=*impl_; if(state.painting) {
        const auto point=(event->position()-state.paint.topLeft())/state.scale;
        if(state.textDrag && state.selectedText>=0) {
            auto& item=state.strokes[state.selectedText];
            if(state.textDrag==1) item.transform=state.textDragTransform*QTransform::fromTranslate(point.x()-state.textDragOrigin.x(),point.y()-state.textDragOrigin.y());
            else {
                const auto center=state.textDragTransform.map(state.textRect(state.selectedText).center()); const auto before=state.textDragOrigin-center,after=point-center;
                const qreal previous=std::hypot(before.x(),before.y()),current=std::hypot(after.x(),after.y());
                const qreal width=state.textRect(state.selectedText).width()*std::hypot(state.textDragTransform.m11(),state.textDragTransform.m12()); const qreal maxSide=std::max(state.image.width(),state.image.height());
                qreal ratio=previous>.001 ? current/previous : 1.; ratio=std::clamp(ratio,maxSide*.05/std::max(.001,width),maxSide/std::max(.001,width));
                qreal angle=(std::atan2(after.y(),after.x())-std::atan2(before.y(),before.x()))*180/3.141592653589793;
                if(event->modifiers().testFlag(Qt::ShiftModifier)) { const qreal start=std::atan2(state.textDragTransform.m12(),state.textDragTransform.m11())*180/3.141592653589793; angle=std::round((start+angle)/45)*45-start; ratio=1; }
                item.transform=state.textDragTransform*QTransform::fromTranslate(-center.x(),-center.y())*QTransform().rotate(angle).scale(ratio,ratio)*QTransform::fromTranslate(center.x(),center.y());
            }
            state.renderStrokes(); event->accept(); return;
        }
        if(!state.stroking) setCursor(state.textHandle(point) ? Qt::OpenHandCursor : Qt::ArrowCursor);
        if(state.stroking && state.paint.contains(event->position())) { state.strokes[state.position-1].points.push_back((event->position()-state.paint.topLeft())/state.scale); state.rasterize(state.strokes[state.position-1]); state.renderStrokes(); } event->accept(); return; } if(!state.drag) { const auto crop=state.visual(); int corner=0,index=0; for(const auto point:{crop.topLeft(),crop.topRight(),crop.bottomLeft(),crop.bottomRight()}) { ++index; if(QRectF(point-QPointF(10,10),QSizeF(20,20)).contains(event->position())) corner=index; } setCursor(corner ? (corner==2 || corner==3 ? Qt::SizeBDiagCursor : Qt::SizeFDiagCursor) : crop.contains(event->position()) ? Qt::SizeAllCursor : Qt::ArrowCursor); return; }
    const auto delta=(event->position()-state.paint.topLeft())/state.scale-state.origin;
    if(state.drag==5) state.bounded(state.startCrop.translated(delta));
    else if(!state.circularCrop) {
        const bool right=state.drag==2 || state.drag==4,bottom=state.drag>=3; const QPointF anchor(right ? state.startCrop.left() : state.startCrop.right(),bottom ? state.startCrop.top() : state.startCrop.bottom());
        const qreal maxWidth=right ? state.image.width()-anchor.x() : anchor.x(),maxHeight=bottom ? state.image.height()-anchor.y() : anchor.y();
        qreal width=std::clamp(state.startCrop.width()+(right ? delta.x() : -delta.x()),std::min(20/state.scale,maxWidth),maxWidth),height=std::clamp(state.startCrop.height()+(bottom ? delta.y() : -delta.y()),std::min(20/state.scale,maxHeight),maxHeight);
        if(state.cropRatio>0) {
            const auto ratio=state.startCrop.width()/state.startCrop.height(); const auto maximum=std::min(maxWidth,maxHeight*ratio),minimum=std::min(20/state.scale*std::max<qreal>(1,ratio),maximum);
            // Native performCrop uses horizontal movement for non-square
            // locked ratios; square/circle uses the larger outward change.
            const auto change=qFuzzyCompare(ratio,1.)?std::max(right?delta.x():-delta.x(),bottom?delta.y():-delta.y()):(right?delta.x():-delta.x());
            width=std::clamp(state.startCrop.width()+change,minimum,maximum); height=width/ratio;
        }
        const QRectF next(right ? anchor.x() : anchor.x()-width,bottom ? anchor.y() : anchor.y()-height,width,height);
        if(state.cropRatio>0) { state.crop=next; update(); } else state.bounded(next);
    }
    else { const bool right=state.drag==2 || state.drag==4,bottom=state.drag>=3; const QPointF anchor(right ? state.startCrop.left() : state.startCrop.right(),bottom ? state.startCrop.top() : state.startCrop.bottom()); const qreal change=std::max(right ? delta.x() : -delta.x(),bottom ? delta.y() : -delta.y()); const qreal maximum=std::min(right ? state.image.width()-anchor.x() : anchor.x(),bottom ? state.image.height()-anchor.y() : anchor.y()); const qreal side=std::clamp(state.startCrop.width()+change,std::min(20/state.scale,maximum),maximum); state.bounded(QRectF(right ? anchor.x() : anchor.x()-side,bottom ? anchor.y() : anchor.y()-side,side,side)); }
    event->accept();
}
void NativePhotoEditor::mouseReleaseEvent(QMouseEvent* event) { if(event->button()==Qt::LeftButton) { const bool geometry=impl_->videoCropOnly && impl_->drag; impl_->drag=0; impl_->textDrag=0; impl_->finishStroke(); update(); if(geometry) emit geometryChanged(); event->accept(); } }
void NativePhotoEditor::keyPressEvent(QKeyEvent* event) {
    auto& state=*impl_;
    if(state.videoCropOnly) { QWidget::keyPressEvent(event); return; }
    if(state.painting) {
        if(state.selectedText>=0 && event->key()==Qt::Key_Delete) deleteSelectedText();
        else if(state.selectedText>=0 && event->key()==Qt::Key_D && event->modifiers()==Qt::ControlModifier) duplicateSelectedText();
        else if(state.selectedText>=0 && event->key()==Qt::Key_S && event->modifiers()==Qt::ControlModifier) { auto& item=state.strokes[state.selectedText]; const auto center=state.textRect(state.selectedText).center(); item.transform=QTransform::fromTranslate(-center.x(),-center.y())*QTransform::fromScale(-1,1)*QTransform::fromTranslate(center.x(),center.y())*item.transform; state.renderStrokes(); }
        else if(event->matches(QKeySequence::Undo)) state.undo->click();
        else if(event->matches(QKeySequence::Redo)) state.redo->click();
        else if(event->key()==Qt::Key_Escape) { if(state.selectedText>=0) state.selectText(-1); else state.setPainting(false,false); }
        else if(event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter) state.setPainting(false,true);
        else { QWidget::keyPressEvent(event); return; }
        event->accept(); return;
    }
    if(event->key()==Qt::Key_Escape) { emit cancelRequested(); event->accept(); } else if(event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter) { if(impl_->apply->isEnabled()) emit applyRequested(editedImage()); event->accept(); } else QWidget::keyPressEvent(event); }

// Desktop adapter keeps the established video worker source unchanged.
using PreparedFileContent = ::telegram_like::client::files::PreparedFileContent;


// Local decoder liveness,not an animation duration or native UI style token.
constexpr auto kNativeLocalVideoWatchdogMs=10000;

struct NativeCachedVideoPlayer::State : std::enable_shared_from_this<State> {
    PreparedFileContent content;
    QString filename;
    QPointer<QObject> context;
    Callbacks callbacks;
    bool loop=true,started=false,audioEnabled=false;
    qreal volume=1.,playbackRate=1.;
    std::shared_ptr<std::atomic_bool> previewStartGate;
    std::atomic_bool closed=false;
    QMutex mutex;
    bool paused=false,framePosted=false;
    bool firstFrameDelivered = false;
    std::optional<qint64> pendingSeek;
    std::optional<bool> postedWaiting;
    std::function<void()> wake;
    QImage pendingFrame;
    qint64 frameStart=0,frameSpan=0;
    void postError(QString error) {
        postWaiting(false);
        const auto state=shared_from_this();
        QMetaObject::invokeMethod(qApp,[state,error=std::move(error)] {
            if(!state->closed && state->context && state->callbacks.error) state->callbacks.error(error);
        },Qt::QueuedConnection);
    }
    void postReady() {
        if(!callbacks.ready) return; const auto state=shared_from_this();
        QMetaObject::invokeMethod(qApp,[state] { if(!state->closed && state->context && state->callbacks.ready) state->callbacks.ready(); },Qt::QueuedConnection);
    }
    void postWaiting(bool waiting) {
        if(postedWaiting==waiting)return;postedWaiting=waiting;
        if(!callbacks.waiting)return;const auto state=shared_from_this();
        QMetaObject::invokeMethod(qApp,[state,waiting]{if(!state->closed&&state->context&&state->callbacks.waiting)state->callbacks.waiting(waiting);},Qt::QueuedConnection);
    }
    void postFrame(QImage image,qint64 start,qint64 span) {
        {
            QMutexLocker lock(&mutex); pendingFrame=std::move(image); frameStart=start; frameSpan=span;
            if(framePosted) return; framePosted=true;
        }
        const auto state=shared_from_this();
        QMetaObject::invokeMethod(qApp,[state] {
            QImage image; qint64 start=0,span=0;
            { QMutexLocker lock(&state->mutex); image=std::move(state->pendingFrame); start=state->frameStart; span=state->frameSpan; state->framePosted=false; }
            if (!state->closed && state->context && state->callbacks.frame) {
                state->callbacks.frame(std::move(image), start, span);
                if (!state->closed && state->context) {
                    QMutexLocker lock(&state->mutex);
                    if (!state->firstFrameDelivered) {
                        state->firstFrameDelivered = true;
                        if (state->wake) {
                            state->wake();
                        }
                    }
                }
            }
        },Qt::QueuedConnection);
    }
    void run() {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
        while(previewStartGate && !previewStartGate->load(std::memory_order_acquire)) { if(closed) return; QThread::msleep(10); }
        if(closed) return;
        auto device=content.open(); if(!device) { postError("The prepared video could not be read."); return; }
        QEventLoop events; QVideoSink sink; QMediaPlayer player;
        std::unique_ptr<QAudioOutput> audio;
        if(audioEnabled)audio=std::make_unique<QAudioOutput>();
        bool failed = false;
        std::optional<bool> appliedPause;
        qreal appliedVolume=-1.,appliedRate=-1.;
        QObject::connect(&sink,&QVideoSink::videoFrameChanged,&events,[this](const QVideoFrame& frame) {
            if(closed) return;
            auto image=native_video_frame_image(frame); if(!image.isNull()) postFrame(image.copy(),frame.startTime()/1000,std::max<qint64>(0,(frame.endTime()-frame.startTime())/1000));
        });
        QObject::connect(&player,&QMediaPlayer::positionChanged,&events,[this](qint64 value) {
            const auto state=shared_from_this();
            QMetaObject::invokeMethod(qApp,[state,value] { if(!state->closed && state->context && state->callbacks.position) state->callbacks.position(value); },Qt::QueuedConnection);
        });
        if (callbacks.playing) {
            QObject::connect(&player, &QMediaPlayer::playbackStateChanged, &events,
                [this](QMediaPlayer::PlaybackState value) {
                    const auto state = shared_from_this();
                    const bool playing = value == QMediaPlayer::PlayingState;
                    QMetaObject::invokeMethod(qApp, [state, playing] {
                        if (!state->closed && state->context && state->callbacks.playing) {
                            state->callbacks.playing(playing);
                        }
                    }, Qt::QueuedConnection);
                });
        }
        QObject::connect(&player,&QMediaPlayer::durationChanged,&events,[this](qint64 value) {
            const auto state=shared_from_this();
            QMetaObject::invokeMethod(qApp,[state,value] { if(!state->closed && state->context && state->callbacks.duration) state->callbacks.duration(value); },Qt::QueuedConnection);
        });
        QObject::connect(&player,&QMediaPlayer::metaDataChanged,&events,[this,&player] {
            const auto value=player.metaData().value(QMediaMetaData::VideoFrameRate).toDouble();const auto fps=std::isfinite(value)&&value>0?value:0.;const auto state=shared_from_this();
            QMetaObject::invokeMethod(qApp,[state,fps] { if(!state->closed && state->context && state->callbacks.frameRate)state->callbacks.frameRate(fps); },Qt::QueuedConnection);
        });
        QObject::connect(&player,&QMediaPlayer::errorOccurred,&events,[this,&events,&failed](auto,const QString& error) { failed=true; if(!closed) postError(error); events.quit(); });
        const auto applyCommands=[this,&player,&events,&appliedPause,&audio,&appliedVolume,&appliedRate] {
            if(closed) { events.quit(); return; }
            qreal requestedVolume=1.;{QMutexLocker lock(&mutex);requestedVolume=volume;}
            if(audio&&requestedVolume!=appliedVolume){audio->setVolume(float(requestedVolume));appliedVolume=requestedVolume;}
            if(player.mediaStatus()==QMediaPlayer::NoMedia || player.mediaStatus()==QMediaPlayer::LoadingMedia) return;
            bool pause=false; std::optional<qint64> seek; qreal rate=1.;
            {
                QMutexLocker lock(&mutex);
                // Preroll while paused so a short clip cannot finish before GUI handoff.
                pause = paused || (callbacks.frame && !firstFrameDelivered);
                seek = std::exchange(pendingSeek, {});
                rate = playbackRate;
            }
            if(rate!=appliedRate) {
                player.setPlaybackRate(rate); appliedRate=rate;
                const auto accepted=player.playbackRate(); const auto state=shared_from_this();
                QMetaObject::invokeMethod(qApp,[state,accepted] { if(!state->closed && state->context && state->callbacks.playbackRate) state->callbacks.playbackRate(accepted); },Qt::QueuedConnection);
            }
            // Pause first; a pause after a coalesced seek can suppress its frame.
            if (pause && appliedPause != true) {
                appliedPause = true;
                player.pause();
            }
            if (seek) {
                player.setPosition(*seek);
            }
            if (!pause && (appliedPause != false || seek)) {
                appliedPause = false;
                player.play();
            }
        };
        bool readyPosted=false,finishedPosted=false;
        QObject::connect(&player,&QMediaPlayer::mediaStatusChanged,&events,[this,applyCommands,&readyPosted,&finishedPosted](auto status) {
            // BufferingMedia still has enough data to continue playback.
            postWaiting(status==QMediaPlayer::StalledMedia);
            if(!readyPosted && (status==QMediaPlayer::LoadedMedia || status==QMediaPlayer::BufferingMedia || status==QMediaPlayer::BufferedMedia)) { readyPosted=true; postReady(); }
            if(status==QMediaPlayer::EndOfMedia&&!finishedPosted){
                finishedPosted=true;const auto state=shared_from_this();
                QMetaObject::invokeMethod(qApp,[state]{if(!state->closed&&state->context&&state->callbacks.finished)state->callbacks.finished();},Qt::QueuedConnection);
            }else if(status!=QMediaPlayer::EndOfMedia)finishedPosted=false;
            applyCommands();
        });
        { QMutexLocker lock(&mutex); wake=[&events,applyCommands] { QMetaObject::invokeMethod(&events,applyCommands,Qt::QueuedConnection); }; }
        player.setAudioOutput(audio.get()); player.setVideoSink(&sink); player.setLoops(loop?QMediaPlayer::Infinite:1);
        player.setSourceDevice(device.get(),QUrl::fromLocalFile(filename)); applyCommands(); if(!closed && !failed) events.exec();
        { QMutexLocker lock(&mutex); wake={}; }
        QObject::disconnect(&sink,nullptr,&events,nullptr); QObject::disconnect(&player,nullptr,&events,nullptr);
        player.stop();player.setAudioOutput(nullptr);sink.setVideoFrame({}); player.setVideoSink(nullptr); player.setSource({});
#else
        postError("Video playback is unavailable.");
#endif
    }
};

struct NativeCachedVideoRegistry {
    struct Entry { std::shared_ptr<NativeCachedVideoPlayer::State> state; std::unique_ptr<QThread> thread; };
    std::vector<Entry> entries;
    QTimer* reaper=nullptr;
    bool closing=false;
#if defined(Q_OS_WIN) && defined(DESKTOP_HAVE_AUDIO_CAPTURE)
    QPointer<QMediaDevices> audio_provider;
#endif
    static NativeCachedVideoRegistry& instance() {
        static auto* registry=[] {
            auto* result=new NativeCachedVideoRegistry();
            result->reaper=new QTimer(qApp); result->reaper->setSingleShot(true);
            QObject::connect(result->reaper,&QTimer::timeout,qApp,[result] { result->prune(); });
            QObject::connect(qApp,&QCoreApplication::aboutToQuit,qApp,[result] { result->drain(); });
            QObject::connect(qApp,&QObject::destroyed,[result] { delete result; });
            return result;
        }();
        return *registry;
    }
    void prune() {
        bool exiting=false;
        entries.erase(std::remove_if(entries.begin(),entries.end(),[&](const auto& entry) { if(entry.thread->wait(0ul)) return true; exiting=exiting || entry.thread->isFinished(); return false; }),entries.end());
        if(exiting) reaper->start(10);
    }
    void add(std::shared_ptr<NativeCachedVideoPlayer::State> state) {
        if(closing) { state->closed=true; return; }
#if defined(Q_OS_WIN) && defined(DESKTOP_HAVE_AUDIO_CAPTURE)
        if (state->audioEnabled && !audio_provider) {
            Q_ASSERT(qApp && QThread::currentThread() == qApp->thread());
            // Qt's global audio provider must outlive the per-clip worker's apartment.
            audio_provider = new QMediaDevices(qApp);
            QObject::connect(audio_provider.data(), &QMediaDevices::audioOutputsChanged,
                audio_provider.data(), [] {});
        }
#endif
        prune(); auto thread=std::unique_ptr<QThread>(QThread::create([state] { state->run(); }));
        QObject::connect(thread.get(),&QThread::finished,qApp,[this] { reaper->start(0); });
        thread->setObjectName("DesktopCachedVideo"); thread->start(); entries.push_back({std::move(state),std::move(thread)});
    }
    void drain() {
        closing=true; for(auto& entry:entries) { entry.state->closed=true; QMutexLocker lock(&entry.state->mutex); if(entry.state->wake) entry.state->wake(); }
        // Keep the GUI dispatcher alive while codec threads leave. In
        // particular Windows accessibility/driver teardown may need it.
        while(!entries.empty()) { prune(); if(!entries.empty()) { QCoreApplication::processEvents(QEventLoop::AllEvents,10); QThread::msleep(1); } }
    }
};

NativeCachedVideoPlayer::NativeCachedVideoPlayer(PreparedFileContent content,QString filename,QObject* context,Callbacks callbacks,bool loop,bool paused,std::shared_ptr<std::atomic_bool> preview_start_gate,bool enable_audio,qreal volume)
    :state_(std::make_shared<State>()) {
    state_->content=std::move(content); state_->filename=std::move(filename); state_->context=context; state_->callbacks=std::move(callbacks); state_->loop=loop; state_->paused=paused; state_->previewStartGate=std::move(preview_start_gate);
    state_->audioEnabled=enable_audio;state_->volume=std::clamp(std::isfinite(volume)?volume:1.,0.,1.);
    if(!paused) start();
}
NativeCachedVideoPlayer::~NativeCachedVideoPlayer() { state_->closed=true; QMutexLocker lock(&state_->mutex); if(state_->wake) state_->wake(); }
void NativeCachedVideoPlayer::start() { if(state_->started) return; state_->started=true; NativeCachedVideoRegistry::instance().add(state_); }
void NativeCachedVideoPlayer::setPaused(bool paused) { { QMutexLocker lock(&state_->mutex); if(state_->paused!=paused) { state_->paused=paused; if(state_->wake) state_->wake(); } } if(!paused) start(); }
void NativeCachedVideoPlayer::seek(qint64 position) {
    {
        QMutexLocker lock(&state_->mutex);
        state_->pendingSeek = std::max<qint64>(0, position);
        if (state_->wake) {
            state_->wake();
        }
    }
    start();
}
void NativeCachedVideoPlayer::setVolume(qreal volume) {QMutexLocker lock(&state_->mutex);state_->volume=std::clamp(std::isfinite(volume)?volume:1.,0.,1.);if(state_->wake)state_->wake();}
void NativeCachedVideoPlayer::setPlaybackRate(qreal rate) {QMutexLocker lock(&state_->mutex);state_->playbackRate=std::clamp(std::isfinite(rate)?rate:1.,.5,2.5);if(state_->wake)state_->wake();}

bool NativeVideoModifications::geometryChanged() const {
    return rotation%360 || flipped || (crop.isValid() && crop!=QRectF(0,0,1,1));
}
bool NativeVideoModifications::modified(qint64 duration,bool hasAudio) const {
    return geometryChanged() || quality>0 || gif==hasAudio || from>0 || (till>0 && till<duration);
}

namespace {
QString video_stamp(qint64 value,int precision=1) {
    value=std::max<qint64>(0,value); const auto seconds=value/1000;
    auto text=seconds>=3600 ? QString("%1:%2:%3").arg(seconds/3600).arg((seconds/60)%60,2,10,QChar('0')).arg(seconds%60,2,10,QChar('0')) : QString("%1:%2").arg(seconds/60).arg(seconds%60,2,10,QChar('0'));
    return text+'.'+QString::number(value%1000).rightJustified(3,'0').left(precision);
}
std::optional<qint64> video_parse_stamp(QString text) {
    const auto parts=text.trimmed().split(':'); if(parts.isEmpty() || parts.size()>3) return {};
    qint64 seconds=0; for(int i=0;i+1<parts.size();++i) { bool ok=false; const auto value=parts[i].toInt(&ok); if(!ok || value<0) return {}; seconds=seconds*60+value; }
    const auto last=parts.back(); const auto dot=std::max(last.lastIndexOf('.'),last.lastIndexOf(','));
    const auto whole=dot<0?last:last.left(dot),fraction=dot<0?QString():last.mid(dot+1); if(whole.isEmpty() && fraction.isEmpty()) return {};
    bool ok=true; const auto value=whole.isEmpty()?0:whole.toInt(&ok); if(!ok || value<0) return {};
    const auto digits=fraction.left(3); const auto milliseconds=digits.isEmpty()?0:digits.toInt(&ok); if(!ok || milliseconds<0) return {};
    return (seconds*60+value)*1000+milliseconds*(digits.size()==1?100:digits.size()==2?10:1);
}
class VideoEditorBar final : public QWidget {
public:
    explicit VideoEditorBar(QWidget* parent):QWidget(parent) { setAttribute(Qt::WA_NoSystemBackground); setStyleSheet("background:transparent;border:none;"); }
protected:
    void paintEvent(QPaintEvent*) override { QPainter p(this); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(native_theme_color("roundedBg",QColor(0,0,0,50))); p.drawRoundedRect(rect(),24,24); }
};
struct VideoTimelineFrames { QVector<QImage> images; qint64 from=0,span=0; int boxWidth=1; qreal dpr=1; };
class VideoEditorTimeline final : public QWidget {
public:
    explicit VideoEditorTimeline(QWidget* parent):QWidget(parent) {
        setObjectName("videoEditorTimeline"); setFixedHeight(95); setMouseTracking(true); setFocusPolicy(Qt::StrongFocus); setAccessibleName("Video trim, position and cover timeline"); setStyleSheet("background:transparent;border:none;");
        edit_=new QLineEdit(this); edit_->setObjectName("videoEditorDurationInput"); edit_->setStyleSheet("QLineEdit {background:transparent;color:white;border:none;padding:0;font:600 12px 'Open Sans';}"); edit_->setAlignment(Qt::AlignCenter); edit_->hide();
        edit_->setInputMethodHints(Qt::ImhFormattedNumbersOnly|Qt::ImhNoPredictiveText); edit_->installEventFilter(this);
        QObject::connect(edit_,&QLineEdit::textEdited,this,[this](const QString& text) {
            QString clean; int cursor=0; const int before=edit_->cursorPosition();
            for(int i=0;i<text.size();++i) { const auto c=text[i]; if(c.digitValue()>=0) clean+=QChar('0'+c.digitValue()); else if(QString::fromUtf8(":., -–—").contains(c)) clean+=c; if(i<before) cursor=clean.size(); }
            if(clean!=text) { const QSignalBlocker blocker(edit_); edit_->setText(clean); edit_->setCursorPosition(cursor); }
        });
        QObject::connect(&scroll_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { setView(zoom_,value.toDouble()); });
        QObject::connect(&hintLeft_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { leftOpacity_=value.toDouble(); update(); }); QObject::connect(&hintRight_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { rightOpacity_=value.toDouble(); update(); });
        QObject::connect(&edge_,&QTimer::timeout,this,[this] { const auto r=strip(); const int x=last_.x()-grabShift_,over=x<r.x()?x-r.x():x>r.x()+r.width()?x-r.x()-r.width():0; const auto step=std::clamp(over*9.*.016,-3.*r.width()*.016,3.*r.width()*.016); const auto before=view_from_; setView(zoom_,view_from_+step*visibleSpan()/r.width()); if(view_from_!=before) apply(last_); });
    }
    qint64 duration=1,from=0,till=1,cover=0,position=0;
    QSize dimensions;
    VideoTimelineFrames frames,loading;
    QString sizeLabel;
    std::function<void()> rangeChanged;
    std::function<void(bool,bool)> draggingChanged;
    std::function<void(int,qint64)> changed;
    bool dragging() const { return drag_>=1 && drag_<=4; }
    bool draggingHead() const { return drag_==3; }
    qint64 visibleFrom() const { return qRound64(view_from_); }
    qint64 visibleTill() const { return qRound64(std::min<qreal>(duration,view_from_+visibleSpan())); }
    QPoint coverDot() const { return QPoint(xAt(cover),strip().y()-12); }
    bool hiddenLeft() const { return zoom_>1 && xAt(till)<=strip().x(); }
    bool hiddenRight() const { return zoom_>1 && xAt(from)>=strip().x()+strip().width(); }
    QRect hintRect(bool left) const { const auto r=strip(); return QRect(left?r.x()+4:r.x()+r.width()-22,r.y()+(r.height()-20)/2,18,20); }
    int handleWidth() const { return 4+qRound(7.*std::clamp(xAt(till)-xAt(from),0,33)/33); }
    void rangeUpdated() { setAccessibleDescription(QString("Selection %1 to %2; cover %3; zoom %4%").arg(video_stamp(from),video_stamp(till),video_stamp(cover),QString::number(zoom_*100,'f',0))); updateHints(); update(); }
    QRect strip() const { return QRect(11,35,std::max(1,width()-22),54); }
    int xAt(qint64 value) const { return strip().x()+qRound((value-view_from_)*strip().width()/visibleSpan()); }
    qint64 timeAt(int x) const { return std::clamp<qint64>(qRound64(view_from_+(x-strip().x())*visibleSpan()/strip().width()),0,duration); }
    qreal visibleSpan() const { return std::max<qreal>(1,duration/zoom_); }
    QString durationText() const { return till-from>=duration?video_stamp(till-from):video_stamp(from)+QString::fromUtf8(" – ")+video_stamp(till); }
    bool sizeShown() const { QFont f("Open Sans"); f.setPixelSize(12); f.setWeight(QFont::DemiBold); const QFontMetrics fm(f); return !sizeLabel.isEmpty() && fm.horizontalAdvance(durationText())+12+fm.horizontalAdvance(sizeLabel)<=width(); }
    QRect labelRect() const {
        QFont f("Open Sans"); f.setPixelSize(12); f.setWeight(QFont::DemiBold); const QFontMetrics fm(f);
        const int reserved=sizeShown()?fm.horizontalAdvance(sizeLabel)+12:0;
        const int w=std::min(std::max(1,width()-reserved),fm.horizontalAdvance(durationText())); const int center=(std::max(xAt(from),strip().x())+std::min(xAt(till),strip().x()+strip().width()))/2;
        return QRect(std::clamp(center-w/2,0,std::max(0,width()-reserved-w)),0,w,18);
    }
    bool commitEdit(bool apply=true,bool restoreFocus=false) {
        if(!edit_->isVisible()) return true;
        const auto text=edit_->text(); { const QSignalBlocker blocker(edit_); edit_->hide(); } if(restoreFocus && focusReturn_ && focusReturn_->isVisible()) focusReturn_->setFocus(); focusReturn_=nullptr;
        if(apply) {
            const auto parts=text.split(QRegularExpression("[\\s\\-\\x{2013}\\x{2014}]+"),Qt::SkipEmptyParts);
            if(!parts.isEmpty() && parts.size()<=2) {
                const auto a=parts.size()==2?video_parse_stamp(parts.front()):std::optional<qint64>(from),b=video_parse_stamp(parts.back());
                if(a && b) { const auto minimum=std::min<qint64>(100,duration); from=std::clamp<qint64>(std::min(*a,*b),0,duration-minimum); till=std::clamp<qint64>(std::max(*a,*b),from+minimum,duration); cover=std::clamp(cover,from,till); if(changed) changed(0,from); if(hiddenLeft() || hiddenRight()) scrollToSelection(); }
            }
        }
        rangeUpdated(); return true;
    }
protected:
    bool eventFilter(QObject* watched,QEvent* event) override {
        if(watched==edit_ && edit_->isVisible()) {
            if(event->type()==QEvent::KeyPress) { const auto key=static_cast<QKeyEvent*>(event)->key(); if(key==Qt::Key_Escape || key==Qt::Key_Return || key==Qt::Key_Enter) { commitEdit(key!=Qt::Key_Escape,true); return true; } }
            else if(event->type()==QEvent::FocusOut) { const auto reason=static_cast<QFocusEvent*>(event)->reason(); if(reason!=Qt::PopupFocusReason && reason!=Qt::ActiveWindowFocusReason) commitEdit(); }
        }
        return QWidget::eventFilter(watched,event);
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing); const auto s=strip(); QPainterPath clip; clip.addRoundedRect(s,6,6); p.save(); p.setClipPath(clip); p.fillRect(s,native_theme_color("mediaviewPipPlaybackInactive",QColor(255,255,255,70)));
        const auto paintFrames=[&](const VideoTimelineFrames& set) {
            const int count=int(set.images.size()); if(!count || set.span<=0) return;
            for(int i=0;i<count;++i) {
                const auto& image=set.images[i]; if(image.isNull()) continue;
                const int left=xAt(set.from+i*set.span/count),right=xAt(set.from+(i+1)*set.span/count); if(right<=s.x() || left>=s.x()+s.width()) continue;
                const int natural=std::max(1,set.boxWidth),slot=std::max(1,right-left); const auto dpr=image.devicePixelRatio();
                const auto part=[&](int x,int width,int source) { p.drawImage(QRect(x,s.y(),width,s.height()),image,QRect(qRound(source*dpr),0,qRound(width*dpr),image.height())); };
                if(slot<=natural) part(left,slot,(natural-slot)/2); else for(int x=left;x<right;x+=natural) part(x,std::min(natural,right-x),0);
            }
        };
        paintFrames(frames); paintFrames(loading);
        p.fillRect(QRect(s.left(),s.top(),std::clamp(xAt(from)-s.left(),0,s.width()),s.height()),native_theme_color("mediaviewCaptionBg",QColor(0,0,0,127)));
        p.fillRect(QRect(std::clamp(xAt(till),s.left(),s.right()+1),s.top(),std::max(0,s.right()+1-xAt(till)),s.height()),native_theme_color("mediaviewCaptionBg",QColor(0,0,0,127))); p.restore();
        const int handle=handleWidth(),left=xAt(from),right=xAt(till);
        const auto fg=native_theme_color("mediaviewControlFg",Qt::white),dim=native_theme_color("mediaviewCaptionBg",QColor(0,0,0,127));
        p.save(); p.setClipRect(left>=s.left()?s.left()-handle:s.left(),0,s.width()+(left>=s.left()?handle:0)+(right<=s.x()+s.width()?handle:0),height());
        QPainterPath frame,inner; frame.addRoundedRect(QRectF(left-handle,s.y(),std::max(1,right-left)+2*handle,54),6,6); inner.addRect(QRectF(left,s.y()+2,std::max(0,right-left),50)); p.fillPath(frame.subtracted(inner),fg);
        p.setPen(Qt::NoPen); p.setBrush(dim); for(int x:{left-handle+(handle-2)/2,right+(handle-2)/2}) p.drawRoundedRect(QRect(x,s.y()+19,2,16),1,1); p.restore(); p.setBrush(fg);
        if(xAt(position)>=s.x() && xAt(position)<=s.x()+s.width()) { const QRectF head(xAt(position)-1.5,s.y()-5,3,64); p.setPen(Qt::NoPen); p.setBrush(dim); p.drawRoundedRect(head.adjusted(-1,-1,1,1),2.5,2.5); p.setBrush(fg); p.drawRoundedRect(head,1.5,1.5); }
        const auto dot=QPointF(coverDot()); if(dot.x()>=s.x() && dot.x()<=s.x()+s.width()) { p.setPen(Qt::NoPen); p.setBrush(native_theme_color("callAnswerBg",QColor("#4cba75"))); p.drawEllipse(dot,drag_==3?4.5:2.5,drag_==3?4.5:2.5); }
        QFont f("Open Sans"); f.setPixelSize(12); f.setWeight(QFont::DemiBold); p.setFont(f); p.setPen(native_theme_color("mediaviewCaptionFg",QColor(255,255,255,217)));
        if(!edit_->isVisible()) p.drawText(labelRect(),Qt::AlignCenter,QFontMetrics(f).elidedText(durationText(),Qt::ElideRight,labelRect().width()));
        if(sizeShown()) p.drawText(QRect(0,0,width(),18),Qt::AlignRight|Qt::AlignVCenter,sizeLabel);
        if(zoom_>1.001) {
            const auto shown=std::clamp((zoom_-1)/.25,0.,1.); const qreal y=s.y()+s.height()-5,w=std::clamp(s.width()*visibleSpan()/duration,qreal(std::min(16,s.width())),qreal(s.width())),x=s.x()+(s.width()-w)*view_from_/std::max<qreal>(1,duration-visibleSpan());
            p.setPen(Qt::NoPen); auto color=fg; color.setAlphaF(color.alphaF()*.18*shown); p.setBrush(color); p.drawRoundedRect(QRectF(s.x(),y,s.width(),2),1,1); color=fg; color.setAlphaF(color.alphaF()*.5*shown); p.setBrush(color); p.drawRoundedRect(QRectF(x,y,w,2),1,1);
            const auto selection=native_theme_color("windowBgActive",QColor("#168acd")); p.setBrush(selection); p.drawRoundedRect(QRectF(s.x()+qreal(from)*s.width()/duration,y-.5,std::max(3.,qreal(till-from)*s.width()/duration),3),1.5,1.5);
        }
        for(bool left:{true,false}) if(const auto alpha=left?leftOpacity_:rightOpacity_;alpha>0) {
            p.save(); p.setOpacity(alpha); const auto r=hintRect(left); auto bg=dim; bg.setAlphaF(std::min(1.,bg.alphaF()*1.6)); p.setPen(Qt::NoPen); p.setBrush(bg); p.drawRoundedRect(r,6,6); p.setPen(QPen(fg,2,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin)); p.setBrush(Qt::NoBrush); const auto c=QRectF(r).center(); const qreal tip=c.x()+(left?-2.5:2.5),base=c.x()+(left?2.5:-2.5); QPainterPath arrow; arrow.moveTo(base,c.y()-5); arrow.lineTo(tip,c.y()); arrow.lineTo(base,c.y()+5); p.drawPath(arrow); p.restore();
        }
    }
    void mousePressEvent(QMouseEvent* e) override {
        if(e->button()!=Qt::LeftButton && e->button()!=Qt::MiddleButton) return; if(edit_->isVisible()) { commitEdit(); return; }
        if(labelRect().contains(e->pos())) {
            scroll_.stop(); focusReturn_=QApplication::focusWidget(); QFont f("Open Sans"); f.setPixelSize(12); f.setWeight(QFont::DemiBold); const QFontMetrics fm(f);
            const int w=fm.horizontalAdvance(video_stamp(duration,3)+QString::fromUtf8(" – ")+video_stamp(duration,3))+4,available=width()-(sizeShown()?fm.horizontalAdvance(sizeLabel)+12:0);
            edit_->setGeometry(std::clamp(labelRect().center().x()-w/2,0,std::max(0,available-w)),(18-fm.height())/2,w,fm.height()); edit_->setText(video_stamp(from,3)+QString::fromUtf8(" – ")+video_stamp(till,3)); edit_->show(); edit_->setFocus(); edit_->selectAll(); return;
        }
        if((hiddenLeft() && hintRect(true).contains(e->pos())) || (hiddenRight() && hintRect(false).contains(e->pos()))) { scrollToSelection(); e->accept(); return; }
        const auto s=strip(); const int x=e->pos().x(),left=xAt(from),right=xAt(till),inside=std::min(12,std::max(1,(right-left)/3)),handle=handleWidth();
        if(e->button()==Qt::MiddleButton) drag_=5;
        else if(e->modifiers()&(Qt::ShiftModifier|Qt::AltModifier)) drag_=4;
        else if(left>=s.x() && left<=s.x()+s.width() && x>=left-handle-12 && x<=left+inside) drag_=1;
        else if(right>=s.x() && right<=s.x()+s.width() && x>=right-inside && x<=right+handle+12) drag_=2;
        else if(x>left && x<right) drag_=3;
        else if(zoom_>1 && x>=s.x()-23 && x<=s.x()+s.width()+23) drag_=5;
        grabShift_=drag_==1?x-left:drag_==2?x-right:0; last_=e->pos(); grabStart_=timeAt(x); startFrom_=from; startTill_=till; startCover_=cover; scroll_.stop();
        if(draggingChanged && dragging()) draggingChanged(true,draggingHead()); apply(e->pos()); e->accept();
    }
    void mouseMoveEvent(QMouseEvent* e) override { if(drag_) { apply(e->pos()); e->accept(); } else setCursor((std::abs(e->position().x()-xAt(from))<=12 || std::abs(e->position().x()-xAt(till))<=12)?Qt::SizeHorCursor:Qt::PointingHandCursor); }
    void mouseReleaseEvent(QMouseEvent* e) override { if(drag_) { apply(e->pos()); const bool selection=dragging(),head=draggingHead(); drag_=0; edge_.stop(); if(selection && draggingChanged) draggingChanged(false,head); if(changed) changed(6,position); update(); e->accept(); } }
    void wheelEvent(QWheelEvent* e) override {
        scroll_.stop(); const auto angle=e->angleDelta();
        if(std::abs(angle.x())>std::abs(angle.y()) || e->modifiers().testFlag(Qt::ShiftModifier)) { const auto pixels=e->pixelDelta().isNull()?QPointF(angle)/8.:QPointF(e->pixelDelta()); const auto delta=std::abs(angle.x())>std::abs(angle.y())?pixels.x():pixels.y(); setView(zoom_,view_from_-delta*visibleSpan()/strip().width()); }
        else { const auto at=timeAt(qRound(e->position().x())); const auto ratio=(e->position().x()-strip().x())/strip().width(); const auto zoom=std::clamp(zoom_*std::pow(1.2,angle.y()/120.),1.,std::max(1.,duration/2000.)); setView(zoom,at-ratio*std::max<qreal>(1,duration/zoom)); }
        e->accept();
    }
    bool event(QEvent* e) override { if(e->type()==QEvent::NativeGesture) { const auto* gesture=static_cast<QNativeGestureEvent*>(e); if(gesture->gestureType()==Qt::SmartZoomNativeGesture) { setView(1,0); return true; } if(gesture->gestureType()==Qt::ZoomNativeGesture) { const auto zoom=std::clamp(zoom_*(1+gesture->value()),1.,std::max(1.,duration/2000.)); const auto x=gesture->position().x(); setView(zoom,timeAt(qRound(x))-(x-strip().x())*duration/zoom/strip().width()); return true; } } if(e->type()==QEvent::Hide) { const bool selection=dragging(),head=draggingHead(); drag_=0; edge_.stop(); if(selection && draggingChanged) draggingChanged(false,head); } const bool result=QWidget::event(e); if(e->type()==QEvent::DevicePixelRatioChange && rangeChanged) rangeChanged(); return result; }
    void resizeEvent(QResizeEvent*) override { if(rangeChanged) rangeChanged(); }
    void keyPressEvent(QKeyEvent* e) override { if(e->key()==Qt::Key_Left || e->key()==Qt::Key_Right) { cover=position=std::clamp<qint64>(cover+(e->key()==Qt::Key_Left?-100:100),from,till); if(changed) changed(3,cover); update(); e->accept(); } else QWidget::keyPressEvent(e); }
private:
    void setView(qreal zoom,qreal start) { zoom_=std::clamp(zoom,1.,std::max(1.,duration/2000.)); view_from_=std::clamp(start,0.,std::max<qreal>(0,duration-visibleSpan())); rangeUpdated(); if(rangeChanged) rangeChanged(); }
    void updateHints() { const auto toggle=[this](bool next,bool& shown,NativeVariantAnimation& animation,qreal value) { if(next==shown) return; shown=next; animation.stop(); animation.setStartValue(value); animation.setEndValue(next?1.:0.); animation.setDuration(150); animation.start(); }; toggle(hiddenLeft(),leftShown_,hintLeft_,leftOpacity_); toggle(hiddenRight(),rightShown_,hintRight_,rightOpacity_); }
    void scrollToSelection() { const auto span=visibleSpan(); const auto target=std::clamp<qreal>(till-from<=span?(from+till)/2.-span/2:from,0,std::max<qreal>(0,duration-span)); scroll_.stop(); scroll_.setStartValue(view_from_); scroll_.setEndValue(target); scroll_.setDuration(250); scroll_.setEasingCurve(QEasingCurve::OutCubic); scroll_.start(); }
    void apply(QPoint point) {
        const auto value=timeAt(point.x()-grabShift_); const auto minimum=std::min<qint64>(100,duration);
        if(drag_==1) { from=std::clamp<qint64>(value,0,std::max<qint64>(0,till-minimum)); cover=std::clamp(cover,from,till); }
        else if(drag_==2) { till=std::clamp<qint64>(value,std::min(duration,from+minimum),duration); cover=std::clamp(cover,from,till); }
        else if(drag_==3) cover=position=std::clamp(value,from,till);
        else if(drag_==4) { const auto span=startTill_-startFrom_,next=std::clamp<qint64>(startFrom_+value-grabStart_,0,duration-span); from=next; till=from+span; cover=position=std::clamp(startCover_+next-startFrom_,from,till); }
        else if(drag_==5) setView(zoom_,view_from_-(point.x()-last_.x())*visibleSpan()/strip().width());
        last_=point;
        if(dragging() && zoom_>1 && (point.x()-grabShift_<strip().x() || point.x()-grabShift_>strip().x()+strip().width())) { if(!edge_.isActive()) edge_.start(16); } else edge_.stop();
        if(changed && drag_ && drag_!=5) changed(drag_==3?3:0,drag_==3?cover:drag_==2?till:from); rangeUpdated();
    }
    QLineEdit* edit_; QPointer<QWidget> focusReturn_; int drag_=0,grabShift_=0; QPoint last_; qreal zoom_=1,view_from_=0,leftOpacity_=0,rightOpacity_=0; bool leftShown_=false,rightShown_=false; qint64 grabStart_=0,startFrom_=0,startTill_=0,startCover_=0; QTimer edge_; NativeVariantAnimation scroll_,hintLeft_,hintRight_;
};

class VideoEditorQuality final : public QWidget {
public:
    explicit VideoEditorQuality(QWidget* parent):QWidget(parent) { setObjectName("videoEditorQuality"); setFixedHeight(32); setFocusPolicy(Qt::StrongFocus); setAccessibleName("Video quality"); setCursor(Qt::PointingHandCursor); setStyleSheet("background:transparent;"); QObject::connect(&shift_,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { active_=value.toDouble(); update(); }); }
    QVector<int> levels; int value=0; std::function<void(int)> changed;
    void setLevels(QVector<int> next) { if(next==levels) return; const int was=value; levels=std::move(next); value=0; for(int side:levels) if(side==was || (was && side>was)) { value=side; break; } shift_.stop(); active_=std::max(0,int(levels.indexOf(value))); update(); if(value!=was && changed) changed(value); }
    void choose(int choice) { if(!levels.contains(choice)) choice=0; if(value==choice) return; const int before=std::max(0,int(levels.indexOf(value))); value=choice; shift_.stop(); shift_.setStartValue(active_<0?before:active_); shift_.setEndValue(std::max(0,int(levels.indexOf(value)))); shift_.setDuration(120); shift_.start(); update(); if(changed) changed(value); }
protected:
    void paintEvent(QPaintEvent*) override {
        const int count=int(levels.size()); if(count<2) return; QPainter p(this); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen);
        const auto foreground=native_theme_color("mediaviewControlFg",Qt::white); const auto line=native_theme_color("mediaviewPipPlaybackInactive",QColor(255,255,255,100));
        for(int i=0;i+1<count;++i) { const qreal left=dotX(i)+7.5,right=dotX(i+1)-7.5; if(right>left) { p.setBrush(line); p.drawRoundedRect(QRectF(left,4.5,right-left,2),1,1); } }
        const qreal active=active_<0?levels.indexOf(value):active_;
        for(int i=0;i<count;++i) { const auto distance=std::min(1.,std::abs(active-i)),size=11.-4*distance; p.setBrush(foreground); p.setOpacity(distance<1?1.:.6); p.drawEllipse(QRectF(dotX(i)-size/2,5.5-size/2,size,size)); }
        p.setOpacity(1); QFont font("Open Sans"); font.setPixelSize(12); font.setWeight(QFont::DemiBold); p.setFont(font); const QFontMetrics fm(font); QStringList labels; int total=0; for(int side:levels) { labels.push_back(side?QString::number(side)+"p":"Original"); total+=fm.horizontalAdvance(labels.back()); }
        if(total+(count-1)*fm.height()<=width()) for(int i=0;i<count;++i) { const int w=fm.horizontalAdvance(labels[i]); p.setPen(levels[i]==value?foreground:native_theme_color("mediaviewCaptionFg",QColor(255,255,255,217))); p.drawText(QPoint(std::clamp(dotX(i)-w/2,0,std::max(0,width()-w)),16+fm.ascent()),labels[i]); }
        else { p.setPen(foreground); p.drawText(QRect(0,16,width(),fm.height()),Qt::AlignHCenter|Qt::AlignTop,labels[std::max(0,int(levels.indexOf(value)))]); }
    }
    void mousePressEvent(QMouseEvent* e) override { if(e->button()==Qt::LeftButton && levels.size()>1) { pressed_=true; chooseAt(e->position().x()); e->accept(); } }
    void mouseMoveEvent(QMouseEvent* e) override { if(pressed_) { chooseAt(e->position().x()); e->accept(); } }
    void mouseReleaseEvent(QMouseEvent* e) override { if(e->button()==Qt::LeftButton && std::exchange(pressed_,false)) { chooseAt(e->position().x()); e->accept(); } }
    void keyPressEvent(QKeyEvent* e) override { if(e->key()==Qt::Key_Left || e->key()==Qt::Key_Right) { const int index=std::clamp(int(levels.indexOf(value))+(e->key()==Qt::Key_Left?-1:1),0,int(levels.size())-1); if(index>=0 && index<levels.size()) choose(levels[index]); e->accept(); } else QWidget::keyPressEvent(e); }
private:
    int dotX(int index) const { return 18+std::max(1,width()-36)*index/std::max(1,int(levels.size())-1); }
    void chooseAt(qreal x) { const auto index=std::clamp(qRound(std::clamp(x-18,0.,qreal(std::max(1,width()-36)))*(levels.size()-1)/std::max(1,width()-36)),0,int(levels.size())-1); choose(levels[index]); }
    bool pressed_=false; qreal active_=-1; NativeVariantAnimation shift_;
};
class VideoCoverOverlay final : public QWidget {
public:
    explicit VideoCoverOverlay(QWidget* parent):QWidget(parent) { setObjectName("videoEditorCoverOverlay"); setAttribute(Qt::WA_TransparentForMouseEvents); setAttribute(Qt::WA_NoSystemBackground); setStyleSheet("background:transparent;border:none;"); }
    std::function<void(QPainter&)> paint;
protected:
    void paintEvent(QPaintEvent*) override { QPainter p(this); p.setRenderHint(QPainter::Antialiasing); p.setRenderHint(QPainter::SmoothPixmapTransform); if(paint) paint(p); }
};
} // namespace

struct NativeVideoEditor::Impl {
    NativeVideoEditor* q=nullptr;
    ::telegram_like::client::files::PreparedFileContent content;
    QString filename;
    QSize dimensions;
    qint64 duration=1;
    bool hasAudio=false,userPaused=false,gif=false,seekCover=false,failed=false;
    QImage background,current,cover;
    NativePhotoEditor* crop=nullptr;
    VideoEditorTimeline* timeline=nullptr;
    VideoEditorQuality* quality=nullptr;
    VideoEditorBar* bar=nullptr;
    PhotoControl *rotate=nullptr,*flip=nullptr,*gifButton=nullptr;
    PhotoEdgeControl *cancel=nullptr,*done=nullptr;
    std::optional<QPoint> tap;
    bool moved=false;
    QToolButton* play=nullptr;
    VideoCoverOverlay* coverOverlay=nullptr;
    QImage bubbleImage;
    NativeVariantAnimation bubbleAnimation,captureAnimation;
    QTimer bubbleHide,seekTimer;
    QElapsedTimer bubbleClock;
    qreal bubbleShown=0,captureShown=0;
    bool bubbleVisible=false,captureActive=false,dragCover=false;
    bool finishing=false,applied=false;
    qint64 coverReadyFor=0,coverFailedFor=-1;
    int coverGeneration=0;
    QTimer coverTimeout;
    std::shared_ptr<std::atomic_bool> previewCoverStartGate;
    std::optional<qint64> pendingSeek;
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    std::unique_ptr<NativeCachedVideoPlayer> player,framesPlayer,coverPlayer;
    std::unique_ptr<QTimer> framesTimeout,framesReload;
    QVector<VideoTimelineFrames> frameCache;
    int frameIndex=-1;
    int framesGeneration=0;
    bool framePending=false;
#endif
    NativeVideoModifications collect() const {
        return {crop->normalizedVideoCrop(),crop->videoRotation(),crop->videoFlipped(),timeline->from,timeline->till,timeline->cover,quality->value,gif};
    }
    void layout() {
        const int w=std::max(1,std::min(422,q->width()-40)),left=(q->width()-w)/2;
        const bool hasQuality=quality->levels.size()>1;
        const int controls=10+95+(hasQuality?6+32:0)+12+48+16,top=std::max(20,q->height()-controls);
        crop->setGeometry(0,0,q->width(),top); timeline->setGeometry(left,top+10,w,95);
        quality->setVisible(hasQuality); if(hasQuality) quality->setGeometry(left,top+111,w,32);
        bar->setGeometry(left,top+10+95+(hasQuality?38:0)+12,w,48);
        const QVector<QWidget*> buttons={cancel,rotate,flip,gifButton,done}; int total=0; for(auto* button:buttons) total+=button->width(); const auto step=std::max(0.,(w-total)/4.); qreal x=0;
        for(auto* button:buttons) { button->move(qRound(x),(48-button->height())/2); x+=button->width()+step; }
        crop->lower(); timeline->raise(); quality->raise(); bar->raise();
        play->move(crop->visualCrop().center().toPoint()-QPoint(34,34)); play->setVisible(userPaused); play->raise();
        if(coverOverlay) { coverOverlay->setGeometry(q->rect()); coverOverlay->raise(); coverOverlay->update(); } q->update();
    }
    void refreshQuality() {
        auto size=QSizeF(dimensions); if(crop->videoRotation()%180) size.transpose(); const auto rect=crop->normalizedVideoCrop(); size=QSizeF(size.width()*rect.width(),size.height()*rect.height());
        const auto shorter=std::min(size.width(),size.height()); QVector<int> levels; for(int side:{360,480,720,1080}) if(side<shorter) levels.push_back(side); levels.push_back(0);
        const bool changed=levels!=quality->levels; quality->setLevels(std::move(levels)); quality->update(); if(changed) layout(); refreshEstimate();
    }
    void refreshEstimate() {
        // The native editor leaves this label empty without an encoder probe.
        // A pixel-area/file-size ratio is not a valid encoded-size estimate.
        const auto amount=content.size();
        const auto label=amount<1024?QString::number(amount)+" B":amount<1024*1024?QString::number(amount/1024)+" KB":QString::number(amount/(1024.*1024.),'f',1)+" MB";
        timeline->sizeLabel=collect().modified(duration,hasAudio)?QString():label; timeline->update();
    }
    void seek(qint64 value,bool forCover) {
        timeline->position=std::clamp(value,timeline->from,timeline->till); seekCover=forCover;
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
        if(player) { if(forCover || timeline->dragging()) player->setPaused(true); pendingSeek=timeline->position; if(!seekTimer.isActive()) seekTimer.start(120); }
#endif
        timeline->update(); if(forCover) updateBubble();
    }
    void flushSeek() {
        seekTimer.stop();
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
        if(player && pendingSeek) player->seek(*pendingSeek);
#endif
        pendingSeek.reset();
    }
    void finishIfReady() {
        if(!finishing) return;
        if(coverFailedFor==timeline->cover) { finishing=false; done->setEnabled(true); return; }
        if(coverReadyFor!=timeline->cover) return;
        finishing=false; done->setEnabled(true); applied=true; emit q->applyRequested();
    }
    void requestCover() {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
        if(coverReadyFor==timeline->cover || coverFailedFor==timeline->cover || coverPlayer) return;
        const auto requested=timeline->cover; const auto generation=++coverGeneration;
        q->setProperty("videoCoverPending",true); q->setProperty("videoCoverDecoderReady",false); q->setProperty("videoCoverFailure",QString());
        NativeCachedVideoPlayer::Callbacks callbacks;
        const auto failed=[this,generation,requested](QString reason) {
            if(generation!=coverGeneration) return; coverTimeout.stop(); coverPlayer.reset(); coverFailedFor=requested;
            if(requested!=timeline->cover) requestCover();
            else { if(reason.isEmpty()) reason="The video frame could not be loaded."; q->setProperty("videoCoverPending",false); q->setProperty("videoCoverFailure",reason); finishIfReady(); emit q->coverLoadFailed(reason); }
        };
        callbacks.error=failed;
        callbacks.ready=[this,generation] { if(generation==coverGeneration) { q->setProperty("videoCoverDecoderReady",true); coverTimeout.start(kNativeLocalVideoWatchdogMs); } };
        callbacks.frame=[this,generation,requested](QImage image,qint64 start,qint64 span) {
            if(generation!=coverGeneration || start+std::max<qint64>(1,span)<requested) return;
            coverTimeout.stop(); coverPlayer.reset();
            if(requested==timeline->cover) { cover=std::move(image); coverReadyFor=requested; q->setProperty("videoCoverPending",false); q->setProperty("videoCoverReadyFor",requested); refreshBubble(); }
            else requestCover();
            finishIfReady();
        };
        QObject::disconnect(&coverTimeout,nullptr,q,nullptr); QObject::connect(&coverTimeout,&QTimer::timeout,q,[failed] { failed("Timed out waiting for the local video decoder."); }); coverTimeout.start(kNativeLocalVideoWatchdogMs);
        coverPlayer=std::make_unique<NativeCachedVideoPlayer>(content,filename,q,std::move(callbacks),false,true,previewCoverStartGate); coverPlayer->seek(requested); coverPlayer->setPaused(false);
#endif
    }
    void requestDone() {
        if(applied || finishing || !timeline->commitEdit()) return;
        // A failed decode can be retried;it must never commit the old poster.
        if(coverFailedFor==timeline->cover) coverFailedFor=-1;
        flushSeek(); finishing=true; done->setEnabled(false); requestCover(); finishIfReady();
    }
    QRectF bubbleRect() const {
        const auto size=bubbleImage.size().scaled(62,62,Qt::KeepAspectRatio); const auto dot=timeline->mapTo(q,timeline->coverDot()); const int top=timeline->y()-8-size.height();
        return QRectF(std::clamp(dot.x()-size.width()/2,0,std::max(0,q->width()-size.width())),top,std::max(1,size.width()),std::max(1,size.height()));
    }
    void refreshBubble() {
        auto image=cover.isNull()?current:cover; if(image.isNull()) return;
        if(crop->videoRotation()) image=image.transformed(QTransform().rotate(crop->videoRotation())); if(crop->videoFlipped()) image=image.flipped(Qt::Horizontal);
        const auto r=crop->normalizedVideoCrop().intersected(QRectF(0,0,1,1)); if(r.isValid()) image=image.copy(QRect(qRound(r.x()*image.width()),qRound(r.y()*image.height()),std::max(1,qRound(r.width()*image.width())),std::max(1,qRound(r.height()*image.height()))));
        const int side=std::max(1,qRound(124*q->devicePixelRatioF())); bubbleImage=image.scaled(side,side,Qt::KeepAspectRatio,Qt::SmoothTransformation); if(coverOverlay) coverOverlay->update();
    }
    void updateBubble() {
        bool visible=dragCover && !bubbleImage.isNull();
        if(captureActive) { if(!visible) return; captureAnimation.stop(); captureActive=false; }
        if(!visible && bubbleVisible && bubbleClock.isValid() && bubbleClock.elapsed()<600) { bubbleHide.start(int(600-bubbleClock.elapsed())); visible=true; }
        if(visible!=bubbleVisible) { bubbleVisible=visible; if(visible) { bubbleClock.restart(); bubbleHide.stop(); } bubbleAnimation.stop(); bubbleAnimation.setStartValue(bubbleShown); bubbleAnimation.setEndValue(visible?1.:0.); bubbleAnimation.setDuration(500); bubbleAnimation.setEasingCurve(QEasingCurve::OutQuint); bubbleAnimation.start(); }
        if(coverOverlay) coverOverlay->update();
    }
    void startCapture() {
        if(bubbleImage.isNull() || !q->isVisible() || q->window()->isMinimized()) return;
        bubbleAnimation.stop(); bubbleShown=0; bubbleVisible=false; captureActive=true; captureAnimation.stop(); captureAnimation.setStartValue(0.); captureAnimation.setEndValue(1.); captureAnimation.setDuration(420); captureAnimation.setEasingCurve(QEasingCurve::OutQuint); captureAnimation.start(); coverOverlay->update();
    }
    void paintCover(QPainter& p) {
        if(bubbleImage.isNull()) return;
        const auto target=bubbleRect();
        const auto paint=[&](QRectF rect,qreal alpha,qreal border) { p.save(); p.setOpacity(alpha); p.drawImage(rect,bubbleImage); if(border>0) { p.setBrush(Qt::NoBrush); p.setPen(QPen(native_theme_color("mediaviewControlFg",Qt::white),2)); p.setOpacity(alpha*border); p.drawRect(rect.adjusted(1,1,-1,-1)); } p.restore(); };
        if(captureActive) { const auto from=crop->visualCrop(); const auto value=captureShown; const QRectF rect(from.topLeft()+(target.topLeft()-from.topLeft())*value,from.size()+(target.size()-from.size())*value); paint(rect,1,value*value); p.save(); p.setOpacity(std::clamp(1.-value*3,0.,1.)); p.fillRect(from,native_theme_color("mediaviewControlFg",Qt::white)); p.restore(); }
        else if(bubbleShown>0) { const auto dot=timeline->mapTo(q,timeline->coverDot()); const qreal h=std::max(target.height(),dot.y()-target.y()),shown=bubbleShown; const QPointF center(target.center().x(),target.y()+h+(target.height()/2-h)*shown); const QSizeF size(target.width()*shown,target.height()*shown); paint(QRectF(center-QPointF(size.width()/2,size.height()/2),size),shown,1); }
    }
    void playback() {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
        if(player) player->setPaused(userPaused || !q->isVisible() || q->window()->isMinimized() || failed);
#endif
        play->setVisible(userPaused); q->update();
    }
    void nextFrame() {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
        framePending=false; framesTimeout->stop();
        const int count=int(timeline->loading.images.size());
        if(++frameIndex>=count) {
            framesPlayer.reset(); timeline->frames=std::move(timeline->loading); timeline->loading={};
            frameCache.push_back(timeline->frames); if(frameCache.size()>8) frameCache.removeFirst(); timeline->update(); return;
        }
        framePending=true; const auto& set=timeline->loading; const auto target=std::min(duration-1,set.from+qRound64((frameIndex+.5)*set.span/count));
        framesTimeout->start(); framesPlayer->seek(target); framesPlayer->setPaused(false);
#endif
    }
    void reloadFrames() {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
        const auto strip=timeline->strip(); const int natural=std::max(1,qRound(54.*dimensions.width()/std::max(1,dimensions.height()))),count=std::clamp((strip.width()+natural-1)/natural,1,24),box=(strip.width()+count-1)/count;
        const auto from=timeline->visibleFrom(),span=timeline->visibleTill()-from; if(span<=0) return;
        const qreal dpr=std::max(1.,q->devicePixelRatioF());
        const auto matches=[&](const VideoTimelineFrames& set) { return set.images.size()==count && set.from==from && set.span==span && std::abs(box-set.boxWidth)<=set.boxWidth*.25 && set.dpr==dpr; };
        if(framesPlayer && matches(timeline->loading)) return;
        const auto generation=++framesGeneration; framesTimeout->stop(); framesPlayer.reset(); framePending=false; timeline->loading={};
        if(matches(timeline->frames)) return;
        for(auto it=frameCache.crbegin();it!=frameCache.crend();++it) if(matches(*it)) { timeline->frames=*it; timeline->update(); return; }
        timeline->loading={QVector<QImage>(count),from,span,box,dpr}; frameIndex=-1;
        NativeCachedVideoPlayer::Callbacks callbacks;
        callbacks.error=[this,generation](QString) { if(generation!=framesGeneration) return; ++framesGeneration; framePending=false; framesTimeout->stop(); framesPlayer.reset(); timeline->update(); };
        callbacks.frame=[this,generation](QImage image,qint64 start,qint64 frameSpan) {
            if(generation!=framesGeneration) return; auto& set=timeline->loading; const int count=int(set.images.size()); if(!framePending || frameIndex<0 || frameIndex>=count) return;
            const auto target=std::min(duration-1,set.from+qRound64((frameIndex+.5)*set.span/count)); if(start+std::max<qint64>(1,frameSpan)<target) return;
            const QSize pixels(std::max(1,qRound(set.boxWidth*set.dpr)),std::max(1,qRound(54*set.dpr))); auto frame=image.scaled(pixels,Qt::KeepAspectRatioByExpanding,Qt::SmoothTransformation); frame=frame.copy(QRect(QPoint((frame.width()-pixels.width())/2,(frame.height()-pixels.height())/2),pixels)); frame.setDevicePixelRatio(set.dpr);
            framePending=false; framesTimeout->stop(); set.images[frameIndex]=std::move(frame); timeline->update(); framesPlayer->setPaused(true); QTimer::singleShot(0,q,[this,generation] { if(generation==framesGeneration) nextFrame(); });
        };
        callbacks.ready=[this,generation] { if(generation==framesGeneration && framePending) framesTimeout->start(); };
        framesPlayer=std::make_unique<NativeCachedVideoPlayer>(content,filename,q,std::move(callbacks),false,true); nextFrame(); timeline->update();
#endif
    }
    void loadFrames() {
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
        framesTimeout=std::make_unique<QTimer>(); framesTimeout->setSingleShot(true); framesTimeout->setInterval(kNativeLocalVideoWatchdogMs); framesReload=std::make_unique<QTimer>(); framesReload->setSingleShot(true); framesReload->setInterval(150);
        QObject::connect(framesTimeout.get(),&QTimer::timeout,q,[this] { nextFrame(); }); QObject::connect(framesReload.get(),&QTimer::timeout,q,[this] { reloadFrames(); });
        timeline->rangeChanged=[this] { framesReload->start(); if(coverOverlay) coverOverlay->update(); }; reloadFrames();
#endif
    }
};

NativeVideoEditor::NativeVideoEditor(::telegram_like::client::files::PreparedFileContent content,QString filename,QSize dimensions,qint64 duration,bool hasAudio,QImage poster,QImage background,NativeVideoModifications initial,QWidget* parent)
    :QWidget(parent),impl_(std::make_unique<Impl>()) {
    auto& s=*impl_; s.q=this; s.content=std::move(content); s.filename=std::move(filename); s.dimensions=dimensions; s.duration=std::max<qint64>(1,duration); s.hasAudio=hasAudio; s.gif=initial.gif;
    setObjectName("nativeVideoEditor"); setFocusPolicy(Qt::StrongFocus); setAttribute(Qt::WA_NoSystemBackground); setStyleSheet("background:transparent;border:none;");
    s.background=std::move(background); if(!s.background.isNull()) { QPainter p(&s.background); p.fillRect(s.background.rect(),QColor(16,16,16,design::is_dark_theme()?128:192)); }
    if(poster.isNull()) { poster=QImage(dimensions.isEmpty()?QSize(1,1):dimensions,QImage::Format_RGB32); poster.fill(Qt::black); }
    if(!dimensions.isEmpty() && poster.size()!=dimensions) poster=poster.scaled(dimensions,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    s.current=poster; s.cover=poster; s.crop=new NativePhotoEditor(poster,{}, {},{},true,this); s.crop->setObjectName("videoEditorCrop"); s.crop->setVideoCropMode(poster,initial.crop,initial.rotation,initial.flipped); s.crop->installEventFilter(this);
    s.timeline=new VideoEditorTimeline(this); s.timeline->duration=s.duration; s.timeline->from=std::clamp<qint64>(initial.from,0,std::max<qint64>(0,s.duration-1)); s.timeline->till=initial.till>s.timeline->from?std::min(initial.till,s.duration):s.duration; s.timeline->cover=std::clamp(initial.cover,s.timeline->from,s.timeline->till); s.timeline->dimensions=dimensions;
    s.quality=new VideoEditorQuality(this); s.quality->value=initial.quality; s.quality->changed=[this](int) { impl_->refreshEstimate(); };
    s.play=new QToolButton(this); s.play->setObjectName("videoEditorPlay"); s.play->setAccessibleName("Play video"); s.play->setFixedSize(68,68); s.play->setIconSize(QSize(32,32)); s.play->setIcon(desktop_assets::native_icon("video_editor_play",32,Qt::white)); s.play->setStyleSheet("QToolButton {background:rgba(0,0,0,128);border:none;border-radius:34px;padding:0;}"); connect(s.play,&QToolButton::clicked,this,&NativeVideoEditor::togglePause);
    s.bar=new VideoEditorBar(this); s.cancel=new PhotoEdgeControl("Cancel",false,s.bar); s.cancel->setObjectName("videoEditorCancel"); s.rotate=new PhotoControl("photo_rotate",s.bar); s.rotate->setObjectName("videoEditorRotate"); s.rotate->setAccessibleName("Rotate counterclockwise"); s.flip=new PhotoControl("photo_flip",s.bar); s.flip->setObjectName("videoEditorFlip"); s.flip->setAccessibleName("Flip horizontally"); s.gifButton=new PhotoControl("video_editor_gif",s.bar); s.gifButton->setObjectName("videoEditorGif"); s.gifButton->setAccessibleName("Send as GIF without sound"); s.gifButton->setProperty("photoActive",s.gif); s.gifButton->setEnabled(s.content.size()<=10*1024*1024); s.done=new PhotoEdgeControl("Done",true,s.bar); s.done->setObjectName("videoEditorDone");
    if(!s.gifButton->isEnabled()) s.gifButton->setToolTip("Videos larger than 10 MB can't be converted to a GIF");
    connect(s.cancel,&QPushButton::clicked,this,&NativeVideoEditor::cancelRequested); connect(s.done,&QPushButton::clicked,this,[this] { impl_->requestDone(); });
    connect(s.rotate,&QToolButton::clicked,s.crop,&NativePhotoEditor::rotateCounterclockwise); connect(s.flip,&QToolButton::clicked,s.crop,&NativePhotoEditor::flipHorizontal); connect(s.gifButton,&QToolButton::clicked,this,[this] { setGif(!impl_->gif); });
    s.coverOverlay=new VideoCoverOverlay(this); s.coverOverlay->paint=[this](QPainter& painter) { impl_->paintCover(painter); };
    s.bubbleHide.setSingleShot(true); s.seekTimer.setSingleShot(true); s.coverTimeout.setSingleShot(true); s.coverReadyFor=initial.cover>0?-1:0;
    connect(&s.bubbleHide,&QTimer::timeout,this,[this] { impl_->updateBubble(); }); connect(&s.seekTimer,&QTimer::timeout,this,[this] { impl_->flushSeek(); });
    connect(&s.bubbleAnimation,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { impl_->bubbleShown=value.toDouble(); impl_->coverOverlay->update(); });
    connect(&s.captureAnimation,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) { impl_->captureShown=value.toDouble(); impl_->coverOverlay->update(); });
    connect(&s.captureAnimation,&QVariantAnimation::finished,this,[this] { auto& s=*impl_; s.captureActive=false; s.bubbleVisible=true; s.bubbleShown=1; s.bubbleClock.restart(); s.bubbleHide.start(600); s.coverOverlay->update(); });
    connect(s.crop,&NativePhotoEditor::geometryChanged,this,[this] { impl_->refreshQuality(); impl_->refreshBubble(); });
    s.timeline->draggingChanged=[this](bool dragging,bool head) { auto& s=*impl_; s.dragCover=dragging && head;
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
        if(dragging && s.player) s.player->setPaused(true);
#endif
        if(!dragging) { s.flushSeek(); if(head) s.startCapture(); else s.updateBubble(); s.playback(); } else s.updateBubble();
    };
    s.timeline->changed=[this](int type,qint64 value) { if(type==6) { impl_->flushSeek(); impl_->playback(); } else if(type==0) { impl_->refreshEstimate(); impl_->seek(value,false); } else impl_->seek(value,type==3); impl_->requestCover(); };
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    {
        NativeCachedVideoPlayer::Callbacks callbacks;
        callbacks.frame=[this](QImage image,qint64 start,qint64 span) { auto& s=*impl_; s.current=image; if(s.seekCover && std::abs(start-s.timeline->cover)<=std::max<qint64>(100,span)) s.seekCover=false; s.crop->setVideoPreviewFrame(std::move(image)); };
        callbacks.position=[this](qint64 value) { auto& s=*impl_; if(!s.timeline->dragging()) s.timeline->position=std::clamp(value,s.timeline->from,s.timeline->till); if(!s.userPaused && !s.seekCover && !s.timeline->dragging() && ((s.timeline->till<s.duration && value>=s.timeline->till) || value<s.timeline->from)) s.player->seek(s.timeline->from); s.timeline->update(); };
        callbacks.error=[this](QString) { impl_->failed=true; update(); };
        s.seekCover=initial.cover>0; s.player=std::make_unique<NativeCachedVideoPlayer>(s.content,s.filename,this,std::move(callbacks),true,true); s.player->seek(s.seekCover?s.timeline->cover:s.timeline->from);
    }
#endif
    s.refreshQuality(); s.layout(); s.timeline->rangeUpdated(); s.refreshBubble(); s.loadFrames(); s.requestCover();
    QTimer::singleShot(0,this,[this] { impl_->playback(); });
}
NativeVideoEditor::~NativeVideoEditor() = default;
NativeVideoModifications NativeVideoEditor::modifications() const { return impl_->collect(); }
QImage NativeVideoEditor::coverImage() const { return impl_->cover.isNull()?impl_->current:impl_->cover; }
bool NativeVideoEditor::paused() const { return impl_->userPaused; }
qint64 NativeVideoEditor::position() const { return impl_->timeline->position; }
QRectF NativeVideoEditor::cropRect() const { return impl_->crop->visualCrop(); }
void NativeVideoEditor::setTrim(qint64 from,qint64 till) { auto& s=*impl_; const auto minimum=std::min<qint64>(100,s.duration); s.timeline->from=std::clamp<qint64>(from,0,s.duration-minimum); s.timeline->till=std::clamp<qint64>(till,s.timeline->from+minimum,s.duration); s.timeline->cover=std::clamp(s.timeline->cover,s.timeline->from,s.timeline->till); s.refreshEstimate(); s.timeline->rangeUpdated(); s.seek(std::clamp(s.timeline->position,s.timeline->from,s.timeline->till),false); s.requestCover(); }
void NativeVideoEditor::setCover(qint64 position) { auto& s=*impl_; s.timeline->cover=std::clamp(position,s.timeline->from,s.timeline->till); s.timeline->rangeUpdated(); s.seek(s.timeline->cover,true); s.requestCover(); }
void NativeVideoEditor::setPreviewCoverStartGate(std::shared_ptr<std::atomic_bool> gate) { impl_->previewCoverStartGate=std::move(gate); }
void NativeVideoEditor::setQuality(int side) { impl_->quality->choose(side); }
void NativeVideoEditor::setGif(bool gif) { if(!impl_->gifButton->isEnabled()) return; impl_->gif=gif; impl_->gifButton->setProperty("photoActive",gif); impl_->gifButton->update(); impl_->refreshEstimate(); }
void NativeVideoEditor::togglePause() { impl_->userPaused=!impl_->userPaused; impl_->playback(); }
void NativeVideoEditor::resizeEvent(QResizeEvent*) { impl_->layout(); }
void NativeVideoEditor::showEvent(QShowEvent* e) { QWidget::showEvent(e); impl_->playback(); impl_->requestCover(); }
void NativeVideoEditor::hideEvent(QHideEvent* e) { QWidget::hideEvent(e); impl_->seekTimer.stop(); impl_->pendingSeek.reset(); impl_->captureAnimation.stop(); impl_->bubbleAnimation.stop(); impl_->bubbleHide.stop(); impl_->captureActive=false; impl_->bubbleVisible=false; impl_->bubbleShown=0; impl_->finishing=false; impl_->done->setEnabled(true); setProperty("videoCoverPending",false); ++impl_->coverGeneration; impl_->coverTimeout.stop();
#ifdef DESKTOP_HAVE_AUDIO_CAPTURE
    if(impl_->player) impl_->player->setPaused(true); impl_->coverPlayer.reset();
#endif
}
void NativeVideoEditor::paintEvent(QPaintEvent*) { QPainter p(this); if(impl_->background.isNull()) p.fillRect(rect(),QColor(16,16,16)); else p.drawImage(rect(),impl_->background); }
void NativeVideoEditor::keyPressEvent(QKeyEvent* event) { if(event->key()==Qt::Key_Escape) { emit cancelRequested(); event->accept(); } else if(event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter) { impl_->requestDone(); event->accept(); } else if(event->key()==Qt::Key_Space) { togglePause(); event->accept(); } else QWidget::keyPressEvent(event); }
bool NativeVideoEditor::eventFilter(QObject* object,QEvent* event) {
    if(object==impl_->crop) {
        if(event->type()==QEvent::MouseButtonPress) { const auto* e=static_cast<QMouseEvent*>(event); if(e->button()==Qt::LeftButton) { impl_->tap=e->pos(); impl_->moved=false; } }
        else if(event->type()==QEvent::MouseMove && impl_->tap) { const auto* e=static_cast<QMouseEvent*>(event); if((e->pos()-*impl_->tap).manhattanLength()>=QApplication::startDragDistance()) impl_->moved=true; }
        else if(event->type()==QEvent::MouseButtonRelease) { const bool tapped=impl_->tap.has_value() && !impl_->moved; impl_->tap.reset(); if(tapped) togglePause(); }
    }
    return QWidget::eventFilter(object,event);
}

namespace {
constexpr int kRichTags=QTextFormat::UserProperty+431;
constexpr int kRichBlockTag=kRichTags+1,kRichQuoteId=kRichTags+2;
int text_spoiler_frame_status(qreal dpr);
void paint_text_spoiler(QPainter& painter,QRect rect,int frame,qreal dpr,const QColor& color,QPoint origin);
QString rich_code() { return QString(1,QChar(96)); }
QString rich_pre() { return QString(3,QChar(96)); }
bool rich_is_pre(const QString& tag) { return tag.startsWith(rich_pre()); }
bool rich_is_quote(const QString& tag) { return tag==">" || tag==">^"; }
bool rich_link(const QString& tag) { return tag.contains('.') || tag.contains(':'); }
bool rich_separate(const QString& tag) { return tag==rich_code() || tag==rich_pre(); }
bool rich_known_tag(const QString& tag,bool notes) {
    if(tag=="**" || tag=="__" || tag=="^^" || tag=="~~" || tag=="||") return true;
    if(notes) return false;
    if(tag==rich_code() || rich_is_pre(tag) || rich_is_quote(tag)) return true;
    return rich_link(tag) && !tag.startsWith("custom-emoji://") && !tag.startsWith("mention://") && !tag.startsWith("iv-");
}
QString rich_join(QStringList parts) {
    parts.removeAll(QString()); parts.removeDuplicates(); std::sort(parts.begin(),parts.end());
    if(parts.empty()) return {};
    auto result=parts.front(); bool onlyQuotes=rich_is_quote(parts.front());
    for(int i=1;i<parts.size();++i) {
        if(!rich_separate(parts[i]) || (onlyQuotes && parts[i]==rich_code())) result+=QChar(92)+parts[i];
        onlyQuotes=onlyQuotes && rich_is_quote(parts[i]);
    }
    return result;
}
QString rich_filtered(const QString& tags,bool notes) {
    QStringList result;
    for(const auto& tag:tags.split(QChar(92))) if(rich_known_tag(tag,notes)) result.push_back(tag);
    return rich_join(result);
}
QString rich_added(const QString& tags,const QString& added) { auto parts=tags.split(QChar(92)); parts.push_back(added); return rich_join(parts); }
QString rich_removed(const QString& tags,const QString& removed) { auto parts=tags.split(QChar(92)); parts.removeAll(removed); return rich_join(parts); }
QString rich_action_tag(NativeFormattingAction action) {
    switch(action) {
    case NativeFormattingAction::Bold:return "**";
    case NativeFormattingAction::Italic:return "__";
    case NativeFormattingAction::Underline:return "^^";
    case NativeFormattingAction::Strikeout:return "~~";
    case NativeFormattingAction::Blockquote:return ">";
    case NativeFormattingAction::Monospace:return rich_code();
    case NativeFormattingAction::Spoiler:return "||";
    default:return {};
    }
}
QKeySequence rich_sequence(NativeFormattingAction action) {
    switch(action) {
    case NativeFormattingAction::Bold:return QKeySequence::Bold;
    case NativeFormattingAction::Italic:return QKeySequence::Italic;
    case NativeFormattingAction::Underline:return QKeySequence::Underline;
    case NativeFormattingAction::Strikeout:return QKeySequence("Ctrl+Shift+X");
    case NativeFormattingAction::Blockquote:return QKeySequence("Ctrl+Shift+.");
    case NativeFormattingAction::Monospace:return QKeySequence("Ctrl+Shift+M");
    case NativeFormattingAction::Spoiler:return QKeySequence("Ctrl+Shift+P");
    case NativeFormattingAction::Link:return QKeySequence("Ctrl+K");
    case NativeFormattingAction::Date:return QKeySequence("Ctrl+Shift+D");
    case NativeFormattingAction::Clear:return QKeySequence("Ctrl+Shift+N");
    default:return {};
    }
}
QString rich_monospace_family() {
    static const auto family=[] {
        for(const auto& candidate:QStringList{"Cascadia Mono","Consolas","Liberation Mono","Menlo","Courier"}) {
            if(QFontInfo(QFont(candidate)).family().trimmed().startsWith(candidate,Qt::CaseInsensitive)) return candidate;
        }
        return QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
    }();
    return family;
}
QTextCharFormat rich_char_format(QFont font,const QString& tags) {
    Q_UNUSED(font);
    const auto parts=tags.split(QChar(92)); bool mono=false;
    for(const auto& tag:parts) mono|=tag==rich_code() || rich_is_pre(tag);
    QTextCharFormat format;
    format.setFontWeight(!mono && parts.contains("**")?QFont::DemiBold:QFont::Normal);
    format.setFontItalic(!mono && parts.contains("__"));format.setFontUnderline(!mono && parts.contains("^^"));format.setFontStrikeOut(!mono && parts.contains("~~"));
    if(mono) { format.setFontFamilies({rich_monospace_family()});format.setFontStyleHint(QFont::TypeWriter); }
    format.setProperty(kRichTags,tags);return format;
}
QTextBlockFormat rich_block_format(const NativeTaggedTextEdit* field,const QString& tag,int id) {
    const auto font=field->font();const bool message=field->isReadOnly()&&field->property("nativeRichMessageDisplay").toBool();
    QTextBlockFormat result;
    if(rich_is_quote(tag) || rich_is_pre(tag)) {
        if(tag!=">^") result.setLineHeight(QFontMetrics(font).height(),QTextBlockFormat::FixedHeight);
        result.setProperty(kRichBlockTag,tag);result.setProperty(kRichQuoteId,id);
        result.setLeftMargin(10);result.setRightMargin(rich_is_quote(tag)?20:4);
        // SetBlockMargins: top/bottom padding + twice verticalSkip;pre header20.
        result.setTopMargin(rich_is_pre(tag)?(message?26:32):(message?6:12));result.setBottomMargin(message?6:12);
    }
    return result;
}

constexpr int kRichQuotePayload=kRichTags+3;
constexpr int kRichCollapsedObject=QTextFormat::UserObject+744;
constexpr int kRichEmojiToken=kRichTags+4;
bool rich_contains_emoji(QStringView text) {for(int i=0;i<text.size();++i) if(desktop_assets::native_emoji_length(text.mid(i))) return true;return false;}

QString rich_emoji_token(const QTextCharFormat& format) {
    if(!format.isImageFormat() || !format.toImageFormat().name().startsWith("native-input-emoji:")) return {};
    const auto token=format.property(kRichEmojiToken).toString();return !token.isEmpty() && desktop_assets::native_emoji_length(QStringView(token))==token.size()?token:QString();
}
QString rich_emoji_at(QTextDocument* document,int position) {
    if(position<0 || position>=document->characterCount()-1 || document->characterAt(position)!=QChar::ObjectReplacementCharacter) return {};
    QTextCursor cursor(document);cursor.setPosition(position);cursor.setPosition(position+1,QTextCursor::KeepAnchor);return rich_emoji_token(cursor.charFormat());
}
// Retain owned image identity and Unicode while changing formatting tags.
void rich_format_range(QTextDocument* document,int from,int till,const QFont& font,const QString& tags) {
    struct Piece {int from,till;QTextCharFormat format;};QVector<Piece> pieces;
    for(auto block=document->findBlock(from);block.isValid() && block.position()<till;block=block.next()) for(auto it=block.begin();!it.atEnd();++it) {
        const auto fragment=it.fragment();if(!fragment.isValid()) continue;const int first=std::max(from,fragment.position()),last=std::min(till,fragment.position()+fragment.length());if(first>=last) continue;
        auto format=rich_char_format(font,tags);const auto token=rich_emoji_token(fragment.charFormat());
        if(!token.isEmpty()) {const auto image=fragment.charFormat().toImageFormat();format.setObjectType(QTextFormat::ImageObject);format.setProperty(QTextFormat::ImageName,image.name());format.setProperty(QTextFormat::ImageWidth,image.width());format.setProperty(QTextFormat::ImageHeight,image.height());format.setProperty(kRichEmojiToken,token);format.setVerticalAlignment(QTextCharFormat::AlignTop);}
        pieces.push_back({first,last,format});
    }
    const auto plain=rich_char_format(font,tags);int filled=from;
    const auto apply=[&](int start,int end,const QTextCharFormat& format) {if(start>=end) return;QTextCursor at(document);at.setPosition(start);at.setPosition(end,QTextCursor::KeepAnchor);at.setCharFormat(format);};
    for(const auto& piece:pieces) {apply(filled,piece.from,plain);apply(piece.from,piece.till,piece.format);filled=piece.till;}
    apply(filled,till,plain);
}
QByteArray rich_encode_quote(const NativeRichTextState& state) {
    QByteArray data;QDataStream stream(&data,QIODevice::WriteOnly);stream.setVersion(QDataStream::Qt_5_1);
    stream<<quint32(1)<<state.text<<state.rawText<<qint32(state.spans.size());
    for(const auto& span:state.spans) stream<<qint32(span.offset)<<qint32(span.length)<<span.tags;
    return data;
}
NativeRichTextState rich_decode_quote(const QTextCharFormat& format) {
    NativeRichTextState state;const auto data=format.property(kRichQuotePayload).toByteArray();QDataStream stream(data);stream.setVersion(QDataStream::Qt_5_1);quint32 version=0;qint32 count=0;
    stream>>version>>state.text>>state.rawText>>count;if(stream.status()!=QDataStream::Ok || version!=1 || count<0 || count>data.size()/8) return {};
    for(int i=0;i<count;++i) {qint32 offset=0,length=0;QString tags;stream>>offset>>length>>tags;if(stream.status()!=QDataStream::Ok || offset<0 || length<=0 || qint64(offset)+length>state.text.size()) return {};state.spans.push_back({offset,length,tags});}
    return state;
}
bool rich_quote_object(QTextDocument* document,int position) {
    if(position<0 || position>=document->characterCount()-1 || document->characterAt(position)!=QChar::ObjectReplacementCharacter) return false;
    QTextCursor cursor(document);cursor.setPosition(position);cursor.setPosition(position+1,QTextCursor::KeepAnchor);return cursor.charFormat().objectType()==kRichCollapsedObject;
}
NativeRichTextState rich_expand_state(QTextDocument* document,const NativeRichTextState& physical,bool expandQuotes=true);
QVector<NativeRichSpan> rich_runs(QTextDocument* document,int from,int till);
QTextCharFormat rich_object_format(const NativeRichTextState& body,int id) {
    QTextCharFormat format;format.setObjectType(kRichCollapsedObject);format.setProperty(kRichTags,">^");format.setProperty(kRichQuoteId,id);format.setProperty(kRichQuotePayload,rich_encode_quote(body));format.setVerticalAlignment(QTextCharFormat::AlignNormal);return format;
}
QString rich_without_blocks(const QString& tags) {
    auto parts=tags.split(QChar(92));parts.erase(std::remove_if(parts.begin(),parts.end(),[](const QString& part) {return rich_is_quote(part)||rich_is_pre(part);}),parts.end());return rich_join(parts);
}
void rich_append_span(QVector<NativeRichSpan>& spans,int from,int length,const QString& tags) {
    if(length<=0 || tags.isEmpty()) return;if(!spans.empty() && spans.back().offset+spans.back().length==from && spans.back().tags==tags) spans.back().length+=length;else spans.push_back({from,length,tags});
}
// QText cursors remain physical. Expansion happens only at the state boundary.
int rich_object_length(QTextDocument* document,int position) {
    if(rich_quote_object(document,position)) {QTextCursor cursor(document);cursor.setPosition(position);cursor.setPosition(position+1,QTextCursor::KeepAnchor);return std::max(1,int(rich_decode_quote(cursor.charFormat()).text.size()));}
    return std::max(1,int(rich_emoji_at(document,position).size()));
}
int rich_logical_position(QTextDocument* document,int physical,bool expandQuotes=true) {
    physical=std::clamp(physical,0,document->characterCount()-1);int logical=physical;
    for(int i=0;i<physical;++i) if(document->characterAt(i)==QChar::ObjectReplacementCharacter && (expandQuotes || !rich_quote_object(document,i))) logical+=rich_object_length(document,i)-1;
    return logical;
}
int rich_physical_position(QTextDocument* document,int logical,bool after=false) {
    int expanded=0;logical=std::max(0,logical);const int end=document->characterCount()-1;
    for(int physical=0;physical<end;++physical) {if(logical<=expanded) return physical;const int length=document->characterAt(physical)==QChar::ObjectReplacementCharacter?rich_object_length(document,physical):1;if(logical<expanded+length) return after?physical+1:physical;expanded+=length;}
    return end;
}
class NativeInputEmojiRenderer final : public QObject,public QTextObjectInterface {
public:
    explicit NativeInputEmojiRenderer(NativeTaggedTextEdit* field):QObject(field),field_(field) {}
    void* qt_metacast(const char* iid) override {if(QLatin1String(iid)==qobject_interface_iid<QTextObjectInterface*>()) return static_cast<QTextObjectInterface*>(this);return QObject::qt_metacast(iid);}
    QSizeF intrinsicSize(QTextDocument*,int,const QTextFormat&) override {return {20.,qreal(std::max(18,QFontMetrics(field_->font()).height()))};}
    void drawObject(QPainter* painter,const QRectF& rect,QTextDocument*,int,const QTextFormat& format) override {
        const auto token=rich_emoji_token(format.toCharFormat());if(token.isEmpty()) return;const auto dpr=painter->device()->devicePixelRatioF();const auto key=token+":"+QString::number(dpr,'g',17);auto* sprite=glyphs_.object(key);
        if(!sprite) {auto glyph=desktop_assets::native_emoji_pixmap(token,18,dpr);if(glyph.isNull()) return;sprite=new QPixmap(std::move(glyph));glyphs_.insert(key,sprite);}
        // InputField uses Qt AlignTop. SinglePixmap centers on an integer
        // logical offset within its font-height image, unlike Ui::Text rows.
        painter->drawPixmap(QRectF(rect.x()+1,rect.y()+int((rect.height()-18)/2),18,18),*sprite,QRectF(sprite->rect()));
    }
private:NativeTaggedTextEdit* field_;QCache<QString,QPixmap> glyphs_{256};
};
class NativeQuoteImageRenderer final : public QObject,public QTextObjectInterface {
public:
    explicit NativeQuoteImageRenderer(QTextDocument* document):QObject(document) {}
    void* qt_metacast(const char* iid) override {if(QLatin1String(iid)==qobject_interface_iid<QTextObjectInterface*>()) return static_cast<QTextObjectInterface*>(this);return QObject::qt_metacast(iid);}
    QSizeF intrinsicSize(QTextDocument*,int,const QTextFormat& format) override {const auto image=format.toImageFormat();return {image.width(),image.height()};}
    void drawObject(QPainter* painter,const QRectF& rect,QTextDocument* document,int position,const QTextFormat& format) override {
        const auto imageFormat=format.toImageFormat();const auto image=qvariant_cast<QImage>(document->resource(QTextDocument::ImageResource,QUrl(imageFormat.name())));
        const auto block=document->findBlock(position);const auto line=block.layout()->lineForTextPosition(position-block.position());if(image.isNull() || !line.isValid()) return;
        // Ui::Text places emoji on its integer fixed-height line grid.
        // Qt's generic AlignTop image rectangle includes fractional leading,
        // visible as a one-physical-pixel drift at DPR2 with this native font.
        const int height=QFontMetrics(document->defaultFont()).height();const auto top=document->documentLayout()->blockBoundingRect(block).top()+line.lineNumber()*height+(height-int(imageFormat.height()))/2;
        painter->drawImage(QRectF(rect.x(),top,imageFormat.width(),imageFormat.height()),image,image.rect());
    }
};
void rich_render_native_emoji(QTextDocument& document,qreal dpr) {
    struct Replacement {int position,length;QString token;QTextCharFormat format;};QVector<Replacement> replacements;
    const auto text=document.toRawText();
    for(int position=0;position<text.size();) {
        const int length=desktop_assets::native_emoji_length(QStringView(text).mid(position));
        if(!length) {++position;continue;}
        QTextCursor cursor(&document);cursor.setPosition(position);cursor.setPosition(position+1,QTextCursor::KeepAnchor);const auto format=cursor.charFormat();
        const auto tags=format.property(kRichTags).toString().split(QChar(92));
        if(std::none_of(tags.begin(),tags.end(),[](const QString& tag) {return tag.startsWith("custom-emoji://");})) replacements.push_back({position,length,text.mid(position,length),format});
        position+=length;
    }
    const int height=std::max(18,QFontMetrics(document.defaultFont()).height());QSet<QString> resources;
    for(auto it=replacements.crbegin();it!=replacements.crend();++it) {
        const bool hidden=it->format.property(kRichTags).toString().split(QChar(92)).contains("||");const auto name=QString::fromLatin1(it->token.toUtf8().toHex())+(hidden?"-hidden":"-shown");const QUrl url("native-quote-emoji:"+name);
        if(!resources.contains(name)) {
            const auto sprite=desktop_assets::native_emoji_pixmap(it->token,18,dpr);if(sprite.isNull()) continue;
            QImage image(QSize(qCeil(20*dpr),qCeil(height*dpr)),QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(dpr);image.fill(Qt::transparent);
            if(!hidden) {QPainter painter(&image);painter.drawPixmap(QRectF(1,(height-18)/2,18,18),sprite,QRectF(sprite.rect()));}
            document.addResource(QTextDocument::ImageResource,url,image);resources.insert(name);
        }
        QTextImageFormat format;format.setFont(it->format.font());format.setProperty(kRichTags,it->format.property(kRichTags));format.setName(url.toString());format.setWidth(20);format.setHeight(height);format.setVerticalAlignment(QTextCharFormat::AlignTop);
        QTextCursor cursor(&document);cursor.setPosition(it->position);cursor.setPosition(it->position+it->length,QTextCursor::KeepAnchor);cursor.insertImage(format);
    }
}
class NativeQuoteObjectRenderer final : public QObject,public QTextObjectInterface {
public:
    NativeQuoteObjectRenderer(NativeTaggedTextEdit* field,std::function<int()> frame):QObject(field),field_(field),frame_(std::move(frame)) {}
    void* qt_metacast(const char* iid) override {if(QLatin1String(iid)==qobject_interface_iid<QTextObjectInterface*>()) return static_cast<QTextObjectInterface*>(this);return QObject::qt_metacast(iid);}
    QSizeF intrinsicSize(QTextDocument* document,int position,const QTextFormat&) override {
        const auto root=document->rootFrame()->frameFormat();const auto block=document->findBlock(position).blockFormat();
        return {std::max<qreal>(1,document->pageSize().width()-root.leftMargin()-root.rightMargin()-block.leftMargin()-block.rightMargin()),3.*QFontMetrics(field_->font()).height()};
    }
    void drawObject(QPainter* painter,const QRectF& rect,QTextDocument*,int,const QTextFormat& format) override {
        const auto body=rich_decode_quote(format.toCharFormat());if(body.text.isEmpty()) return;const auto width=std::max(1,int(std::floor(rect.width())));const auto font=field_->font();const auto foreground=field_->palette().color(QPalette::Text);
        const bool message=field_->isReadOnly()&&field_->property("nativeRichMessageDisplay").toBool();const auto link=message?field_->palette().color(QPalette::Link):native_theme_color("windowActiveTextFg",foreground);const auto mono=message?field_->property("nativeRichMessageMonoColor").value<QColor>():native_theme_color("msgInMonoFg",foreground);
        const auto dpr=field_->devicePixelRatioF();QByteArray key;QDataStream cacheKey(&key,QIODevice::WriteOnly);cacheKey.setVersion(QDataStream::Qt_5_1);cacheKey<<format.property(kRichQuotePayload).toByteArray()<<font.key()<<qint32(width)<<qint32(design::active_theme_variant())<<quint32(design::accent_revision())<<foreground<<dpr<<link<<mono;
        auto* cached=cache_.object(key);if(!cached) {cached=new Layout;cache_.insert(key,cached);}auto& document_=cached->document;auto& elided_=cached->elided;
        if(!document_) {document_=std::make_unique<QTextDocument>();document_->setDefaultFont(font);document_->setDocumentMargin(0);auto raw=body.rawText.isEmpty()?body.text:body.rawText;raw.replace(QLatin1Char('\n'),QChar::LineSeparator);document_->setPlainText(raw);document_->setTextWidth(width);
            QTextCursor all(document_.get());all.select(QTextCursor::Document);QTextCharFormat base;base.setForeground(foreground);all.mergeCharFormat(base);QTextBlockFormat block;block.setLineHeight(QFontMetrics(font).height(),QTextBlockFormat::FixedHeight);all.setBlockFormat(block);
            for(const auto& span:body.spans) {if(span.offset<0 || span.length<=0 || qint64(span.offset)+span.length>body.text.size()) continue;auto chars=rich_char_format(font,rich_without_blocks(span.tags));auto color=foreground;for(const auto& tag:span.tags.split(QChar(92))) {if(rich_link(tag)) color=link;else if(tag==rich_code()) color=mono;}chars.setForeground(span.tags.split(QChar(92)).contains("||")?QColor(Qt::transparent):color);QTextCursor cursor(document_.get());cursor.setPosition(span.offset);cursor.setPosition(span.offset+span.length,QTextCursor::KeepAnchor);cursor.setCharFormat(chars);}
            document_->documentLayout()->registerHandler(QTextFormat::ImageObject,new NativeQuoteImageRenderer(document_.get()));rich_render_native_emoji(*document_,dpr);
            (void)document_->documentLayout()->documentSize();auto* layout=document_->firstBlock().layout();elided_=layout->lineCount()>3;
            if(elided_) {const auto line=layout->lineAt(2);const int end=line.textStart()+line.textLength();QTextCursor cut(document_.get());cut.setPosition(end);cut.movePosition(QTextCursor::End,QTextCursor::KeepAnchor);cut.removeSelectedText();QTextCharFormat ellipsis;ellipsis.setFont(font);ellipsis.setForeground(foreground);cut.insertText(QString(QChar(0x2026)),ellipsis);
                while(true) {(void)document_->documentLayout()->documentSize();if(document_->firstBlock().layout()->lineCount()<=3) break;const auto text=document_->toPlainText();QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme,text);finder.setPosition(text.size()-1);const int previous=finder.toPreviousBoundary();if(previous<0) break;QTextCursor trim(document_.get());trim.setPosition(previous);trim.setPosition(text.size()-1,QTextCursor::KeepAnchor);trim.removeSelectedText();}
            }
        }
        int emojiCount=0;for(auto it=document_->firstBlock().begin();!it.atEnd();++it) if(it.fragment().charFormat().isImageFormat()) emojiCount+=it.fragment().length();
        (void)document_->documentLayout()->documentSize();field_->setProperty("nativeRichCollapsedEmojiCount",emojiCount);field_->setProperty("nativeRichCollapsedPaintLines",std::min(3,document_->firstBlock().layout()->lineCount()));field_->setProperty("nativeRichCollapsedElided",elided_);painter->save();painter->setClipRect(rect,Qt::IntersectClip);painter->translate(rect.topLeft());QAbstractTextDocumentLayout::PaintContext context;context.palette=field_->palette();document_->documentLayout()->draw(painter,context);
        bool hasSpoiler=false;for(auto it=document_->firstBlock().begin();!it.atEnd();++it) hasSpoiler|=it.fragment().charFormat().property(kRichTags).toString().split(QChar(92)).contains("||");if(!hasSpoiler) {painter->restore();return;}
        const auto status=text_spoiler_frame_status(field_->devicePixelRatioF());if(status==0) QTimer::singleShot(33,field_,[field=field_] {if(field && field->isVisible()) field->viewport()->update();});field_->setProperty("nativeRichCollapsedMaskReady",status==1);const auto ink=native_theme_color(message&&field_->property("nativeRichMessageOutgoing").toBool()?"msgOutDateFg":"msgInDateFg",foreground);auto* layout=document_->firstBlock().layout();
        for(auto it=document_->firstBlock().begin();!it.atEnd();++it) {const auto fragment=it.fragment();if(!fragment.isValid() || !fragment.charFormat().property(kRichTags).toString().split(QChar(92)).contains("||")) continue;for(int i=0;i<layout->lineCount();++i) {const auto line=layout->lineAt(i);const int from=std::max(fragment.position(),line.textStart()),till=std::min(fragment.position()+fragment.length(),line.textStart()+line.textLength());if(from>=till) continue;const auto x=line.cursorToX(from),right=line.cursorToX(till);const auto area=QRectF(std::min(x,right),line.y(),std::abs(right-x),line.height()).toRect();if(status==1) {painter->setOpacity(.5);paint_text_spoiler(*painter,area,frame_(),field_->devicePixelRatioF(),ink,{});}}}
        painter->restore();
    }
private:
    struct Layout {std::unique_ptr<QTextDocument> document;bool elided=false;};
    QPointer<NativeTaggedTextEdit> field_;std::function<int()> frame_;QCache<QByteArray,Layout> cache_{32};
};

}

struct NativeTaggedTextEdit::Impl {
    NativeTaggedTextEdit* q;
    bool enabled=false,notes=false,plainPaste=false,preedit=false,updating=false,updatingRoot=false,updatingPalette=false;
    bool privateMimeFormatting=true;
    bool privateMimeReception=false;
    bool noNewlines=false,quoteObjects=false,deferObjects=false,normalizingObjects=false,performingUndoRedo=false;
    bool limitingLength=false,formattingChange=false;int maximumLength=-1,imeInsertPosition=-1,imeInsertLength=0;
    int maximum_unicode_length = -1;
    std::unique_ptr<NativeQuoteObjectRenderer> quoteRenderer;
    std::unique_ptr<NativeInputEmojiRenderer> emojiRenderer;
    int pressedQuote=-1;quint64 pressedQuoteRevision=0;
    bool rendersRich() const { return enabled || privateMimeReception; }
    QStringList formattingTags;
    quint64 revision=0;
    int nextQuoteId=0;
    QColor quoteColor;
    QColor linkColor,monoColor;
    QVector<QShortcut*> shortcuts;
    QPointer<QMenu> menu;
    struct Hit { QRect rect;int position=0; };
    QVector<Hit> languageHits;
    int pressedLanguage=-1;
    quint64 pressedLanguageRevision=0;
    NativeVariantAnimation spoilerFade;
    QTimer spoilerTimer;
    qreal spoilerOpacity=1.;
    int spoilerFrame=0;
    bool spoilerRevealed=false,hasSpoilers=false;
    bool valid() const { return q->isEnabled() && !q->isReadOnly() && (!q->formattingContextValid || q->formattingContextValid()); }
    bool messageDisplay() const {return q->isReadOnly()&&q->property("nativeRichMessageDisplay").toBool();}
    bool displayValid() const {return valid()||(messageDisplay()&&q->isEnabled()&&(!q->formattingContextValid||q->formattingContextValid()));}
    bool supports(NativeFormattingAction action) const {
        if(!enabled) return false;
        const auto tag=rich_action_tag(action);
        if(!tag.isEmpty() && !formattingTags.isEmpty() && !formattingTags.contains(tag)) return false;
        return !(notes && (action==NativeFormattingAction::Blockquote || action==NativeFormattingAction::Monospace || action==NativeFormattingAction::Link || action==NativeFormattingAction::Date || action==NativeFormattingAction::CodeLanguage));
    }
    bool allowed(NativeFormattingAction action) const {
        if(!supports(action) || !valid()) return false;
        if(notes && (action==NativeFormattingAction::Blockquote || action==NativeFormattingAction::Monospace || action==NativeFormattingAction::Link || action==NativeFormattingAction::Date || action==NativeFormattingAction::CodeLanguage)) return false;
        if((action==NativeFormattingAction::Link || action==NativeFormattingAction::Date || action==NativeFormattingAction::CodeLanguage) && !q->formattingEditRequested) return false;
        return true;
    }
    bool atQuoteBoundary() const {
        if(!quoteObjects) return false;const auto cursor=q->textCursor();if(cursor.block().blockFormat().property(kRichBlockTag).toString()==">^") return true;
        for(int i=cursor.selectionStart();i<cursor.selectionEnd();++i) if(rich_quote_object(q->document(),i)) return true;return false;
    }
    NativeRichTextState quoteBody(const QTextBlock& block) const {
        auto body=q->richStateForDocumentRange(block.position(),block.position()+block.length()-1);body.blocks.clear();
        QVector<NativeRichSpan> spans;for(const auto& span:body.spans) rich_append_span(spans,span.offset,span.length,rich_without_blocks(span.tags));body.spans=std::move(spans);return body;
    }
    void collapseBlock(QTextBlock block,bool trailingParagraph=false) {
        const auto body=quoteBody(block);if(body.text.isEmpty()) return;const int position=block.position();int id=block.blockFormat().property(kRichQuoteId).toInt();if(id<=0) id=++nextQuoteId;
        QTextCursor cursor(q->document());cursor.setPosition(position);cursor.setPosition(position+block.length()-1,QTextCursor::KeepAnchor);cursor.setBlockFormat(rich_block_format(q,">^",id));cursor.insertText(QString(QChar::ObjectReplacementCharacter),rich_object_format(body,id));
        if(trailingParagraph && !cursor.block().next().isValid()) cursor.insertBlock(rich_block_format(q,{},0),rich_char_format(q->font(),{}));q->setTextCursor(cursor);
    }
    void expandBlock(QTextBlock block,bool keepCollapsed=false) {
        QTextCursor object(q->document());object.setPosition(block.position());object.setPosition(block.position()+1,QTextCursor::KeepAnchor);auto body=rich_decode_quote(object.charFormat());if(body.text.isEmpty()) return;
        const auto id=block.blockFormat().property(kRichQuoteId).toInt();const auto tag=keepCollapsed?QString(">^"):QString(">");auto raw=body.rawText.isEmpty()?body.text:body.rawText;raw.replace(QLatin1Char('\n'),QChar::LineSeparator);body.rawText=raw;
        QVector<NativeRichSpan> spans;int filled=0;for(const auto& span:body.spans) {if(filled<span.offset) rich_append_span(spans,filled,span.offset-filled,tag);rich_append_span(spans,span.offset,span.length,rich_added(span.tags,tag));filled=span.offset+span.length;}if(filled<body.text.size()) rich_append_span(spans,filled,body.text.size()-filled,tag);body.spans=std::move(spans);body.blocks={{0,int(body.text.size()),id,tag}};
        NativeTaggedTextEdit prepared;prepared.setFont(q->font());prepared.setRichState(body);object.setBlockFormat(rich_block_format(q,tag,id));object.insertFragment(QTextDocumentFragment(prepared.document()));q->setTextCursor(object);
    }
    void stripOutsideQuoteTags(QTextBlock block) {
        const auto runs=rich_runs(q->document(),block.position(),block.position()+block.length()-1);
        for(const auto& run:runs) {int first=run.offset;const int end=run.offset+run.length;for(int i=first;i<=end;++i) if(i==end || rich_quote_object(q->document(),i)) {if(first<i) {QTextCursor cursor(q->document());cursor.setPosition(first);cursor.setPosition(i,QTextCursor::KeepAnchor);rich_format_range(q->document(),first,i,q->font(),rich_without_blocks(run.tags));}first=i+1;}}
    }
    void limitUnicodeLength(int position, int added) {
        if (limitingLength || normalizingObjects || formattingChange || performingUndoRedo || updatingRoot) {
            return;
        }
        const auto unicode_count = [this](int from, int till) {
            return int(q->richStateForDocumentRange(from, till).text.toUcs4().size());
        };
        const int full = q->document()->characterCount() - 1;
        const int excess = unicode_count(0, full) - maximum_unicode_length;
        if (excess <= 0) {
            return;
        }
        if (imeInsertPosition >= 0) {
            position = imeInsertPosition;
            added = imeInsertLength;
        }
        const QScopedValueRollback guard(limitingLength, true);
        QTextCursor trim(q->document());
        trim.joinPreviousEditBlock();
        const auto remove_tail = [&](int from, int till, int count) {
            const auto raw = q->document()->toPlainText();
            int start = till;
            int removed = 0;
            while (start > from && removed < count) {
                int previous = start - 1;
                if (previous > from && raw[previous].isLowSurrogate()
                    && raw[previous - 1].isHighSurrogate()) {
                    --previous;
                }
                removed += unicode_count(previous, start);
                start = previous;
            }
            trim.setPosition(start);
            trim.setPosition(till, QTextCursor::KeepAnchor);
            trim.removeSelectedText();
        };
        position = std::clamp(position, 0, full);
        const int end = std::clamp(position + added, position, full);
        const int inserted = unicode_count(position, end);
        if (excess <= inserted) {
            remove_tail(position, end, excess);
        } else {
            remove_tail(position, end, inserted);
            const int size = q->document()->characterCount() - 1;
            remove_tail(0, size, unicode_count(0, size) - maximum_unicode_length);
        }
        trim.endEditBlock();
    }
    void limitLength(int position,int added) {
        if (maximum_unicode_length >= 0) {
            limitUnicodeLength(position, added);
            return;
        }
        if(maximumLength<0 || limitingLength || normalizingObjects || formattingChange || performingUndoRedo || updatingRoot) return;
        if(imeInsertPosition>=0) {position=imeInsertPosition;added=imeInsertLength;}
        const int full=q->document()->characterCount()-1,excess=full-maximumLength;if(excess<=0) return;
        const QScopedValueRollback guard(limitingLength,true);QTextCursor trim(q->document());trim.joinPreviousEditBlock();
        const auto remove=[&](int start,int end) {
            const auto text=q->document()->toPlainText();start=std::clamp(start,0,int(text.size()));end=std::clamp(end,start,int(text.size()));
            if(start>0 && start<text.size() && text[start].isLowSurrogate() && text[start-1].isHighSurrogate()) --start;
            if(end<text.size() && end>0 && text[end].isLowSurrogate() && text[end-1].isHighSurrogate()) ++end;
            trim.setPosition(start);trim.setPosition(end,QTextCursor::KeepAnchor);trim.removeSelectedText();
        };
        const int end=std::clamp(position+added,0,full),inserted=std::max(0,end-position);
        if(excess<=inserted) remove(end-excess,end);
        else {if(inserted) remove(position,end);const int size=q->document()->characterCount()-1;remove(std::max(0,size-(excess-inserted)),size);}
        trim.endEditBlock();
    }
    QVector<int> unwantedNewlines() const {
        QVector<int> result;if(!noNewlines) return result;
        const auto document=q->document();const auto raw=document->toRawText();
        const auto collapsed=[&](const QTextBlock& block) {return quoteObjects && block.isValid() && block.blockFormat().property(kRichBlockTag).toString()==">^";};
        for(int i=0;i<raw.size();++i) {
            const auto ch=raw[i];if(ch!='\r' && ch!='\n' && ch!=QChar(0xfdd0) && ch!=QChar(0xfdd1) && ch!=QChar::ParagraphSeparator && ch!=QChar::LineSeparator) continue;
            const auto block=document->findBlock(i);
            // Collapsed bodies and the paragraphs isolating their owned
            // objects are structural, not ordinary NoNewlines input.
            if(collapsed(block) || (i==block.position()+block.length()-1 && collapsed(block.next()))) continue;
            result.push_back(i);
        }
        return result;
    }
    void normalizeEmojiDocument() {
        if(updating || deferObjects || normalizingObjects || limitingLength || performingUndoRedo) return;
        struct Replacement {int position,length;QString token;QTextCharFormat format;};QVector<Replacement> replacements;
        const auto document=q->document();
        for(auto block=document->begin();block.isValid();block=block.next()) for(auto it=block.begin();!it.atEnd();++it) {
            const auto fragment=it.fragment();if(!fragment.isValid() || fragment.charFormat().objectType()!=QTextFormat::NoObject) continue;
            const auto format=fragment.charFormat();const auto tags=format.property(kRichTags).toString().split(QChar(92));
            if(std::any_of(tags.begin(),tags.end(),[](const QString& tag) {return tag.startsWith("custom-emoji://");})) continue;
            const auto text=fragment.text();for(int position=0;position<text.size();) {const int length=desktop_assets::native_emoji_length(QStringView(text).mid(position));if(!length) {++position;continue;}replacements.push_back({fragment.position()+position,length,text.mid(position,length),format});position+=length;}
        }
        if(replacements.empty()) return;
        const QScopedValueRollback guard(normalizingObjects,true);QTextCursor edit(document);edit.joinPreviousEditBlock();
        for(auto it=replacements.crbegin();it!=replacements.crend();++it) {
            QTextImageFormat format;format.merge(it->format);format.setObjectType(QTextFormat::ImageObject);format.setName("native-input-emoji:"+QString::fromLatin1(it->token.toUtf8().toHex()));format.setProperty(kRichEmojiToken,it->token);format.setWidth(20);format.setHeight(std::max(18,QFontMetrics(q->font()).height()));format.setVerticalAlignment(QTextCharFormat::AlignTop);format.clearProperty(kRichQuotePayload);
            QTextCursor cursor(document);cursor.setPosition(it->position);cursor.setPosition(it->position+it->length,QTextCursor::KeepAnchor);cursor.insertText(QString(QChar::ObjectReplacementCharacter),format);
        }
        edit.endEditBlock();
    }
    void normalizeRichDocument() {
        const auto reconcileEmoji=qScopeGuard([this] {normalizeEmojiDocument();});
        if((!quoteObjects && !noNewlines) || updating || deferObjects || normalizingObjects || limitingLength || performingUndoRedo) return;
        bool needsCorrection=false;
        for(auto block=q->document()->begin();quoteObjects && block.isValid() && !needsCorrection;block=block.next()) {
            const int first=block.position(),end=first+block.length()-1;int object=-1;
            for(int i=first;i<end;++i) if(rich_quote_object(q->document(),i)) {object=i;break;}
            const bool collapsed=block.blockFormat().property(kRichBlockTag).toString()==">^";
            needsCorrection=collapsed?(object!=first || object+1!=end):object>=0;
        }
        // Empty edit blocks still advance Qt's revision. Opening a Link/Date
        // editor must leave its captured revision valid when nothing changed.
        if(!needsCorrection && unwantedNewlines().empty()) {rootFrame();return;}
        const QScopedValueRollback correcting(normalizingObjects,true);QTextCursor edit(q->document());edit.joinPreviousEditBlock();
        for(auto block=q->document()->begin();quoteObjects && block.isValid();block=block.next()) {
            const int first=block.position(),end=first+block.length()-1;int object=-1;for(int i=first;i<end;++i) if(rich_quote_object(q->document(),i)) {object=i;break;}
            if(block.blockFormat().property(kRichBlockTag).toString()!=">^") {if(object<0) continue;QTextCursor at(q->document());at.setPosition(object);at.setPosition(object+1,QTextCursor::KeepAnchor);QTextCursor frame(block);frame.setBlockFormat(rich_block_format(q,">^",at.charFormat().property(kRichQuoteId).toInt()));}
            if(object<0) {
                bool inheritedPayload=false;
                for(auto it=block.begin();!it.atEnd();++it) inheritedPayload|=it.fragment().charFormat().hasProperty(kRichQuotePayload);
                // Qt drops ObjectType from typed text, but carries custom
                // properties across an IME paragraph split beside an object.
                // Such text is an outside prefix/suffix, not a new quote body.
                if(inheritedPayload) {QTextCursor outside(block);outside.setBlockFormat(rich_block_format(q,{},0));stripOutsideQuoteTags(block);}
                else if(end>first) collapseBlock(block);
                else {QTextCursor empty(block);empty.setBlockFormat(rich_block_format(q,{},0));empty.setCharFormat(rich_char_format(q->font(),{}));}
                continue;
            }
            if(object>first) {const auto quoteFormat=block.blockFormat();QTextCursor split(q->document());split.setPosition(object);split.insertBlock(quoteFormat,rich_object_format(rich_decode_quote([&] {QTextCursor at(q->document());at.setPosition(object);at.setPosition(object+1,QTextCursor::KeepAnchor);return at.charFormat();}()),quoteFormat.property(kRichQuoteId).toInt()));QTextCursor before(block);before.setBlockFormat(rich_block_format(q,{},0));stripOutsideQuoteTags(block);continue;}
            if(object+1<end) {QTextCursor split(q->document());split.setPosition(object+1);split.insertBlock(rich_block_format(q,{},0),rich_char_format(q->font(),{}));const auto after=split.block();stripOutsideQuoteTags(after);}
        }
        const auto newlines=unwantedNewlines();
        for(auto i=newlines.crbegin();i!=newlines.crend();++i) {QTextCursor repair(q->document());repair.setPosition(*i);repair.setPosition(*i+1,QTextCursor::KeepAnchor);repair.insertText(" ",repair.charFormat());}
        rootFrame();edit.endEditBlock();
    }
    int quoteHit(QPoint point) const {
        if(!quoteObjects || !displayValid()) return -1;const QPoint shift(-q->horizontalScrollBar()->value(),-q->verticalScrollBar()->value());const int cutoff=int(3.8*QFontMetrics(q->font()).height());
        const QSize size(12,8);
        for(auto block=q->document()->begin();block.isValid();block=block.next()) {const auto tag=block.blockFormat().property(kRichBlockTag).toString();if(!rich_is_quote(tag)) continue;const auto rect=q->document()->documentLayout()->blockBoundingRect(block).toRect();if(tag!=">^" && rect.height()<=cutoff) continue;const auto target=rect.marginsAdded(QMargins(10,2,20,2)).translated(10+shift.x(),shift.y());if(QRect(target.right()+1-size.width()-6,target.bottom()+1-size.height()-4,size.width()+6,size.height()+4).contains(point)) return block.position();}return -1;
    }
    void rootFrame() {
        if(updatingRoot) return;
        const QScopedValueRollback guard(updatingRoot,true);
        const auto document=q->document();auto format=document->rootFrame()->frameFormat();
        const bool pre=rich_is_pre(document->firstBlock().blockFormat().property(kRichBlockTag).toString());
        const auto firstTag=document->firstBlock().blockFormat().property(kRichBlockTag).toString();
        const qreal top=pre?26.:(messageDisplay()&&rich_is_quote(firstTag)?6.:document->documentMargin());
        const qreal right=messageDisplay()?document->documentMargin():std::max(qCeil(document->documentMargin()),q->cursorWidth()+1);
        const auto lastTag=document->lastBlock().blockFormat().property(kRichBlockTag).toString();const qreal bottom=messageDisplay()?((rich_is_quote(lastTag)||rich_is_pre(lastTag))?6.:document->documentMargin()):format.bottomMargin();
        if(format.topMargin()==top && format.rightMargin()==right && format.bottomMargin()==bottom) return;
        QTextCursor edit(document);edit.joinPreviousEditBlock();format.setTopMargin(top);format.setRightMargin(right);format.setBottomMargin(bottom);document->rootFrame()->setFrameFormat(format);edit.endEditBlock();
    }
    QVector<NativeRichSpan> spoilerRanges() const {
        QVector<NativeRichSpan> ranges;
        for(auto block=q->document()->begin();block.isValid();block=block.next()) for(auto it=block.begin();!it.atEnd();++it) {
            const auto fragment=it.fragment();if(!fragment.isValid() || !fragment.charFormat().property(kRichTags).toString().split(QChar(92)).contains("||")) continue;
            if(!ranges.empty() && ranges.back().offset+ranges.back().length==fragment.position()) ranges.back().length+=fragment.length();
            else ranges.push_back({fragment.position(),fragment.length(),"||"});
        }
        return ranges;
    }
    void refreshSpoilers() {
        const auto ranges=spoilerRanges();hasSpoilers=!ranges.empty();for(auto block=q->document()->begin();block.isValid() && !hasSpoilers;block=block.next()) for(auto it=block.begin();!it.atEnd();++it) {const auto fragment=it.fragment();if(fragment.charFormat().objectType()!=kRichCollapsedObject) continue;for(const auto& span:rich_decode_quote(fragment.charFormat()).spans) hasSpoilers|=span.tags.split(QChar(92)).contains("||");}const auto cursor=q->textCursor();bool revealed=false;
        for(const auto& range:ranges) revealed|=cursor.hasSelection()
            ? cursor.selectionStart()<range.offset+range.length && range.offset<cursor.selectionEnd()
            : range.offset<cursor.position() && cursor.position()<=range.offset+range.length;
        if(revealed!=spoilerRevealed) {spoilerRevealed=revealed;spoilerFade.stop();spoilerFade.setStartValue(spoilerOpacity);spoilerFade.setEndValue(revealed?0.:1.);spoilerFade.start();}
        if(rendersRich() && hasSpoilers && q->isVisible() && native_animation_allowed(NativeAnimationCategory::ChatSpoiler)) {if(!spoilerTimer.isActive()) spoilerTimer.start();}
        else spoilerTimer.stop();
        q->viewport()->update();
    }
    void paintSpoilers(QPaintEvent* event) {
        if(!rendersRich() || !hasSpoilers) return;
        QPainter painter(q->viewport());painter.setClipRect(event->rect());
        const auto ranges=spoilerRanges();const QPoint scroll(-q->horizontalScrollBar()->value(),-q->verticalScrollBar()->value());
        const bool outgoing=messageDisplay()&&q->property("nativeRichMessageOutgoing").toBool();const auto fg=native_theme_color(outgoing?"msgOutDateFg":"msgInDateFg",QColor("#8c9c8c"));
        const auto messageBg=messageDisplay()?q->property("nativeRichMessageBackgroundColor").value<QColor>():QColor();const auto bg=messageBg.isValid()?messageBg:native_theme_color(q->objectName()=="composerInput"?"historyComposeAreaBg":"boxBg",Qt::white);
        const int status=text_spoiler_frame_status(q->devicePixelRatioF());
        q->setProperty("nativeRichSpoilerMaskReady",status==1);q->setProperty("nativeRichSpoilerOpacity",spoilerOpacity);q->setProperty("nativeRichSpoilerFrame",spoilerFrame);
        for(auto block=q->document()->begin();block.isValid();block=block.next()) {
            const auto blockRect=q->document()->documentLayout()->blockBoundingRect(block);auto* layout=block.layout();const bool quote=rich_is_quote(block.blockFormat().property(kRichBlockTag).toString());
            auto background=bg;if(quote) {const auto color=quoteColor.isValid()?quoteColor:native_theme_color("msgInReplyBarColor",QColor("#4fa3dd"));background=QColor(qRound(bg.red()*.88+color.red()*.12),qRound(bg.green()*.88+color.green()*.12),qRound(bg.blue()*.88+color.blue()*.12));}
            for(int i=0;i<layout->lineCount();++i) {const auto line=layout->lineAt(i);const int first=block.position()+line.textStart(),last=first+line.textLength();
                for(const auto& range:ranges) {const int from=std::max(first,range.offset),till=std::min(last,range.offset+range.length);if(from>=till) continue;
                    const qreal x=line.cursorToX(from-block.position()),right=line.cursorToX(till-block.position());
                    const auto rect=QRectF(blockRect.x()+std::min(x,right)+scroll.x(),blockRect.y()+line.y()+scroll.y(),std::abs(right-x),line.height()).toRect();if(!rect.intersects(event->rect())) continue;
                    painter.setOpacity(spoilerOpacity);painter.fillRect(rect,background);
                    if(status==1) {painter.setOpacity(.5+.5*spoilerOpacity);paint_text_spoiler(painter,rect,spoilerFrame,q->devicePixelRatioF(),fg,QPoint(0,scroll.y()));}
                }
            }
        }
    }
    void selectionPalette() {
        if(updatingPalette) return;
        const bool outgoing=messageDisplay()&&q->property("nativeRichMessageOutgoing").toBool();const auto background=native_theme_color(outgoing?"msgOutBgSelected":"msgInBgSelected",QColor("#c2dcf2")),foreground=native_theme_color(outgoing?"historyTextOutFgSelected":"historyTextInFgSelected",Qt::black);auto palette=q->palette();
        if(palette.color(QPalette::Highlight)==background && palette.color(QPalette::HighlightedText)==foreground) return;
        const QScopedValueRollback guard(updatingPalette,true);palette.setColor(QPalette::Highlight,background);palette.setColor(QPalette::HighlightedText,foreground);q->setPalette(palette);
    }
    void colors() {
        QList<QTextEdit::ExtraSelection> selections;
        for(auto block=q->document()->begin();block.isValid();block=block.next()) for(auto it=block.begin();!it.atEnd();++it) {
            const auto fragment=it.fragment();const auto tags=fragment.charFormat().property(kRichTags).toString();
            std::optional<QColor> color;
            if(fragment.charFormat().isAnchor() && linkColor.isValid())color=linkColor;
            for(const auto& tag:tags.split(QChar(92))) {
                if(rich_link(tag)) color=linkColor.isValid()?linkColor:native_theme_color("windowActiveTextFg",QColor("#168acd"));
                else if(tag==rich_code() || rich_is_pre(tag)) color=monoColor.isValid()?monoColor:native_theme_color("msgInMonoFg",QColor("#4e7396"));
            }
            if(!color || !fragment.isValid()) continue;
            QTextEdit::ExtraSelection selected;selected.cursor=QTextCursor(q->document());selected.cursor.setPosition(fragment.position());selected.cursor.setPosition(fragment.position()+fragment.length(),QTextCursor::KeepAnchor);selected.format.setForeground(*color);selections.push_back(selected);
        }
        if(messageDisplay())for(const auto& link:native_detect_text_links(q->document()->toPlainText())) {
            QTextCursor cursor(q->document());cursor.setPosition(link.offset);cursor.setPosition(link.offset+link.length,QTextCursor::KeepAnchor);
            bool code=false;for(auto block=q->document()->findBlock(link.offset);block.isValid()&&block.position()<link.offset+link.length;block=block.next()) {
                code|=rich_is_pre(block.blockFormat().property(kRichBlockTag).toString());
                for(auto it=block.begin();!it.atEnd();++it){const auto fragment=it.fragment();if(fragment.position()>=link.offset+link.length||fragment.position()+fragment.length()<=link.offset)continue;for(const auto& tag:fragment.charFormat().property(kRichTags).toString().split(QChar(92)))code|=tag==rich_code()||rich_is_pre(tag);}
            }
            if(code)continue;QTextEdit::ExtraSelection selected;selected.cursor=cursor;selected.format.setForeground(linkColor);selections.push_back(selected);
        }
        q->setExtraSelections(selections);q->viewport()->update();
    }
    std::pair<int,int> linkRange(QTextCursor cursor) const {
        if(cursor.hasSelection()) return {cursor.selectionStart(),cursor.selectionEnd()};
        const int size=q->document()->characterCount()-1;
        int position=std::clamp(cursor.position(),0,size);
        const auto linkAt=[&](int at) {
            if(at<0 || at>=size) return QString();
            QTextCursor one(q->document());one.setPosition(at);one.setPosition(at+1,QTextCursor::KeepAnchor);
            for(const auto& tag:one.charFormat().property(kRichTags).toString().split(QChar(92))) if(rich_link(tag)) return tag;
            return QString();
        };
        auto link=linkAt(position);if(link.isEmpty() && position>0) { link=linkAt(position-1);if(!link.isEmpty()) --position; }
        if(link.isEmpty()) return {cursor.position(),cursor.position()};
        int from=position,till=position+1;while(from>0 && linkAt(from-1)==link) --from;while(till<size && linkAt(till)==link) ++till;return {from,till};
    }
};

NativeTaggedTextEdit::NativeTaggedTextEdit(QWidget* parent):QTextEdit(parent),rich_(std::make_unique<Impl>()) {
    rich_->q=this;setAcceptRichText(false);
    rich_->emojiRenderer=std::make_unique<NativeInputEmojiRenderer>(this);document()->documentLayout()->registerHandler(QTextFormat::ImageObject,rich_->emojiRenderer.get());
    rich_->quoteRenderer=std::make_unique<NativeQuoteObjectRenderer>(this,[this] {return rich_->spoilerFrame;});document()->documentLayout()->registerHandler(kRichCollapsedObject,rich_->quoteRenderer.get());
    connect(document(),&QTextDocument::contentsChange,this,[this](int position,int,int added) {rich_->limitLength(position,added);rich_->normalizeRichDocument();});
    connect(document(),&QTextDocument::contentsChange,this,[this](int,int,int) { if(!rich_->performingUndoRedo) rich_->rootFrame(); });
    rich_->spoilerFade.setDuration(200);rich_->spoilerFade.setNativeCategory(NativeAnimationCategory::ChatSpoiler);
    connect(&rich_->spoilerFade,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) {rich_->spoilerOpacity=value.toReal();viewport()->update();});
    rich_->spoilerTimer.setInterval(33);connect(&rich_->spoilerTimer,&QTimer::timeout,this,[this] {rich_->spoilerFrame=(rich_->spoilerFrame+1)%60;viewport()->update();});
    native_animation_bind_timer(&rich_->spoilerTimer,this,[this] {return rich_->rendersRich() && rich_->hasSpoilers && isVisible();},NativeAnimationCategory::ChatSpoiler);
    connect(this,&QTextEdit::cursorPositionChanged,this,[this] {rich_->refreshSpoilers();});
    connect(this,&QTextEdit::selectionChanged,this,[this] {rich_->refreshSpoilers();});
    connect(document(),&QTextDocument::contentsChanged,this,[this] { ++rich_->revision;if(!rich_->updating) {rich_->colors();rich_->refreshSpoilers();} });
    rich_->selectionPalette();
}
NativeTaggedTextEdit::~NativeTaggedTextEdit() { disconnect(document(),nullptr,this,nullptr);disconnect(this,nullptr,this,nullptr);rich_->spoilerTimer.stop();rich_->spoilerFade.stop();if(rich_->menu) rich_->menu->close(); }
void NativeTaggedTextEdit::insertPlainText(const QString& text) {auto transaction=textCursor();const bool grouped=rich_contains_emoji(QStringView(text)) || rich_->atQuoteBoundary() || (rich_->maximumLength>=0 && document()->characterCount()-1-transaction.selectedText().size()+text.size()>rich_->maximumLength);if(grouped) transaction.beginEditBlock();QTextEdit::insertPlainText(text);if(grouped) transaction.endEditBlock();}
void NativeTaggedTextEdit::undo() {const QScopedValueRollback guard(rich_->performingUndoRedo,true);QTextEdit::undo();rich_->colors();rich_->refreshSpoilers();emit formattingChanged();}
void NativeTaggedTextEdit::redo() {const QScopedValueRollback guard(rich_->performingUndoRedo,true);QTextEdit::redo();rich_->colors();rich_->refreshSpoilers();emit formattingChanged();}
bool NativeTaggedTextEdit::quoteObjectsEnabled() const {return rich_->quoteObjects;}
void NativeTaggedTextEdit::setNoNewlines(bool enabled) {if(rich_->noNewlines==enabled) return;rich_->noNewlines=enabled;rich_->normalizeRichDocument();}
void NativeTaggedTextEdit::setMaximumLength(int maximum) {
    rich_->maximum_unicode_length = -1;
    rich_->maximumLength = std::max(-1, maximum);
    rich_->limitLength(0, 0);
    rich_->normalizeRichDocument();
}
void NativeTaggedTextEdit::setMaximumUnicodeLength(int maximum) {
    rich_->maximumLength = -1;
    rich_->maximum_unicode_length = std::max(-1, maximum);
    rich_->limitLength(0, 0);
    rich_->normalizeRichDocument();
}
qreal NativeTaggedTextEdit::measuredRichTextHeight(qreal textWidth) const {
    std::unique_ptr<QTextDocument> measure(document()->clone());
    // QTextDocument::clone copies formats, but not QObject layout handlers.
    measure->documentLayout()->registerHandler(kRichCollapsedObject,rich_->quoteRenderer.get());
    measure->documentLayout()->registerHandler(QTextFormat::ImageObject,rich_->emojiRenderer.get());
    measure->setTextWidth(std::max<qreal>(1,textWidth));
    measure->markContentsDirty(0,measure->characterCount());
    return measure->size().height();
}
void NativeTaggedTextEdit::setQuoteObjectsEnabled(bool enabled) {
    const QScopedValueRollback formatting(rich_->formattingChange,true);
    if(rich_->quoteObjects==enabled) return;auto state=richState();rich_->quoteObjects=enabled;
    if(enabled) rich_->normalizeRichDocument();else setRichState(state);rich_->refreshSpoilers();viewport()->update();
}
void NativeTaggedTextEdit::toggleQuoteCollapsed(int position) {
    const QScopedValueRollback formatting(rich_->formattingChange,true);
    if(!rich_->quoteObjects || !rich_->displayValid() || position<0 || position>=document()->characterCount()-1) return;
    const auto block=document()->findBlock(position);const auto tag=block.blockFormat().property(kRichBlockTag).toString();if(!rich_is_quote(tag)) return;
    if(tag!=">^" && document()->documentLayout()->blockBoundingRect(block).height()<=int(3.8*QFontMetrics(font()).height())) return;
    {
        const QScopedValueRollback guard(rich_->normalizingObjects,true);QTextCursor edit(document());edit.beginEditBlock();
        if(tag==">^") rich_->expandBlock(block);else rich_->collapseBlock(block,!rich_->messageDisplay());edit.endEditBlock();
    }
    rich_->normalizeRichDocument();rich_->rootFrame();rich_->colors();rich_->refreshSpoilers();ensureCursorVisible();
}
bool NativeTaggedTextEdit::formattingEnabled() const { return rich_->enabled; }
void NativeTaggedTextEdit::setPrivateMimeFormattingEnabled(bool enabled) {rich_->privateMimeFormatting=enabled;}
bool NativeTaggedTextEdit::privateMimeFormattingEnabled() const {return rich_->privateMimeFormatting;}
void NativeTaggedTextEdit::setPrivateMimeReceptionEnabled(bool enabled) {rich_->privateMimeReception=enabled;rich_->refreshSpoilers();viewport()->update();}
quint64 NativeTaggedTextEdit::richRevision() const { return rich_->revision; }
bool NativeTaggedTextEdit::hasFormatting() const { return richState().hasFormatting(); }
void NativeTaggedTextEdit::setFormattingTagsSubset(QStringList tags) {rich_->formattingTags=std::move(tags);setFormattingEnabled(rich_->enabled,rich_->notes);}
void NativeTaggedTextEdit::setFormattingEnabled(bool enabled,bool notes) {
    for(auto* shortcut:rich_->shortcuts) delete shortcut;rich_->shortcuts.clear();rich_->enabled=enabled;rich_->notes=notes;
    if(enabled) for(auto action:{NativeFormattingAction::Bold,NativeFormattingAction::Italic,NativeFormattingAction::Underline,NativeFormattingAction::Strikeout,NativeFormattingAction::Blockquote,NativeFormattingAction::Monospace,NativeFormattingAction::Spoiler,NativeFormattingAction::Link,NativeFormattingAction::Date,NativeFormattingAction::Clear}) {
        if(!rich_->supports(action)) continue;
        auto* shortcut=new QShortcut(rich_sequence(action),this);shortcut->setContext(Qt::WidgetShortcut);connect(shortcut,&QShortcut::activated,this,[this,action] { applyFormatting(action); });rich_->shortcuts.push_back(shortcut);
    }
    rich_->refreshSpoilers();
}
namespace {
NativeRichTextState rich_document_state(QTextDocument* document) {
    NativeRichTextState state;state.text=document->toPlainText();
    auto raw=document->toRawText();raw.replace(QChar::ParagraphSeparator,QLatin1Char('\n'));if(raw!=state.text) state.rawText=raw;
    for(auto block=document->begin();block.isValid();block=block.next()) {
        const auto bf=block.blockFormat();const auto tag=bf.property(kRichBlockTag).toString();
        if(!tag.isEmpty()) state.blocks.push_back({block.position(),block.length()-1,bf.property(kRichQuoteId).toInt(),tag});
        for(auto it=block.begin();!it.atEnd();++it) {
            const auto fragment=it.fragment();const auto chars=fragment.charFormat().property(kRichTags).toString();const auto tags=tag.isEmpty()?chars:rich_added(rich_without_blocks(chars),tag);
            if(!fragment.isValid() || tags.isEmpty()) continue;
            if(!state.spans.empty() && state.spans.back().offset+state.spans.back().length==fragment.position() && state.spans.back().tags==tags) state.spans.back().length+=fragment.length();
            else state.spans.push_back({fragment.position(),fragment.length(),tags});
        }
        if(block.next().isValid()) {
            // Qt stores the hard separator's character format on the next
            // block. Fragments omit it,so snapshots must include it explicitly.
            const auto tags=rich_without_blocks(block.next().charFormat().property(kRichTags).toString());const int end=block.position()+block.length()-1;
            if(!tags.isEmpty()) {
                if(!state.spans.empty() && state.spans.back().offset+state.spans.back().length==end && state.spans.back().tags==tags) ++state.spans.back().length;
                else state.spans.push_back({end,1,tags});
            }
        }
    }
    return state;
}
}
NativeRichTextState NativeTaggedTextEdit::richState() const {return rich_expand_state(document(),rich_document_state(document()));}
QString NativeTaggedTextEdit::toPlainText() const {return richState().text;}

bool NativeTaggedTextEdit::requiresRichSubmission() const {
    const auto state=richState();return rich_->enabled ? native_requires_rich_submission(state) : state.hasFormatting();
}

NativeRichTextState NativeTaggedTextEdit::appliedRichState() const {
    if(!rich_->enabled) return richState();
    // The native accumulator sees an emoji's Unicode, while collapsed bodies
    // remain opaque tokens. Parsing a bare replacement character would treat
    // an emoji as whitespace and lose **emoji** Markdown formatting.
    const auto physical=rich_document_state(document());const auto visible=rich_expand_state(document(),physical,false);const auto parsed=native_apply_typed_markdown(visible);
    QVector<QTextCharFormat> replacements;bool objects=false;
    for(int i=physical.text.indexOf(QChar::ObjectReplacementCharacter);i>=0;i=physical.text.indexOf(QChar::ObjectReplacementCharacter,i+1)) {
        QTextCursor cursor(document());cursor.setPosition(i);cursor.setPosition(i+1,QTextCursor::KeepAnchor);if(!rich_emoji_token(cursor.charFormat()).isEmpty()) continue;replacements.push_back(cursor.charFormat());objects|=cursor.charFormat().objectType()==kRichCollapsedObject;
    }
    if(!objects) return parsed;
    NativeTaggedTextEdit result;result.setFont(font());const QScopedValueRollback defer(result.rich_->deferObjects,true);result.setRichState(parsed);int index=0;
    for(int i=parsed.text.indexOf(QChar::ObjectReplacementCharacter);i>=0;i=parsed.text.indexOf(QChar::ObjectReplacementCharacter,i+1)) {if(index>=replacements.size()) break;if(replacements[index].objectType()==kRichCollapsedObject) {QTextCursor cursor(result.document());cursor.setPosition(i);cursor.setPosition(i+1,QTextCursor::KeepAnchor);cursor.setCharFormat(replacements[index]);}++index;}
    return result.richState();
}

NativeRichTextState NativeTaggedTextEdit::selectedRichState() const {
    const auto cursor=textCursor();return richStateForDocumentRange(cursor.selectionStart(),cursor.selectionEnd());
}
NativeRichTextState NativeTaggedTextEdit::richStateForDocumentRange(int from,int till) const {
    from=rich_logical_position(document(),from);till=rich_logical_position(document(),till);auto source=richState();NativeRichTextState result;
    result.text=source.text.mid(from,till-from);if(!source.rawText.isEmpty()) result.rawText=source.rawText.mid(from,till-from);
    for(const auto& span:source.spans) {const int first=std::max(from,span.offset),last=std::min(till,span.offset+span.length);if(first<last) rich_append_span(result.spans,first-from,last-first,span.tags);}
    for(const auto& block:source.blocks) {const int first=std::max(from,block.position),last=std::min(till,block.position+block.length);if(first<last) result.blocks.push_back({first-from,last-first,block.quoteId,block.tag});}
    return result;
}

void NativeTaggedTextEdit::setPlainText(const QString& text) { NativeRichTextState state;state.text=text;setRichState(state); }
void NativeTaggedTextEdit::setRichState(const NativeRichTextState& state) {
    const auto notify=qScopeGuard([this] { emit formattingChanged(); });
    const auto reconcile=qScopeGuard([this] {rich_->normalizeRichDocument();document()->clearUndoRedoStacks();moveCursor(QTextCursor::End);rich_->colors();rich_->refreshSpoilers();});const QScopedValueRollback defer(rich_->deferObjects,true);
    const QScopedValueRollback updating(rich_->updating,true);
    auto raw=state.rawText;auto normalized=raw;normalized.replace(QChar::LineSeparator,QLatin1Char('\n'));
    if(raw.isEmpty() || normalized!=state.text) raw=state.text;
    QTextEdit::setPlainText(raw);
    QTextCursor all(document());all.select(QTextCursor::Document);all.setCharFormat(rich_char_format(font(),{}));all.setBlockFormat(rich_block_format(this,{},0));
    for(const auto& span:state.spans) {
        if(span.offset<0 || span.length<=0 || span.offset>=document()->characterCount()-1) continue;
        QTextCursor cursor(document());cursor.setPosition(span.offset);cursor.setPosition(std::min(span.offset+span.length,document()->characterCount()-1),QTextCursor::KeepAnchor);cursor.setCharFormat(rich_char_format(font(),rich_filtered(span.tags,false)));
    }
    for(const auto& block:state.blocks) if(block.position>=0 && block.position<document()->characterCount()) {
        const auto tag=rich_filtered(block.tag,false);if(!rich_is_quote(tag) && !rich_is_pre(tag)) continue;
        QTextCursor cursor(document());cursor.setPosition(block.position);cursor.setBlockFormat(rich_block_format(this,tag,block.quoteId));rich_->nextQuoteId=std::max(rich_->nextQuoteId,block.quoteId);
    }
    document()->clearUndoRedoStacks();moveCursor(QTextCursor::End);rich_->colors();rich_->refreshSpoilers();
}
void NativeTaggedTextEdit::refreshRichPalette() { rich_->selectionPalette();rich_->colors(); }
void NativeTaggedTextEdit::setRichPaletteColors(QColor link,QColor mono) {
    if(rich_->linkColor==link&&rich_->monoColor==mono)return;
    rich_->linkColor=std::move(link);rich_->monoColor=std::move(mono);rich_->colors();
}
void NativeTaggedTextEdit::setRichQuoteColor(const QColor& color) { rich_->quoteColor=color;viewport()->update(); }

namespace {
QVector<NativeRichSpan> rich_runs(QTextDocument* document,int from,int till) {
    QVector<NativeRichSpan> result;int filled=from;
    for(auto block=document->findBlock(from);block.isValid() && block.position()<till;block=block.next()) {
        for(auto it=block.begin();!it.atEnd();++it) {
            const auto fragment=it.fragment();if(!fragment.isValid()) continue;
            const int a=std::max(from,fragment.position()),b=std::min(till,fragment.position()+fragment.length());if(a>=b) continue;
            if(filled<a) result.push_back({filled,a-filled,{}});
            result.push_back({a,b-a,fragment.charFormat().property(kRichTags).toString()});filled=b;
        }
        const int end=block.position()+block.length()-1;
        if(end>=from && end<till && block.next().isValid()) { result.push_back({end,1,rich_without_blocks(block.next().charFormat().property(kRichTags).toString())});filled=end+1; }
    }
    if(filled<till) result.push_back({filled,till-filled,{}});return result;
}
NativeRichTextState rich_expand_state(QTextDocument* document,const NativeRichTextState& physical,bool expandQuotes) {
    if(!physical.text.contains(QChar::ObjectReplacementCharacter)) return physical;bool objects=false;
    for(int i=physical.text.indexOf(QChar::ObjectReplacementCharacter);i>=0;i=physical.text.indexOf(QChar::ObjectReplacementCharacter,i+1)) objects|=(expandQuotes && rich_quote_object(document,i)) || !rich_emoji_at(document,i).isEmpty();if(!objects) return physical;
    NativeRichTextState result;const auto raw=physical.rawText.isEmpty()?physical.text:physical.rawText;
    for(const auto& run:rich_runs(document,0,physical.text.size())) {
        int from=run.offset;const int end=std::min(run.offset+run.length,int(physical.text.size()));
        for(int i=from;i<end;++i) if(physical.text[i]==QChar::ObjectReplacementCharacter && ((expandQuotes && rich_quote_object(document,i)) || !rich_emoji_at(document,i).isEmpty())) {
            if(from<i) {const int start=result.text.size();result.text+=physical.text.mid(from,i-from);result.rawText+=raw.mid(from,i-from);rich_append_span(result.spans,start,i-from,run.tags);}
            QTextCursor cursor(document);cursor.setPosition(i);cursor.setPosition(i+1,QTextCursor::KeepAnchor);const auto body=rich_decode_quote(cursor.charFormat());const auto emoji=rich_emoji_token(cursor.charFormat());const int start=result.text.size();
            if(!emoji.isEmpty()) {result.text+=emoji;result.rawText+=emoji;rich_append_span(result.spans,start,emoji.size(),run.tags);}
            else if(body.text.isEmpty()) {result.text+=QChar::ObjectReplacementCharacter;result.rawText+=QChar::ObjectReplacementCharacter;rich_append_span(result.spans,start,1,run.tags);}
            else {result.text+=body.text;result.rawText+=body.rawText.isEmpty()?body.text:body.rawText;int filled=0;for(const auto& inner:body.spans) {if(filled<inner.offset) rich_append_span(result.spans,start+filled,inner.offset-filled,">^");rich_append_span(result.spans,start+inner.offset,inner.length,rich_added(inner.tags,">^"));filled=inner.offset+inner.length;}if(filled<body.text.size()) rich_append_span(result.spans,start+filled,body.text.size()-filled,">^");}
            from=i+1;
        }
        if(from<end) {const int start=result.text.size();result.text+=physical.text.mid(from,end-from);result.rawText+=raw.mid(from,end-from);rich_append_span(result.spans,start,end-from,run.tags);}
    }
    for(const auto& block:physical.blocks) {const int from=rich_logical_position(document,block.position,expandQuotes),till=rich_logical_position(document,block.position+block.length,expandQuotes);result.blocks.push_back({from,till-from,block.quoteId,block.tag});}
    if(result.rawText==result.text) result.rawText.clear();return result;
}
bool rich_newline(QChar ch) { return ch=='\n' || ch==QChar::ParagraphSeparator || ch==QChar::LineSeparator; }
QString rich_without_links(QString tags) {
    auto parts=tags.split(QChar(92));
    parts.erase(std::remove_if(parts.begin(),parts.end(),[](const QString& tag) { return rich_link(tag); }),parts.end());return rich_join(parts);
}
}

void NativeTaggedTextEdit::applyFormatting(NativeFormattingAction action) {
    const auto notify=qScopeGuard([this] { emit formattingChanged(); });
    const QScopedValueRollback formatting(rich_->formattingChange,true);
    std::optional<std::pair<int,int>> logicalSelection;
    const auto reconcile=qScopeGuard([this,&logicalSelection] {rich_->normalizeRichDocument();if(logicalSelection && !rich_->deferObjects) {const auto [anchor,position]=*logicalSelection;QTextCursor cursor(document());cursor.setPosition(rich_physical_position(document(),anchor,anchor>=position));cursor.setPosition(rich_physical_position(document(),position,position>=anchor),QTextCursor::KeepAnchor);setTextCursor(cursor);}});const QScopedValueRollback defer(rich_->deferObjects,true);
    if(!rich_->allowed(action) || rich_->preedit) return;
    const auto original=textCursor();int from=original.selectionStart(),till=original.selectionEnd();
    if(action==NativeFormattingAction::Link || action==NativeFormattingAction::Date) {
        const auto range=rich_->linkRange(original);
        if(action==NativeFormattingAction::Date && from==till) {
            bool date=false;for(const auto& run:rich_runs(document(),range.first,range.second)) for(const auto& tag:run.tags.split(QChar(92))) date|=tag.startsWith("custom-date://");
            if(!date) return;
        }
        formattingEditRequested(action,range.first,range.second);return;
    }
    if(action==NativeFormattingAction::CodeLanguage) { const auto block=original.block();if(rich_is_pre(block.blockFormat().property(kRichBlockTag).toString())) formattingEditRequested(action,block.position(),block.position()+block.length()-1);return; }
    if(from>=till) return;
    if(rich_->quoteObjects) {
        QVector<int> objects;for(int i=from;i<till;++i) if(rich_quote_object(document(),i)) objects.push_back(i);
        if(!objects.empty()) {
            const int logicalFrom=rich_logical_position(document(),from),logicalTill=rich_logical_position(document(),till);const bool forward=original.position()>=original.anchor();QTextCursor edit(document());edit.beginEditBlock();
            for(auto it=objects.crbegin();it!=objects.crend();++it) rich_->expandBlock(document()->findBlock(*it),true);
            QTextCursor selection(document());selection.setPosition(rich_physical_position(document(),forward?logicalFrom:logicalTill,!forward));selection.setPosition(rich_physical_position(document(),forward?logicalTill:logicalFrom,forward),QTextCursor::KeepAnchor);setTextCursor(selection);applyFormatting(action);
            const auto selected=textCursor();logicalSelection=std::pair(rich_logical_position(document(),selected.anchor()),rich_logical_position(document(),selected.position()));edit.endEditBlock();return;
        }
    }
    if(document()->characterAt(from)==QChar::ParagraphSeparator) ++from;
    if(till>from && document()->characterAt(till-1)==QChar::ParagraphSeparator) --till;
    if(from>=till) return;
    auto tag=rich_action_tag(action);
    if(action==NativeFormattingAction::Monospace) {
        bool multiline=false;for(int i=from;i<till;++i) multiline|=rich_newline(document()->characterAt(i));
        if(multiline && (!from || rich_newline(document()->characterAt(from-1))) && (till==document()->characterCount()-1 || rich_newline(document()->characterAt(till)))) tag=rich_pre();
    }
    const auto initial=rich_runs(document(),from,till);int filled=from,checkTill=till;bool remove=true;
    // Native CheckFullTextTag skips untagged whitespace gaps,while checking
    // every actual tag run. A pre query accepts pre languages;an inline-code
    // query also accepts pre,as TextUtilities' normalized code check does.
    for(const auto& run:initial) if(!run.tags.isEmpty()) {
        while(filled<till && document()->characterAt(filled).isSpace()) ++filled;
        if(run.offset>filled) remove=false;
        bool present=false;for(const auto& part:run.tags.split(QChar(92))) present|=tag==rich_pre()?rich_is_pre(part):(rich_is_pre(part)?rich_code():part)==tag;
        remove&=present;filled=std::clamp(run.offset+run.length,filled,till);
    }
    while(checkTill>filled && document()->characterAt(checkTill-1).isSpace()) --checkTill;
    remove&=filled>=checkTill;
    QTextCursor edit(document());edit.beginEditBlock();
    const bool blockTag=rich_is_quote(tag) || rich_is_pre(tag);
    if(blockTag && !remove) {
        // Block tags own their boundary paragraphs;soft lines keep the block
        // one native quote/pre rectangle without changing logical UTF-16 text.
        if(from>0 && document()->characterAt(from-1)!=QChar::ParagraphSeparator) { edit.setPosition(from);edit.insertBlock();++from;++till; }
        if(till<document()->characterCount()-1 && document()->characterAt(till)!=QChar::ParagraphSeparator) { edit.setPosition(till);edit.insertBlock(); }
        for(int i=till-1;i>=from;--i) if(document()->characterAt(i)==QChar::ParagraphSeparator) { edit.setPosition(i);edit.deleteChar();edit.insertText(QString(QChar::LineSeparator)); }
        edit.setPosition(from);edit.setPosition(till,QTextCursor::KeepAnchor);edit.setBlockFormat(rich_block_format(this,tag,++rich_->nextQuoteId));
    }
    const auto runs=rich_runs(document(),from,till);
    for(const auto& run:runs) {
        QString updated;
        if(action==NativeFormattingAction::Clear) updated={};
        else if(remove) {
            updated=rich_removed(run.tags,tag);
            if(action==NativeFormattingAction::Monospace) { auto parts=updated.split(QChar(92));parts.erase(std::remove_if(parts.begin(),parts.end(),[](const QString& part) { return part==rich_code() || rich_is_pre(part); }),parts.end());updated=rich_join(parts); }
        } else updated=rich_separate(tag)?tag:rich_added(run.tags,tag);
        QTextCursor cursor(document());cursor.setPosition(run.offset);cursor.setPosition(run.offset+run.length,QTextCursor::KeepAnchor);rich_format_range(document(),run.offset,run.offset+run.length,font(),updated);
    }
    QVector<int> hardLines;
    if(action==NativeFormattingAction::Clear || remove || rich_separate(tag)) {
        for(auto block=document()->findBlock(from);block.isValid() && block.position()<till;block=block.next()) {
            const auto previous=block.blockFormat().property(kRichBlockTag).toString();
            if(previous.isEmpty() || from>block.position() || block.position()+block.length()>till+1) continue;
            const bool removePrevious=action==NativeFormattingAction::Clear
                || (remove && (previous==tag || (action==NativeFormattingAction::Monospace && rich_is_pre(previous))))
                || (!remove && rich_separate(tag) && previous!=tag);
            if(removePrevious) {
                QTextCursor cursor(block);cursor.setBlockFormat(rich_block_format(this,{},0));
                for(int i=block.position();i<block.position()+block.length()-1;++i) if(document()->characterAt(i)==QChar::LineSeparator) hardLines.push_back(i);
            }
        }
    }
    for(auto it=hardLines.crbegin();it!=hardLines.crend();++it) {
        QTextCursor cursor(document());cursor.setPosition(*it);cursor.setPosition(*it+1,QTextCursor::KeepAnchor);const auto chars=cursor.charFormat();cursor.removeSelectedText();cursor.insertBlock(rich_block_format(this,{},0),chars);
    }
    edit.endEditBlock();
    QTextCursor selection(document());selection.setPosition(original.position()>=original.anchor()?from:till);selection.setPosition(original.position()>=original.anchor()?till:from,QTextCursor::KeepAnchor);setTextCursor(selection);rich_->colors();
}

void NativeTaggedTextEdit::commitRichLink(int from,int till,NativeRichTextState replacement,const QString& link) {
    const auto notify=qScopeGuard([this] { emit formattingChanged(); });
    const auto reconcile=qScopeGuard([this] {rich_->normalizeRichDocument();});const QScopedValueRollback defer(rich_->deferObjects,true);
    if(!rich_->valid() || from<0 || till<from || till>document()->characterCount()-1 || replacement.text.isEmpty()) return;
    QTextCursor edit(document());edit.beginEditBlock();edit.setPosition(from);edit.setPosition(till,QTextCursor::KeepAnchor);
    edit.insertText(replacement.text,rich_char_format(font(),link));const int end=from+replacement.text.size();
    for(const auto& span:replacement.spans) {
        if(span.offset<0 || span.length<=0 || qint64(span.offset)+span.length>replacement.text.size()) continue;
        const int first=from+span.offset,last=std::min(from+span.offset+span.length,document()->characterCount()-1);
        if(first>=last) continue;
        QTextCursor cursor(document());cursor.setPosition(first);cursor.setPosition(last,QTextCursor::KeepAnchor);
        cursor.setCharFormat(rich_char_format(font(),rich_added(rich_without_links(rich_filtered(span.tags,rich_->notes)),link)));
    }
    edit.endEditBlock();edit.setPosition(std::min(end,document()->characterCount()-1));setTextCursor(edit);ensureCursorVisible();
}
void NativeTaggedTextEdit::commitCodeLanguage(int position,const QString& language) {
    const auto notify=qScopeGuard([this] { emit formattingChanged(); });
    const QScopedValueRollback formatting(rich_->formattingChange,true);
    const auto reconcile=qScopeGuard([this] {rich_->normalizeRichDocument();});const QScopedValueRollback defer(rich_->deferObjects,true);
    if(!rich_->valid() || position<0 || position>=document()->characterCount()) return;
    const auto block=document()->findBlock(position);const auto old=block.blockFormat().property(kRichBlockTag).toString();if(!rich_is_pre(old)) return;
    const auto tag=rich_pre()+language;QTextCursor edit(block);edit.beginEditBlock();edit.setBlockFormat(rich_block_format(this,tag,block.blockFormat().property(kRichQuoteId).toInt()));
    for(const auto& run:rich_runs(document(),block.position(),block.position()+block.length()-1)) {
        auto parts=run.tags.split(QChar(92));parts.erase(std::remove_if(parts.begin(),parts.end(),[](const QString& part) { return rich_is_pre(part); }),parts.end());parts.push_back(tag);
        QTextCursor cursor(document());cursor.setPosition(run.offset);cursor.setPosition(run.offset+run.length,QTextCursor::KeepAnchor);rich_format_range(document(),run.offset,run.offset+run.length,font(),rich_join(parts));
    }
    edit.endEditBlock();rich_->colors();
}

void NativeTaggedTextEdit::contextMenuEvent(QContextMenuEvent* event) {
    if(!rich_->rendersRich()) { QTextEdit::contextMenuEvent(event);return; }
    if(rich_->menu) rich_->menu->close();
    auto* menu=createStandardContextMenu();if(!menu) return;
    menu->setAttribute(Qt::WA_DeleteOnClose);menu->setObjectName("richTextContextMenu");rich_->menu=menu;
    for(auto* action:menu->actions()) if(action->objectName()=="edit-undo" || action->objectName()=="edit-redo") {QObject::disconnect(action,nullptr,nullptr,nullptr);connect(action,&QAction::triggered,this,[this,redo=action->objectName()=="edit-redo"] {if(redo) this->redo();else undo();});}
    if(!rich_->enabled) {if(configureFormattingMenu) configureFormattingMenu(menu);menu->popup(event->globalPos());event->accept();return;}
    QAction* before=nullptr;bool seenDelete=false;
    for(auto* action:menu->actions()) { if(seenDelete) { before=action;break; } seenDelete=action->objectName()=="edit-delete"; }
    auto* formatting=new QAction("Formatting",menu);formatting->setObjectName("textFormatting");auto* submenu=new QMenu(menu);submenu->setObjectName("textFormattingMenu");formatting->setMenu(submenu);
    menu->insertSeparator(before);menu->insertAction(before,formatting);
    const auto cursor=textCursor();const bool hasText=cursor.hasSelection();
    const auto clicked=hasText?cursor:cursorForPosition(event->pos());const auto linkRange=rich_->linkRange(clicked);
    bool hasTags=false,overDate=false,overLink=false;
    for(const auto& run:rich_runs(document(),cursor.selectionStart(),cursor.selectionEnd())) hasTags|=!run.tags.isEmpty();
    for(const auto& run:rich_runs(document(),linkRange.first,linkRange.second)) for(const auto& tag:run.tags.split(QChar(92))) { overDate|=tag.startsWith("custom-date://");overLink|=rich_link(tag); }
    const bool links=!rich_->notes && bool(formattingEditRequested);
    formatting->setEnabled(rich_->valid() && (hasText || links));
    const auto add=[&](const QString& text,NativeFormattingAction action,bool enabled) {
        if(!rich_->supports(action)) return;
        const auto sequence=rich_sequence(action);auto label=text;if(!sequence.isEmpty()) label+='\t'+sequence.toString(QKeySequence::NativeText);
        auto* item=submenu->addAction(label);item->setData(int(action));item->setEnabled(enabled && rich_->allowed(action));
        connect(item,&QAction::triggered,this,[this,action,linkRange] {
            if(!rich_->allowed(action)) return;
            if(action==NativeFormattingAction::Link || action==NativeFormattingAction::Date) formattingEditRequested(action,linkRange.first,linkRange.second);
            else applyFormatting(action);
        });
    };
    add("Bold",NativeFormattingAction::Bold,hasText);add("Italic",NativeFormattingAction::Italic,hasText);add("Underline",NativeFormattingAction::Underline,hasText);add("Strikethrough",NativeFormattingAction::Strikeout,hasText);
    if(!rich_->notes) { add("Quote",NativeFormattingAction::Blockquote,hasText);add("Monospace",NativeFormattingAction::Monospace,hasText); }
    add("Spoiler",NativeFormattingAction::Spoiler,hasText);
    if(links) { submenu->addSeparator();add(overLink?"Edit link":"Create link",NativeFormattingAction::Link,true);add("Date",NativeFormattingAction::Date,hasText || overDate); }
    submenu->addSeparator();add("Clear formatting",NativeFormattingAction::Clear,hasText && hasTags);
    if(configureFormattingMenu) { configureFormattingMenu(menu);configureFormattingMenu(submenu); }
    menu->popup(event->globalPos());event->accept();
}
void NativeTaggedTextEdit::keyPressEvent(QKeyEvent* event) {
    if(!isReadOnly() && (event->matches(QKeySequence::Undo) || event->matches(QKeySequence::Redo))) {if(event->matches(QKeySequence::Redo)) redo();else undo();event->accept();return;}
    if(rich_->rendersRich() && !rich_->preedit && rich_->valid() && event->key()==Qt::Key_V && event->modifiers()==(Qt::ControlModifier|Qt::ShiftModifier)) {
        const QScopedValueRollback plain(rich_->plainPaste,true);paste();event->accept();return;
    }
    if(rich_->enabled && !rich_->preedit && rich_->valid()) {
        for(auto action:{NativeFormattingAction::Bold,NativeFormattingAction::Italic,NativeFormattingAction::Underline,NativeFormattingAction::Strikeout,NativeFormattingAction::Blockquote,NativeFormattingAction::Monospace,NativeFormattingAction::Spoiler,NativeFormattingAction::Link,NativeFormattingAction::Date,NativeFormattingAction::Clear}) {
            if(QKeySequence(event->keyCombination())==rich_sequence(action) && rich_->allowed(action)) { applyFormatting(action);event->accept();return; }
        }
        if(event->matches(QKeySequence::InsertParagraphSeparator)) {
            auto cursor=textCursor();cursor.beginEditBlock();
            const auto blockTag=cursor.block().blockFormat().property(kRichBlockTag).toString();
            if(!cursor.hasSelection() && blockTag.isEmpty()) cursor.insertText(QString(QChar::ParagraphSeparator));
            else {
                cursor.insertText(QString(QChar::LineSeparator));
                const auto block=cursor.block();const int position=cursor.position(),first=block.position(),till=first+block.length();
                if(!blockTag.isEmpty() && till-first>3 && (position==first+3 || position==till-1)
                    && document()->characterAt(position-1)==QChar::LineSeparator && document()->characterAt(position-2)==QChar::LineSeparator && document()->characterAt(position-3)==QChar::LineSeparator) {
                    const bool before=position==first+3;cursor.setPosition(position-3,QTextCursor::KeepAnchor);
                    cursor.insertText(QString(QChar::ParagraphSeparator),before?cursor.charFormat():rich_char_format(font(),{}));
                    if(before) cursor.setPosition(cursor.position()-1);
                    cursor.setBlockFormat(rich_block_format(this,{},0));
                }
            }
            cursor.endEditBlock();setTextCursor(cursor);ensureCursorVisible();event->accept();return;
        }
    }
    auto transaction=textCursor();const bool grouped=rich_contains_emoji(QStringView(event->text())) || rich_->atQuoteBoundary() || (rich_->maximumLength>=0 && !event->text().isEmpty() && document()->characterCount()-1-transaction.selectedText().size()+event->text().size()>rich_->maximumLength);if(grouped) transaction.beginEditBlock();QTextEdit::keyPressEvent(event);if(grouped) transaction.endEditBlock();
}
void NativeTaggedTextEdit::inputMethodEvent(QInputMethodEvent* event) {
    if(isReadOnly() || !isEnabled()) {event->ignore();return;}
    if(desktop_assets::native_emoji_length(QStringView(event->commitString()))>0) {
        // InputField::inputMethodEventInner finalizes composition before an
        // emoji commit (native issue29806), then inserts through plain MIME.
        // Qt otherwise places the next preedit after the old UTF-16 length.
        QInputMethodEvent clear;QTextEdit::inputMethodEvent(&clear);rich_->preedit=false;
        QMimeData data;data.setText(event->commitString());insertFromMimeData(&data);event->accept();return;
    }
    const auto reconcile=qScopeGuard([this] {if(!rich_->preedit) rich_->normalizeRichDocument();});
    rich_->preedit=!event->preeditString().isEmpty();auto transaction=textCursor();
    const int position=event->replacementLength()?std::clamp(transaction.position()+event->replacementStart(),0,document()->characterCount()-1):transaction.selectionStart();
    const QScopedValueRollback realPosition(rich_->imeInsertPosition,position),realLength(rich_->imeInsertLength,int(event->commitString().size()));
    const bool grouped=!event->commitString().isEmpty() && (rich_contains_emoji(QStringView(event->commitString())) || rich_->atQuoteBoundary() || (rich_->maximumLength>=0 && document()->characterCount()-1-transaction.selectedText().size()+event->commitString().size()>rich_->maximumLength));
    if(grouped) transaction.beginEditBlock();QTextEdit::inputMethodEvent(event);if(grouped) transaction.endEditBlock();
    if(!event->preeditString().isEmpty()) {
        const auto cursor=textCursor();const auto block=cursor.block();auto* layout=block.layout();
        // A mixed text+emoji commit remains a live composition. Qt stores its
        // preedit position before our owned images shorten the document.
        if(layout && layout->preeditAreaText()==event->preeditString()) {
            const int previous=layout->preeditAreaPosition(),wanted=cursor.position()-block.position();
            if(previous>=0 && previous!=wanted) {auto formats=layout->formats();for(auto& format:formats) if(format.start>=previous && format.start<=previous+event->preeditString().size()) format.start+=wanted-previous;layout->setPreeditArea(wanted,event->preeditString());layout->setFormats(formats);viewport()->update();}
        }
    }
}
void NativeTaggedTextEdit::changeEvent(QEvent* event) {
    QTextEdit::changeEvent(event);
    if(rich_ && (event->type()==QEvent::PaletteChange || event->type()==QEvent::FontChange || event->type()==QEvent::StyleChange)) {rich_->selectionPalette();rich_->colors();}
}
bool NativeTaggedTextEdit::canInsertFromMimeData(const QMimeData* source) const {
    return (mimeDataHook && mimeDataHook(source,false)) || (rich_->rendersRich() && source && source->hasFormat("application/x-td-field-text")) || QTextEdit::canInsertFromMimeData(source);
}
void NativeTaggedTextEdit::insertFromMimeData(const QMimeData* source) {
    const auto reconcile=qScopeGuard([this] {rich_->normalizeRichDocument();});const QScopedValueRollback defer(rich_->deferObjects,true);
    if(!source) return;
    if(mimeDataHook && mimeDataHook(source,true)) return;
    if(!rich_->enabled && !(rich_->privateMimeReception && source->hasFormat("application/x-td-field-text"))) {
        // Qt's plain fragment insertion can inherit the preceding emoji's
        // ImageObject format. Give new plain text its own format so adjacent
        // paste/IME commits normalize into separate owned emoji objects.
        if(source->hasText()) {
            if(const auto text=source->text();!text.isEmpty()) {
                auto cursor=textCursor();cursor.beginEditBlock();
                cursor.insertText(text,rich_char_format(font(),{}));
                cursor.endEditBlock();setTextCursor(cursor);
            }
        } else QTextEdit::insertFromMimeData(source);
        return;
    }
    const bool plain=rich_->plainPaste || ((QGuiApplication::keyboardModifiers()&Qt::ControlModifier) && (QGuiApplication::keyboardModifiers()&Qt::ShiftModifier));
    auto text=source->text();QVector<NativeRichSpan> spans;
    const bool native=!plain && source->hasFormat("application/x-td-field-text") && source->hasFormat("application/x-td-field-tags");
    if(native) {
        text=QString::fromUtf8(source->data("application/x-td-field-text"));
        QDataStream stream(source->data("application/x-td-field-tags"));stream.setVersion(QDataStream::Qt_5_1);qint32 count=0;stream>>count;
        if(stream.status()==QDataStream::Ok && count>0 && count<=text.size()) for(qint32 i=0;i<count;++i) {
            qint32 offset=0,length=0;QString tags;stream>>offset>>length>>tags;
            if(stream.status()!=QDataStream::Ok || offset<0 || length<=0 || qint64(offset)+length>text.size()) break;
            tags=rich_->privateMimeFormatting ? rich_filtered(tags,false) : QString();if(!tags.isEmpty()) spans.push_back({offset,length,tags});
        }
    }
    if(!native) {
        if(rich_->enabled && !plain && source->hasHtml()) if(auto parsed=native_parse_clipboard_html(source->html(),text)) {
            // Native HTML tags are already decoded input tags;unlike private
            // Telegram MIME,they do not pass through the MIME tag processor.
            text=std::move(parsed->text);for(auto& span:parsed->spans) {
                auto tags=rich_filtered(span.tags,false);if(!tags.isEmpty()) spans.push_back({span.offset,span.length,std::move(tags)});
            }
        }
        text.replace("\r\n","\n");
    }
    if(text.isEmpty()) return;
    QVector<NativeRichSpan> blockRuns;
    for(const auto& span:spans) for(const auto& part:span.tags.split(QChar(92))) if(rich_is_quote(part) || rich_is_pre(part)) {
        if(!blockRuns.empty() && blockRuns.back().tags==part && blockRuns.back().offset+blockRuns.back().length==span.offset) blockRuns.back().length+=span.length;
        else blockRuns.push_back({span.offset,span.length,part});
        break;
    }
    if(!blockRuns.empty()) {
        // A QTextDocumentFragment retains Qt user properties. HTML conversion
        // drops them. Build the native block boundaries in an owned document
        // before inserting the fragment as one undo transaction.
        NativeTaggedTextEdit prepared;prepared.setFont(font());prepared.setFormattingEnabled(true,rich_->notes);
        NativeRichTextState state;state.text=text;state.spans=spans;prepared.setRichState(state);
        for(auto it=blockRuns.crbegin();it!=blockRuns.crend();++it) {
            int first=it->offset,last=std::min(it->offset+it->length,prepared.document()->characterCount()-1);
            if(first<0 || first>=last) continue;
            QTextCursor edit(prepared.document());
            if(first && prepared.document()->characterAt(first-1)!=QChar::ParagraphSeparator) {edit.setPosition(first);edit.insertBlock(rich_block_format(this,{},0),rich_char_format(font(),{}));++first;++last;}
            if(last<prepared.document()->characterCount()-1 && prepared.document()->characterAt(last)!=QChar::ParagraphSeparator) {edit.setPosition(last);edit.insertBlock(rich_block_format(this,{},0),rich_char_format(font(),{}));}
            for(int i=last-1;i>=first;--i) if(prepared.document()->characterAt(i)==QChar::ParagraphSeparator) {edit.setPosition(i);edit.setPosition(i+1,QTextCursor::KeepAnchor);edit.insertText(QString(QChar::LineSeparator),edit.charFormat());}
            edit.setPosition(first);edit.setPosition(last,QTextCursor::KeepAnchor);edit.setBlockFormat(rich_block_format(this,it->tags,++rich_->nextQuoteId));
        }
        auto cursor=textCursor();cursor.beginEditBlock();
        const bool leftBlock=!prepared.document()->firstBlock().blockFormat().property(kRichBlockTag).toString().isEmpty();
        const bool rightBlock=!prepared.document()->lastBlock().blockFormat().property(kRichBlockTag).toString().isEmpty();
        const int first=cursor.selectionStart(),last=cursor.selectionEnd();
        const bool breakLeft=leftBlock && first && document()->characterAt(first-1)!=QChar::ParagraphSeparator;
        const bool breakRight=rightBlock && last<document()->characterCount()-1 && document()->characterAt(last)!=QChar::ParagraphSeparator;
        cursor.removeSelectedText();if(breakLeft) cursor.insertBlock(rich_block_format(this,{},0),rich_char_format(font(),{}));
        const int insertedFrom=cursor.position();cursor.insertFragment(QTextDocumentFragment(prepared.document()));
        // Qt merges the first fragment paragraph into a nonempty destination
        // and keeps that destination block's format. Restore its owned quote/
        // pre properties explicitly; character formats already travel intact.
        for(auto block=prepared.document()->begin();block.isValid();block=block.next()) if(!block.blockFormat().property(kRichBlockTag).toString().isEmpty()) {
            const int position=insertedFrom+block.position();if(position>=document()->characterCount()-1) continue;
            QTextCursor target(document());target.setPosition(position);target.setBlockFormat(block.blockFormat());
        }
        if(breakRight) cursor.insertBlock(rich_block_format(this,{},0),rich_char_format(font(),{}));
        cursor.endEditBlock();cursor.setPosition(std::min(cursor.position(),document()->characterCount()-1));setTextCursor(cursor);ensureCursorVisible();return;
    }
    // PrepareForInsert uses soft newlines outside explicit block boundaries.
    // Preserve the inherited prefix format until the first accepted tag,then
    // clear untagged gaps/tail exactly as native ProcessInsertedTags does.
    for(auto& ch:text) if(ch=='\r' || ch=='\n' || ch==QChar(0xfdd0) || ch==QChar(0xfdd1) || ch==QChar::ParagraphSeparator || ch==QChar::LineSeparator) ch=QChar::LineSeparator;
    auto cursor=textCursor();const int from=cursor.selectionStart();cursor.beginEditBlock();cursor.insertText(text);const int end=cursor.position();int clearFrom=end;
    for(const auto& span:spans) {
        if(qint64(span.offset)+span.length>text.size()) continue;
        const int first=from+span.offset,last=std::min(from+span.offset+span.length,document()->characterCount()-1);
        if(first>=last) continue;
        if(clearFrom<first) {QTextCursor gap(document());gap.setPosition(clearFrom);gap.setPosition(first,QTextCursor::KeepAnchor);gap.setCharFormat(rich_char_format(font(),{}));}
        QTextCursor range(document());range.setPosition(first);range.setPosition(last,QTextCursor::KeepAnchor);range.setCharFormat(rich_char_format(font(),span.tags));clearFrom=last;
    }
    if(clearFrom<end) {QTextCursor gap(document());gap.setPosition(clearFrom);gap.setPosition(end,QTextCursor::KeepAnchor);gap.setCharFormat(rich_char_format(font(),{}));}
    cursor.setCharFormat(rich_char_format(font(),{}));cursor.endEditBlock();cursor.setPosition(std::min(end,document()->characterCount()-1));setTextCursor(cursor);ensureCursorVisible();
}
QMimeData* NativeTaggedTextEdit::createMimeDataFromSelection() const {
    const auto state=selectedRichState();auto* data=new QMimeData;data->setText(state.text);
    if(rich_->rendersRich() && !state.spans.empty()) {
        QByteArray bytes;QDataStream stream(&bytes,QIODevice::WriteOnly);stream.setVersion(QDataStream::Qt_5_1);stream<<qint32(state.spans.size());
        for(const auto& span:state.spans) stream<<qint32(span.offset)<<qint32(span.length)<<span.tags;
        data->setData("application/x-td-field-text",state.text.toUtf8());data->setData("application/x-td-field-tags",bytes);
    }
    return data;
}
void NativeTaggedTextEdit::paintEvent(QPaintEvent* event) {
    rich_->languageHits.clear();
    if(rich_->rendersRich()) {
        QPainter painter(viewport());painter.setRenderHint(QPainter::Antialiasing);
        const int sx=-horizontalScrollBar()->value(),sy=-verticalScrollBar()->value();
        for(auto block=document()->begin();block.isValid();block=block.next()) {
            const auto tag=block.blockFormat().property(kRichBlockTag).toString();const bool pre=rich_is_pre(tag);if(!pre && !rich_is_quote(tag)) continue;
            const auto rect=document()->documentLayout()->blockBoundingRect(block).toRect();
            // ExtendForPaint with native10/2/20-or4/2 padding,pre header20,
            // extra pre verticalSkip4. The colored bar is a separately clipped
            // rounded fill,as in the source QuotePaintCache.
            QRect target=rect.marginsAdded(QMargins(10,pre?22:2,pre?4:20,pre&&!rich_->messageDisplay()?6:2)).translated(10+sx,sy);
            if(!target.intersects(event->rect())) continue;
            QColor ink=pre?(rich_->messageDisplay()&&rich_->monoColor.isValid()?rich_->monoColor:native_theme_color("msgInMonoFg",QColor("#4e7396"))):rich_->quoteColor.isValid()?rich_->quoteColor:native_theme_color("msgInReplyBarColor",QColor("#4fa3dd"));
            QColor bg=ink;bg.setAlpha(int(.12*255));QColor bar=ink;bar.setAlpha(int(.9*255));QColor header=ink;header.setAlpha(int(.3*255));
            if(pre && design::is_dark_theme()) bg=QColor(0,0,0,192);
            painter.save();painter.setPen(Qt::NoPen);
            if(pre) { painter.setClipRect(QRect(target.x()+3,target.y(),target.width()-3,20));painter.setBrush(header);painter.drawRoundedRect(target,5,5); }
            painter.setClipRect(QRect(target.x(),target.y(),3,target.height()));painter.setBrush(bar);painter.drawRoundedRect(QRect(target.x(),target.y(),13,target.height()),5,5);
            painter.setClipRect(QRect(target.x()+3,target.y()+(pre?20:0),target.width()-3,target.height()-(pre?20:0)));painter.setBrush(bg);painter.drawRoundedRect(target,5,5);painter.restore();
            QColor icon=pre?QColor(ink.red(),ink.green(),ink.blue(),int(.6*255)):ink;
            desktop_assets::application_grayscale_icon(pre?":/controls/composer_copy":":/controls/composer_quote",icon).paint(&painter,QRect(target.right()-19,target.y()+(pre?2:4),16,pre?16:12));
            if(!pre && rich_->quoteObjects && (tag==">^" || rect.height()>int(3.8*QFontMetrics(font()).height()))) {
                const QRect arrow(target.right()+1-18,target.bottom()+1-12,12,8);auto image=desktop_assets::application_grayscale_icon(":/controls/composer_quote_expand",ink);
                if(tag==">^") image.paint(&painter,arrow);else {painter.save();painter.translate(arrow.x(),arrow.y()+arrow.height());painter.scale(1,-1);image.paint(&painter,QRect(QPoint(),arrow.size()));painter.restore();}
            }
            if(pre) {
                auto mono=font();mono.setFamily(rich_monospace_family());painter.setFont(mono);painter.setPen(ink);auto language=tag.mid(rich_pre().size());if(language.isEmpty()&&rich_->messageDisplay())language=property("nativeRichMessageCodeCopyLabel").toString();painter.drawText(target.topLeft()+QPoint(10,2+QFontMetrics(mono).ascent()),language);
                rich_->languageHits.push_back({QRect(target.x()+3,target.y(),target.width()-3,20),block.position()});
            }
        }
    }
    QTextEdit::paintEvent(event);
    rich_->paintSpoilers(event);
}
void NativeTaggedTextEdit::mousePressEvent(QMouseEvent* event) {
    rich_->pressedLanguage=-1;rich_->pressedQuote=-1;
    if(event->button()==Qt::LeftButton) {const int quote=rich_->quoteHit(event->pos());if(quote>=0) {rich_->pressedQuote=quote;rich_->pressedQuoteRevision=richRevision();event->accept();return;}}
    if(event->button()==Qt::LeftButton && (rich_->allowed(NativeFormattingAction::CodeLanguage)||(rich_->messageDisplay()&&rich_->displayValid()))) for(const auto& hit:rich_->languageHits) if(hit.rect.contains(event->pos())) { rich_->pressedLanguage=hit.position;rich_->pressedLanguageRevision=richRevision();event->accept();return; }
    QTextEdit::mousePressEvent(event);
}
void NativeTaggedTextEdit::mouseReleaseEvent(QMouseEvent* event) {
    const int quote=std::exchange(rich_->pressedQuote,-1);if(quote>=0) {event->accept();if(event->button()==Qt::LeftButton && rich_->pressedQuoteRevision==richRevision() && rich_->quoteHit(event->pos())==quote) toggleQuoteCollapsed(quote);return;}
    const int pressed=std::exchange(rich_->pressedLanguage,-1);
    if(pressed>=0) {
        event->accept();
        if(event->button()==Qt::LeftButton && rich_->pressedLanguageRevision==richRevision()) {
            for(const auto& hit:rich_->languageHits) if(hit.position==pressed&&hit.rect.contains(event->pos())) {
                if(rich_->messageDisplay()&&rich_->displayValid()) {const auto block=document()->findBlock(pressed);QApplication::clipboard()->setText(richStateForDocumentRange(block.position(),block.position()+block.length()-1).text);return;}
                if(rich_->allowed(NativeFormattingAction::CodeLanguage)) {formattingEditRequested(NativeFormattingAction::CodeLanguage,pressed,pressed);return;}
            }
        }
        return;
    }
    QTextEdit::mouseReleaseEvent(event);
}
void NativeTaggedTextEdit::mouseMoveEvent(QMouseEvent* event) {
    bool over=false;if(rich_->allowed(NativeFormattingAction::CodeLanguage)||(rich_->messageDisplay()&&rich_->displayValid())) for(const auto& hit:rich_->languageHits) over|=hit.rect.contains(event->pos()) && (rich_->pressedLanguage<0 || rich_->pressedLanguage==hit.position);
    over|=rich_->quoteHit(event->pos())>=0;viewport()->setCursor(over?Qt::PointingHandCursor:Qt::IBeamCursor);
    if(rich_->pressedQuote>=0) event->accept();else if(rich_->pressedLanguage>=0) event->accept();else QTextEdit::mouseMoveEvent(event);
}
void NativeTaggedTextEdit::leaveEvent(QEvent* event) {viewport()->setCursor(Qt::IBeamCursor);QTextEdit::leaveEvent(event);}

ComposerField::ComposerField(QWidget* parent) : NativeTaggedTextEdit(parent) {
    setQuoteObjectsEnabled(true);
    setAcceptDrops(true);
    setFrameShape(QFrame::NoFrame);
    setTabChangesFocus(true);
    setLineWrapMode(NativeTaggedTextEdit::WidgetWidth);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAccessibleName(tr("Message"));
    document()->setDocumentMargin(0.);
    connect(this, &NativeTaggedTextEdit::textChanged, this, [this] {
        updateHeight();
        const auto value = text();
        emit textChanged(value);
        if (!programmatic_depth_) emit textEdited(value);
    });
    connect(document()->documentLayout(),
            &QAbstractTextDocumentLayout::documentSizeChanged,
            this, [this] { updateHeight(); });
    updateHeight();
}

QString ComposerField::text() const { return richState().text; }

void ComposerField::setSendOnEnter(bool enabled) { send_on_enter_ = enabled; }

void ComposerField::setText(const QString& value) {
    const QScopedValueRollback guard(programmatic_depth_, programmatic_depth_ + 1);
    preedit_active_ = false;
    setPlainText(value);
    moveCursor(QTextCursor::End);
    updateHeight();
}

void ComposerField::setRichState(const NativeRichTextState& state) {
    const QScopedValueRollback guard(programmatic_depth_, programmatic_depth_ + 1);
    preedit_active_ = false; NativeTaggedTextEdit::setRichState(state); updateHeight();
}
void ComposerField::insert(const QString& value) { insertPlainText(value); }
void ComposerField::clear() { setText(QString()); }

void ComposerField::setHeightRange(int minimum, int maximum) {
    minimum_height_ = std::max(1, minimum);
    maximum_height_ = std::max(minimum_height_, maximum);
    updateHeight();
}

bool ComposerField::canInsertFromMimeData(const QMimeData* source) const {
    return NativeTaggedTextEdit::canInsertFromMimeData(source);
}
void ComposerField::insertFromMimeData(const QMimeData* source) {
    NativeTaggedTextEdit::insertFromMimeData(source);
}
QSize ComposerField::sizeHint() const { return QSize(240, height()); }
QSize ComposerField::minimumSizeHint() const { return QSize(40, minimum_height_); }

void ComposerField::updateHeight() {
    if (sizing_) return;
    const QScopedValueRollback guard(sizing_, true);
    // QTextEdit's document height includes native quote/pre block margins.
    const qreal textHeight = document()->documentLayout()->documentSize().height();
    // QStyleSheetStyle includes its border/padding in QFrame's reported
    // frameWidth and contentsMargins. Adding both double-counts that space
    // (and frameWidth may reflect the larger horizontal padding). The actual
    // viewport inset measures the vertical chrome once for every Qt style.
    const int chrome = std::max(0, height() - viewport()->height())
        + int(std::ceil(document()->documentMargin() * 2.));
    const int next = std::clamp(int(std::ceil(textHeight)) + chrome,
                                minimum_height_, maximum_height_);
    if (minimumHeight() != next || maximumHeight() != next) {
        setFixedHeight(next);
        updateGeometry();
        emit heightChanged(next);
    }
}

void ComposerField::keyPressEvent(QKeyEvent* event) {
    if (!preedit_active_) {
        const auto key = event->key();
        const auto modifiers = event->modifiers();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            // Pinned InputField::ShouldSubmit: Control and Meta both count
            // as ctrl, Ctrl+Shift always submits, and Alt is not a veto.
            const bool shift = modifiers.testFlag(Qt::ShiftModifier);
            const bool ctrl = modifiers.testFlag(Qt::ControlModifier)
                || modifiers.testFlag(Qt::MetaModifier);
            const bool submit = (ctrl && shift) || (ctrl && (!send_on_enter_ || submit_both_))
                || (!ctrl && !shift && send_on_enter_);
            if (submit) {
                event->accept();
                emit returnPressed();
                return;
            }
            // Match InputField::keyPressEventInner's non-submit delegation:
            // strip Control for ctrl+Enter, otherwise Shift for Shift+Enter,
            // let the native editor insert its paragraph, then restore flags.
            auto delegated = modifiers;
            if (ctrl) delegated &= ~Qt::ControlModifier;
            else if (shift) delegated &= ~Qt::ShiftModifier;
            event->setModifiers(delegated);
            NativeTaggedTextEdit::keyPressEvent(event);
            event->setModifiers(modifiers);
            return;
        }
        if (key == Qt::Key_Escape) {
            event->accept();
            emit escapePressed();
            return;
        }
        if (key == Qt::Key_Up && modifiers == Qt::NoModifier && toPlainText().isEmpty()) {
            event->accept();
            emit editLastRequested();
            return;
        }
    }
    NativeTaggedTextEdit::keyPressEvent(event);
}

void ComposerField::resizeEvent(QResizeEvent* event) {
    NativeTaggedTextEdit::resizeEvent(event);
    updateHeight();
}

void ComposerField::changeEvent(QEvent* event) {
    NativeTaggedTextEdit::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        updateHeight();
        // Stylesheets can finish laying out the scroll-area viewport after
        // delivering the style change. Reconcile against those final insets.
        QTimer::singleShot(0, this, [this] { updateHeight(); });
    }
}

void ComposerField::inputMethodEvent(QInputMethodEvent* event) {
    preedit_active_ = !event->preeditString().isEmpty();
    NativeTaggedTextEdit::inputMethodEvent(event);
}

DesktopModalHost::DesktopModalHost(QWidget* window,QWidget* body)
    : QWidget(window), window_(window), body_override_(body) {
    if(body) body_=body;
    else if (auto* main=qobject_cast<QMainWindow*>(window)) body_=main->centralWidget();
    else body_=window;
    setObjectName("desktopModalHost");
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::StrongFocus);
    dimmer_ = new LayerDimmer(this);
    dimmer_->hide();
    hide();
    if(body && body!=window) setGeometry(body->geometry());
    else if (auto* main=qobject_cast<QMainWindow*>(window)) setGeometry(clientBodyRect(main));
    else if(window) setGeometry(window->rect());
    qApp->installEventFilter(this);
}

DesktopModalHost::~DesktopModalHost() {
    shutdown();
}

void DesktopModalHost::shutdown() {
    if (shutting_down_) return;
    shutting_down_ = true;
    qApp->removeEventFilter(this);
    // QWidget destroys its children after our members have been destroyed.
    // Detach callbacks now so child destruction cannot inspect a dead stack.
    // A finished dialog may still be waiting for DeferredDelete and no
    // longer belongs to sheets_. Cover all children, not just active sheets.
    const auto dialogs = findChildren<QDialog*>(QString(), Qt::FindDirectChildrenOnly);
    for (auto* dialog : dialogs) disconnect(dialog, nullptr, this, nullptr);
    sheets_.clear();
    original_focus_.clear();
    body_.clear();
    body_override_.clear();
    window_.clear();
}

QDialog* DesktopModalHost::activeDialog() const {
    return sheets_.isEmpty() ? nullptr : sheets_.back().dialog.data();
}

bool DesktopModalHost::containsDialog(const QDialog* dialog) const {
    return std::any_of(sheets_.cbegin(), sheets_.cend(), [dialog](const Sheet& sheet) {
        return sheet.identity == dialog;
    });
}

int DesktopModalHost::depth() const { return int(sheets_.size()); }

void DesktopModalHost::syncGeometry() {
    if (!window_ || syncing_geometry_ || shutting_down_) return;
    const QScopedValueRollback guard(syncing_geometry_, true);
    // Let QLayout apply its own menu-widget/caption reservation. Calling its
    // setGeometry(contentsRect()) directly bypasses that reservation and can
    // move the central body underneath a 24px custom caption.
    if (auto* layout = window_->layout()) layout->activate();
    if(body_override_) body_=body_override_;
    else if(auto* main=qobject_cast<QMainWindow*>(window_.data())) body_=main->centralWidget();
    else body_=window_;
    setGeometry(body_ && body_!=window_ ? body_->geometry() : window_->rect());
    layoutActive();
}

void DesktopModalHost::present(QDialog* dialog, int topMargin, bool allowOverflow) {
    if (!dialog) return;
    dialog->ensurePolished();
    const auto preferred = dialog->testAttribute(Qt::WA_Resized)
        ? dialog->size() : dialog->sizeHint().expandedTo(dialog->minimumSize());
    present(dialog, preferred, topMargin, allowOverflow);
}

void DesktopModalHost::present(QDialog* dialog, QSize preferredSize,
                               int topMargin, bool allowOverflow) {
    if (!dialog || shutting_down_) return;
    if (dialog == activeDialog()) {
        auto& sheet = sheets_.back();
        sheet.preferred = preferredSize.expandedTo(QSize(1, 1));
        sheet.top_margin = topMargin;
        sheet.allow_overflow = allowOverflow;
        layoutActive();
        return;
    }
    // A sheet already below another sheet retains its original stack position.
    if (containsDialog(dialog)) return;
    const bool deleteOnClose = dialog->testAttribute(Qt::WA_DeleteOnClose);
    const QScopedValueRollback guard(changing_, true);
    if (sheets_.isEmpty()) original_focus_ = QApplication::focusWidget();
    else {
        sheets_.back().focus = QApplication::focusWidget();
        // Keep the previous sheet visible below the dimmer, as native layered boxes do.
    }
    dialog->hide();
    dialog->setModal(false);
    dialog->setWindowModality(Qt::NonModal);
    dialog->setParent(this, Qt::Widget);
    dialog->setAttribute(Qt::WA_DeleteOnClose, deleteOnClose);
    dialog->setAttribute(Qt::WA_StyledBackground);
    if(!isLayerBackdrop(dialog) && !dialog->graphicsEffect()) {
        // The effect applies rounding once to the full subtree. An already
        // rounded QSS surface would multiply edge alpha a second time.
        dialog->setStyleSheet(flatSheetStyle(dialog));
        dialog->setGraphicsEffect(new RoundedSheetEffect(dialog));
        dialog->setProperty("nativeSheetAlphaCorners",true);
    }
    // Fixed reference dimensions become a preference; small windows can still
    // shrink the sheet unless the caller explicitly requests clipped overflow.
    dialog->setMinimumSize(0, 0);
    dialog->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    if (dialog->layout()) dialog->layout()->setSizeConstraint(QLayout::SetNoConstraint);
    sheets_.push_back({dialog, dialog, {}, preferredSize.expandedTo(QSize(1, 1)),
                       topMargin, allowOverflow, deleteOnClose});
    connect(dialog, &QDialog::finished, this, [this, dialog] { removeDialog(dialog); });
    connect(dialog, &QObject::destroyed, this, [this, dialog] { removeDialog(dialog); });
    syncGeometry();
    show();
    raise();
    layoutActive();
    dialog->show();
    dialog->raise();
    focusActive();
    emit depthChanged(depth());
}

int DesktopModalHost::exec(QDialog* dialog, int topMargin, bool allowOverflow) {
    if (!dialog) return QDialog::Rejected;
    QEventLoop loop;
    int result = QDialog::Rejected;
    const auto done = connect(dialog, &QDialog::finished, &loop, [&](int code) {
        result = code;
        loop.quit();
    });
    const auto destroyed = connect(dialog, &QObject::destroyed, &loop, [&] { loop.quit(); });
    present(dialog, topMargin, allowOverflow);
    if (containsDialog(dialog)) loop.exec(QEventLoop::DialogExec);
    disconnect(done);
    disconnect(destroyed);
    return result;
}

void DesktopModalHost::dismissTop() {
    if (auto* dialog = activeDialog()) dialog->reject();
}

void DesktopModalHost::dismissAll() {
    while (!sheets_.isEmpty()) {
        const auto count = sheets_.size();
        dismissTop();
        if (sheets_.size() >= count) break;
    }
}

void DesktopModalHost::removeDialog(QDialog* dialog) {
    const auto found = std::find_if(sheets_.begin(), sheets_.end(),
        [dialog](const Sheet& sheet) { return sheet.identity == dialog; });
    if (found == sheets_.end()) return;
    const bool wasTop = found == sheets_.end() - 1;
    const QPointer<QDialog> liveDialog = found->dialog;
    const bool deleteOnClose = found->delete_on_close;
    const QScopedValueRollback guard(changing_, true);
    sheets_.erase(found);
    if (liveDialog) {
        // Disconnect even when DeferredDelete has not run yet. Otherwise
        // QWidget's child teardown can call back after sheets_ is destroyed.
        disconnect(liveDialog, nullptr, this, nullptr);
        liveDialog->hide();
        // Child QDialog::accept()/done() is not a reliable QWidget::close()
        // path. Preserve the caller's explicit ownership choice ourselves.
        // Stack-local exec dialogs never opt into WA_DeleteOnClose.
        if (deleteOnClose) liveDialog->deleteLater();
    }
    if (sheets_.isEmpty()) {
        hide();
        if (original_focus_ && original_focus_->isVisible() && original_focus_->isEnabled())
            original_focus_->setFocus(Qt::OtherFocusReason);
        original_focus_.clear();
    } else if (wasTop) {
        layoutActive();
        if (auto* next = activeDialog()) {
            next->show();
            next->raise();
            focusActive();
        }
    }
    emit depthChanged(depth());
}

void DesktopModalHost::layoutActive() {
    if (sheets_.isEmpty() || !activeDialog()) return;
    const QScopedValueRollback guard(laying_out_, true);
    dimmer_->setGeometry(rect());
    for (const auto& item : sheets_) {
        if (isLayerBackdrop(item.dialog)) {
            item.dialog->setGeometry(rect());
            item.dialog->clearMask();
            item.dialog->show();
        }
    }
    if (isLayerBackdrop(activeDialog())) {
        dimmer_->hide();
        activeDialog()->raise();
        return;
    }
    dimmer_->show();
    dimmer_->raise();
    // Resize both visible underlays and the active sheet on host resize.
    for (const auto& sheet : sheets_) {
        auto* dialog=sheet.dialog.data();
        if(!dialog || isLayerBackdrop(dialog)) continue;
        // Pinned lib_ui layers.style defaultBox margin:10px vertically.
        const int margin=10;
        auto* responsive=dynamic_cast<NativeResponsiveDialog*>(dialog);
        QSize size=responsive ? responsive->nativeSizeForParent(this->size()) : sheet.preferred;
        if(!responsive && !sheet.allow_overflow) {
            const int available=sheet.top_margin>=0 ? height()-sheet.top_margin-margin : height()-2*margin;
            size=size.boundedTo(QSize(std::max(1,width()-2*margin),std::max(1,available)));
        }
        const int x=(width()-size.width())/2;
        const int y=sheet.top_margin>=0 ? sheet.top_margin : (height()-size.height())/2;
        dialog->setGeometry(x,y,size.width(),size.height());
        if(dialog->objectName()==QLatin1String("loginModal") || dialog->property("nativeSheetAlphaCorners").toBool()) dialog->clearMask();
        else {
            const auto outline=nativeSheetOutline(QRectF(dialog->rect()),dialog->property("nativeSheetFlushBottom").toBool());
            dialog->setMask(QRegion(outline.toFillPolygon().toPolygon()));
        }
    }
    activeDialog()->raise();
}

bool DesktopModalHost::belongsToActive(const QWidget* widget) const {
    const auto* dialog = activeDialog();
    // Existing sheet actions create QMenu(thisMainWindow). The parent is not
    // the sheet, but Qt's active popup owns its temporary input grab. Root
    // menus are closed by the controller before a sheet is presented.
    const auto* popup = QApplication::activePopupWidget();
    if (widget && popup && (widget == popup || popup->isAncestorOf(widget))) return true;
    for (auto* item = widget; item; item = item->parentWidget()) {
        if (item == dialog) return true;
        // Field selectors live in the outer layer, beside their sheet. Allow
        // only a visible, currently valid selector anchored to this active
        // dialog; a backdrop/composer or an older sheet cannot use this path.
        if (const auto* panel=qobject_cast<const NativeEmojiPanel*>(item);panel&&panel->belongsToFieldOwner(dialog)) return true;
    }
    return false;
}

void DesktopModalHost::focusActive(bool backward) {
    if (!activeDialog()) return;
    const auto previous = sheets_.back().focus;
    if (previous && belongsToActive(previous) && previous->isVisible()
        && previous->isEnabled()) {
        previous->setFocus(Qt::OtherFocusReason);
        return;
    }
    advanceFocus(backward);
}

void DesktopModalHost::advanceFocus(bool backward) {
    auto* dialog = activeDialog();
    if (!dialog) return;
    QWidget* start = QApplication::focusWidget();
    if (!start || !belongsToActive(start)) start = dialog;
    QWidget* candidate = start;
    do {
        candidate = backward ? candidate->previousInFocusChain() : candidate->nextInFocusChain();
        if (belongsToActive(candidate) && candidate->isVisibleTo(dialog)
            && candidate->isEnabled() && (candidate->focusPolicy() & Qt::TabFocus)) {
            candidate->setFocus(backward ? Qt::BacktabFocusReason : Qt::TabFocusReason);
            return;
        }
    } while (candidate && candidate != start);
    dialog->setFocus(Qt::OtherFocusReason);
}

bool DesktopModalHost::eventFilter(QObject* watched, QEvent* event) {
    if (shutting_down_) return false;
    if (watched == window_ && event->type() == QEvent::Destroy) {
        shutdown();
        return false;
    }
    if ((event->type() == QEvent::Resize || event->type() == QEvent::Move
            || event->type() == QEvent::LayoutRequest)
        && window_ && (watched == window_ || watched == body_)) {
        syncGeometry();
    }
    if (sheets_.isEmpty() || changing_) return QWidget::eventFilter(watched, event);
    if (!laying_out_ && event->type() == QEvent::Resize) {
        // Multi-step forms can resize themselves after presentation. Retain
        // that new preference, while host-driven shrink/reflow never replaces
        // the original size needed when the main window grows again.
        for (auto& sheet : sheets_) {
            if (watched == sheet.dialog) {
                sheet.preferred = static_cast<QResizeEvent*>(event)->size();
                if (sheet.dialog == activeDialog()) layoutActive();
                break;
            }
        }
    }
    auto* widget = qobject_cast<QWidget*>(watched);
    const bool ourWindow = widget && window_
        && widget->window() == window_;
    if (event->type() == QEvent::ShortcutOverride && ourWindow) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Q && key->modifiers() == Qt::ControlModifier) {
            const QKeySequence quitKey(QKeyCombination(Qt::ControlModifier, Qt::Key_Q));
            for (auto* action : window_->actions()) {
                if (action->isEnabled() && action->property("allowedDuringClientModal").toBool()
                    && action->shortcuts().contains(quitKey))
                    return QWidget::eventFilter(watched, event);
            }
        }
        // Accepting keeps QShortcut matching in the main window from running;
        // the subsequent key press still reaches the focused native control.
        event->accept();
        return true;
    }
    if (event->type() == QEvent::KeyPress && ourWindow) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape && !QApplication::activePopupWidget()) {
            // Active controls own their local Escape action first. An ignored
            // key then reaches QDialog::keyPressEvent and rejects that sheet;
            // login backdrops keep their existing page-back handler.
            if (belongsToActive(widget)) return false;
            dismissTop();
            return true;
        }
        if ((key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab)
            && !(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier))
            && !QApplication::activePopupWidget()) {
            const bool backwards=key->key()==Qt::Key_Backtab || (key->modifiers()&Qt::ShiftModifier);
            // Source EditNameBox explicitly cycles its two fields. Resolve an
            // opt-in name only inside the active sheet, never through raw pointers.
            if(widget && belongsToActive(widget)) {
                auto targetName=widget->property(backwards ? "nativeTabPreviousTarget" : "nativeTabNextTarget").toString();
                if(targetName.isEmpty()) targetName=widget->property("nativeTabCycleTarget").toString();
                if(!targetName.isEmpty()) if(auto* active=activeDialog()) {
                    auto* target=active->findChild<QWidget*>(targetName);
                    if(!target) for(auto* candidate:active->findChildren<QWidget*>()) if(candidate->property("nativeTabFocusKey").toString()==targetName) { target=candidate; break; }
                    if(target && target->isVisible() && target->isEnabled() && belongsToActive(target)) {
                        target->setFocus(backwards ? Qt::BacktabFocusReason : Qt::TabFocusReason); return true;
                    }
                }
            }
            advanceFocus(backwards);
            return true;
        }
        if (!belongsToActive(widget)) return true;
    }
    if (event->type() == QEvent::FocusIn && ourWindow && !belongsToActive(widget)) {
        QTimer::singleShot(0, this, [this] {
            if (!sheets_.isEmpty() && !changing_
                && !belongsToActive(QApplication::focusWidget())) focusActive();
        });
    }
    // Also prevent a click delivered to an underlying widget programmatically
    // through native routing from bypassing the full-client overlay.
    const auto* body = body_.data();
    const bool inBody = widget && (widget == this || isAncestorOf(widget)
        || (body && (widget == body || body->isAncestorOf(widget))));
    if (ourWindow && inBody && widget != this && widget != dimmer_ && !belongsToActive(widget)
        && (event->type() == QEvent::MouseButtonPress
            || event->type() == QEvent::MouseButtonRelease
            || event->type() == QEvent::MouseButtonDblClick
            || event->type() == QEvent::Wheel)) return true;
    return QWidget::eventFilter(watched, event);
}

void DesktopModalHost::paintEvent(QPaintEvent*) {
    // Dim in a child stacked above any full-client backdrop and below the
    // active sheet; painting here would darken only the backdrop's parent.
}

void DesktopModalHost::mousePressEvent(QMouseEvent* event) {
    event->accept();
    // An unhandled press on a label can propagate here from inside the sheet.
    if (event->button() == Qt::LeftButton && activeDialog()
        && !activeDialog()->property("nativeBlockImplicitDismiss").toBool()
        && !activeDialog()->property("nativeBlockBackdropDismiss").toBool()
        && !activeDialog()->geometry().contains(event->position().toPoint())) dismissTop();
}

void DesktopModalHost::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    layoutActive();
}

namespace {
QFont boostFont(int pixels, bool bold = false) {
    QFont font("Open Sans");
    font.setPixelSize(pixels);
    font.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    return font;
}
QLinearGradient boostGradient(const QRectF &rect) {
    QLinearGradient gradient(rect.topLeft(), rect.topRight());
    gradient.setColorAt(0, native_theme_color("premiumButtonBg1", QColor("#55a5ff")));
    gradient.setColorAt(.6, native_theme_color("premiumButtonBg2", QColor("#aa66ff")));
    gradient.setColorAt(1, native_theme_color("premiumButtonBg3", QColor("#d56be8")));
    return gradient;
}
class BoostScrollArea final : public QScrollArea {
  public:
    explicit BoostScrollArea(QWidget *parent = nullptr) : QScrollArea(parent) {
        setObjectName("boostScroll");
        setFrameShape(QFrame::NoFrame);
        setWidgetResizable(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        overlay_ = new QScrollBar(Qt::Vertical, this);
        overlay_->setObjectName("boostOverlayScrollBar");
        overlay_->setAccessibleName("Scroll boost features");
        overlay_->setFocusPolicy(Qt::NoFocus);
        refreshColors();
        overlay_->hide();
        hide_timer_ = new QTimer(this);
        hide_timer_->setObjectName("boostScrollHideTimer");
        hide_timer_->setSingleShot(true);
        hide_timer_->setInterval(1500);
        QObject::connect(hide_timer_, &QTimer::timeout, this, [this] { updateOverlay(); });
        QObject::connect(overlay_, &QScrollBar::sliderPressed, this, [this] {
            hide_timer_->stop();
            updateOverlay();
        });
        QObject::connect(overlay_, &QScrollBar::sliderReleased, this, [this] {
            hide_timer_->start();
            updateOverlay();
        });
        QObject::connect(verticalScrollBar(), &QScrollBar::rangeChanged, this,
                         [this](int, int) { updateOverlay(); });
        QObject::connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
            {
                const QSignalBlocker block(overlay_);
                overlay_->setValue(value);
            }
            hide_timer_->start();
            updateOverlay();
        });
        QObject::connect(overlay_, &QScrollBar::valueChanged, verticalScrollBar(), &QScrollBar::setValue);
    }
    void setSolidBoxScroll() {
        solid_box_ = true;
        refreshColors();
        updateOverlay();
    }

  protected:
    void resizeEvent(QResizeEvent *event) override {
        QScrollArea::resizeEvent(event);
        updateOverlay();
    }
    void enterEvent(QEnterEvent *event) override {
        QScrollArea::enterEvent(event);
        hovered_ = true;
        updateOverlay();
    }
    void changeEvent(QEvent *event) override {
        QScrollArea::changeEvent(event);
        if (overlay_ && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange))
            refreshColors();
    }
    void leaveEvent(QEvent *event) override {
        QScrollArea::leaveEvent(event);
        hovered_ = false;
        hide_timer_->start();
    }

  private:
    void refreshColors() {
        const auto rgb = design::is_dark_theme() ? QStringLiteral("255,255,255") : QStringLiteral("0,0,0");
        if (solid_box_) {
            const auto css = [](QColor value) {
                return QString("rgba(%1,%2,%3,%4)")
                    .arg(value.red())
                    .arg(value.green())
                    .arg(value.blue())
                    .arg(value.alpha());
            };
            const auto style =
                QString(
                    "QScrollBar:vertical {background:%1;border:none;width:14px;margin:6px 5px;} "
                    "QScrollBar:vertical:hover {background:%2;} QScrollBar::handle:vertical "
                    "{background:%3;border-radius:2px;min-height:20px;} QScrollBar::handle:vertical:hover "
                    "{background:%4;} QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical "
                    "{height:0;} QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical "
                    "{background:transparent;}")
                    .arg(css(native_theme_color("scrollBg", QColor(0, 0, 0, 26))),
                         css(native_theme_color("scrollBgOver", QColor(0, 0, 0, 44))),
                         css(native_theme_color("scrollBarBg", QColor(0, 0, 0, 83))),
                         css(native_theme_color("scrollBarBgOver", QColor(0, 0, 0, 122))));
            if (overlay_->styleSheet() != style)
                overlay_->setStyleSheet(style);
            return;
        }
        const auto style =
            QString("QScrollBar:vertical {background:rgba(%1,26);border:none;width:6px;margin:0;} "
                    "QScrollBar:vertical:hover {background:rgba(%1,44);} QScrollBar::handle:vertical "
                    "{background:rgba(%1,83);border-radius:3px;min-height:28px;} "
                    "QScrollBar::handle:vertical:hover {background:rgba(%1,122);} "
                    "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical {height:0;} "
                    "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical {background:transparent;}")
                .arg(rgb);
        if (overlay_->styleSheet() != style)
            overlay_->setStyleSheet(style);
    }
    void updateOverlay() {
        if (!overlay_)
            return;
        {
            const QSignalBlocker block(overlay_);
            overlay_->setRange(verticalScrollBar()->minimum(), verticalScrollBar()->maximum());
            overlay_->setPageStep(verticalScrollBar()->pageStep());
            overlay_->setSingleStep(verticalScrollBar()->singleStep());
            overlay_->setValue(verticalScrollBar()->value());
        }
        overlay_->setGeometry(width() - (solid_box_ ? 14 : 6), 0, solid_box_ ? 14 : 6, height());
        overlay_->raise();
        overlay_->setVisible(overlay_->maximum() > overlay_->minimum() &&
                             (solid_box_ || hovered_ || hide_timer_->isActive() || overlay_->isSliderDown()));
    }
    QScrollBar *overlay_ = nullptr;
    QTimer *hide_timer_ = nullptr;
    bool hovered_ = false, solid_box_ = false;
};

QLinearGradient boostLimitGradient(const QRectF &rect) {
    auto gradient = boostGradient(rect);
    gradient.setStops({{0, native_theme_color("premiumButtonBg1", QColor("#55a5ff"))},
                       {.25, native_theme_color("premiumButtonBg1", QColor("#55a5ff"))},
                       {.85, native_theme_color("premiumButtonBg2", QColor("#aa66ff"))},
                       {1, native_theme_color("premiumButtonBg3", QColor("#d56be8"))}});
    return gradient;
}
QLinearGradient boostBadgeGradient(const QRectF &rect) {
    QLinearGradient gradient(rect.topLeft(), rect.topRight());
    gradient.setColorAt(0, native_theme_color("premiumButtonBg1", QColor("#55a5ff")));
    gradient.setColorAt(1, native_theme_color("premiumButtonBg2", QColor("#aa66ff")));
    return gradient;
}
class BoostCaption final : public QWidget {
  public:
    explicit BoostCaption(bool centered, QWidget *parent = nullptr) : QWidget(parent), centered_(centered) {
        setFixedHeight(24);
    }
    void setOpacity(qreal value) { opacity_ = value; update(); }
    void setCaption(QString text, int mine) {
        text_ = std::move(text);
        mine_ = mine;
        setAccessibleName(text_);
        setToolTip(text_);
        update();
    }

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setOpacity(opacity_);
        p.setRenderHint(QPainter::Antialiasing);
        p.setFont(boostFont(17, true));
        const auto full = mine_ > 1 ? "x" + QString::number(mine_) : QString();
        const int badge = full.isEmpty() ? 0 : QFontMetrics(boostFont(13, true)).horizontalAdvance(full) + 8;
        const auto shown =
            p.fontMetrics().elidedText(text_, Qt::ElideRight, std::max(1, width() - badge - (badge ? 6 : 0)));
        const int textWidth = p.fontMetrics().horizontalAdvance(shown);
        const int left = centered_ ? std::max(0, (width() - textWidth - badge - (badge ? 6 : 0)) / 2) : 0;
        p.setPen(native_theme_color("windowBoldFg", Qt::black));
        p.drawText(QRect(left, 0, textWidth, 24), Qt::AlignVCenter, shown);
        if (badge) {
            const QRect pill(left + textWidth + 6, 2, badge, 20);
            p.setPen(Qt::NoPen);
            p.setBrush(boostBadgeGradient(pill));
            p.drawRoundedRect(pill, 10, 10);
            p.setFont(boostFont(13, true));
            p.setPen(Qt::white);
            p.drawText(pill, Qt::AlignCenter, full);
        }
    }

  private:
    QString text_;
    int mine_ = 0;
    bool centered_;
    qreal opacity_ = 1.;
};
class BoostHeader final : public QWidget {
  public:
    explicit BoostHeader(QWidget* parent) : QWidget(parent) { setOpacity(0); }
    void setOpacity(qreal value) { opacity_ = value; setProperty("nativeBoostHeaderOpacity", value); update(); }
    qreal opacity() const { return opacity_; }
  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setOpacity(opacity_);
        painter.fillRect(rect(), native_theme_color("boxBg", Qt::white));
    }
  private:
    qreal opacity_ = 0;
};
class BoostProgress final : public QWidget {
  public:
    explicit BoostProgress(QWidget *parent = nullptr) : QWidget(parent), motion_(this) {
        setObjectName("boostProgress");
        setFixedHeight(126);
        motion_.setDuration(260);
        QObject::connect(&motion_, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
            ratio_ = value.toReal();
            update();
        });
    }
    void setCounters(NativeBoostCounters data) {
        original_ = data;
        const int old = state_.level;
        state_ = data;
        const bool reached = !data.nextLevelBoosts || (data.boosts == data.thisLevelBoosts && data.mine > 0);
        if (reached) {
            state_.level = std::max(0, data.level - 1);
            state_.boosts = state_.nextLevelBoosts = std::max({data.boosts, data.thisLevelBoosts, 1});
            state_.thisLevelBoosts = 0;
        } else {
            state_.boosts = std::max(data.thisLevelBoosts, data.boosts);
            state_.nextLevelBoosts = std::max(data.nextLevelBoosts,
                                              state_.boosts < 1000000000 ? state_.boosts + 1 : state_.boosts);
        }
        const int count = state_.nextLevelBoosts - state_.thisLevelBoosts,
                  index = state_.boosts - state_.thisLevelBoosts;
        double target = 0;
        if (index > 0 && index == count)
            target = 1;
        else if (index > 0 && count == 2)
            target = .5;
        else if (index > 0 && count > 2) {
            const int available = std::max(1, width() - 44);
            const QFontMetrics metrics(boostFont(13));
            const double average = double(available) / count,
                         first = std::max(average, double(metrics.horizontalAdvance(
                                                              "Level " + QString::number(state_.level)) +
                                                          22)),
                         last = std::max(average, double(metrics.horizontalAdvance(
                                                             "Level " + QString::number(state_.level + 1)) +
                                                         22));
            target =
                (first + (index - 1) * std::max(0., (available - first - last) / (count - 2))) / available;
        }
        target = std::clamp(target, 0., 1.);
        setProperty("nativeBoostRatio", target);
        setProperty("nativeBoostCounter", data.boosts);
        motion_.stop();
        if (isVisible()) {
            motion_.setStartValue(old == data.level ? ratio_ : 0.);
            motion_.setEndValue(target);
            motion_.start();
        } else
            ratio_ = target;
        update();
    }

  protected:
    void resizeEvent(QResizeEvent *event) override {
        QWidget::resizeEvent(event);
        setCounters(original_);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF line(22, 91, std::max(1, width() - 44), 30);
        const auto gradient = boostLimitGradient(line);
        p.setPen(Qt::NoPen);
        p.setBrush(native_theme_color("windowBgRipple", QColor("#e8e8e8")));
        p.drawRoundedRect(line, 5, 5);
        p.save();
        p.setClipRect(QRectF(line.left(), line.top(), line.width() * ratio_, line.height()));
        p.setBrush(gradient);
        p.drawRoundedRect(line, 5, 5);
        p.restore();
        p.setFont(boostFont(13));
        const auto labels = [&] {
            p.drawText(line.adjusted(11, 0, -11, 0), Qt::AlignVCenter | Qt::AlignLeft,
                       "Level " + QString::number(state_.level));
            p.drawText(line.adjusted(11, 0, -11, 0), Qt::AlignVCenter | Qt::AlignRight,
                       "Level " + QString::number(state_.level + 1));
        };
        p.setPen(native_theme_color("windowFg", Qt::black));
        labels();
        p.save();
        p.setClipRect(QRectF(line.left(), line.top(), line.width() * ratio_, line.height()));
        p.setPen(Qt::white);
        labels();
        p.restore();
        p.setFont(boostFont(16));
        const auto count = QString::number(property("nativeBoostCounter").toInt());
        const int bubbleWidth = 7 + 24 + 2 + p.fontMetrics().horizontalAdvance(count) + 11;
        const qreal center = line.left() + line.width() * ratio_;
        const qreal left =
            std::clamp(center - bubbleWidth / 2., 22., std::max(22., width() - 22. - bubbleWidth));
        const QRectF bubble(left, 37, bubbleWidth, 32);
        p.setBrush(boostGradient(bubble));
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(bubble, 16, 16);
        const qreal tail = std::clamp(center, left + 10, left + bubbleWidth - 10);
        QPainterPath path;
        path.moveTo(tail - 7, 68);
        path.lineTo(tail, 74);
        path.lineTo(tail + 7, 68);
        path.closeSubpath();
        p.drawPath(path);
        desktop_assets::native_icon("boost_badge", 24, Qt::white)
            .paint(&p, QRect(qRound(left) + 7, 41, 24, 24));
        p.setPen(Qt::white);
        p.drawText(QRectF(left + 33, 37, bubbleWidth - 40, 32), Qt::AlignVCenter | Qt::AlignLeft, count);
    }

  private:
    NativeBoostCounters state_, original_;
    NativeVariantAnimation motion_;
    double ratio_ = 0;
};
class BoostLevel final : public QWidget {
  public:
    BoostLevel(int level, bool first, QWidget *parent = nullptr)
        : QWidget(parent), text_(QString(first ? "Level %1 Unlocks:" : "Level %1").arg(level)) {
        setObjectName("boostLevel" + QString::number(level));
        setFixedHeight(52);
    }

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setFont(boostFont(13, true));
        const int span = p.fontMetrics().horizontalAdvance(text_) + 24;
        const QRect pill(30, 12, span, 28);
        p.setPen(native_theme_color("windowSubTextFg", Qt::gray));
        if (pill.right() + 10 < width() - 22)
            p.drawLine(pill.right() + 10, 26, width() - 22, 26);
        p.setPen(Qt::NoPen);
        p.setBrush(boostBadgeGradient(pill));
        p.drawRoundedRect(pill, 14, 14);
        p.setPen(Qt::white);
        p.drawText(pill.adjusted(12, 4, -12, -5), Qt::AlignVCenter, text_);
    }

  private:
    QString text_;
};
class BoostFeature final : public QWidget {
  public:
    BoostFeature(QString text, QString icon, QWidget *parent = nullptr)
        : QWidget(parent), icon_(std::move(icon)), label_(new QLabel(text, this)) {
        setObjectName("boostFeature");
        label_->setTextFormat(Qt::RichText);
        label_->setWordWrap(true);
        label_->setFont(boostFont(13));
        setMinimumHeight(38);
    }
    void refresh() {
        label_->setStyleSheet(QString("background:transparent;color:%1;")
                                  .arg(native_theme_color("windowFg", Qt::black).name()));
        update();
    }

  protected:
    void resizeEvent(QResizeEvent *event) override {
        QWidget::resizeEvent(event);
        const int h = std::max(18, label_->heightForWidth(std::max(1, width() - 124)));
        label_->setGeometry(100, 10, std::max(1, width() - 124), h);
        const int wanted = std::max(38, h + 20);
        if (height() != wanted)
            setFixedHeight(wanted);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        desktop_assets::native_icon(icon_, 24, native_theme_color("windowBgActive", QColor("#40a7e3")))
            .paint(&p, QRect(64, 6, 24, 24));
    }

  private:
    QString icon_;
    QLabel *label_;
};
class BoostButton final : public QPushButton {
  public:
    explicit BoostButton(QWidget *parent) : QPushButton(parent), timer_(this) {
        setFixedHeight(42);
        setAutoDefault(false);
        setDefault(true);
        timer_.setInterval(30);
        QObject::connect(&timer_, &QTimer::timeout, this, [this] {
            phase_ = (phase_ + 15) % 360;
            update();
        });
    }
    void setBusy(bool busy) {
        busy_ = busy;
        setEnabled(!busy);
        if (busy && isVisible())
            timer_.start();
        else
            timer_.stop();
        update();
    }

  protected:
    void hideEvent(QHideEvent *event) override {
        timer_.stop();
        QPushButton::hideEvent(event);
    }
    void showEvent(QShowEvent *event) override {
        QPushButton::showEvent(event);
        if (busy_)
            timer_.start();
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(boostGradient(rect()));
        p.drawRoundedRect(rect(), 6, 6);
        if (underMouse() || isDown()) {
            p.setBrush(QColor(255, 255, 255, isDown() ? 28 : 12));
            p.drawRoundedRect(rect(), 6, 6);
        }
        if (busy_) {
            p.setPen(QPen(Qt::white, 2));
            p.drawArc(QRect(width() / 2 - 8, 13, 16, 16), phase_ * 16, 250 * 16);
        } else {
            p.setPen(Qt::white);
            p.setFont(boostFont(13, true));
            p.drawText(rect(), Qt::AlignCenter, text());
        }
        if (hasFocus()) {
            p.setPen(QPen(QColor(255, 255, 255, 180), 1));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(rect().adjusted(2, 2, -2, -2), 4, 4);
        }
    }

  private:
    QTimer timer_;
    bool busy_ = false;
    int phase_ = 0;
};
} // namespace

struct NativeBoostDialog::Impl {
    NativeBoostDialog *q = nullptr;
    NativeBoostData state;
    std::function<void()> submit;
    bool busy = false, built = false, refreshing = false;
    QScrollArea *scroll = nullptr;
    QWidget *body = nullptr;
    QVBoxLayout *layout = nullptr;
    BoostHeader *header = nullptr;
    NativeVariantAnimation *headerMotion = nullptr;
    QToolButton *close = nullptr;
    BoostProgress *meter = nullptr;
    BoostCaption *title = nullptr;
    BoostCaption *pinned = nullptr;
    QLabel *about = nullptr;
    QWidget *features = nullptr;
    QVBoxLayout *featureLayout = nullptr;
    BoostButton *button = nullptr;
    void build() {
        auto *root = new QVBoxLayout(q);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);
        auto *boostScroll = new BoostScrollArea(q);
        boostScroll->setSolidBoxScroll();
        scroll = boostScroll;
        scroll->setObjectName("boostScroll");
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        root->addWidget(scroll, 1);
        body = new QWidget();
        layout = new QVBoxLayout(body);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->setSizeConstraint(QLayout::SetMinAndMaxSize);
        scroll->setWidget(body);
        meter = new BoostProgress();
        layout->addWidget(meter);
        layout->addSpacing(32);
        title = new BoostCaption(true);
        title->setObjectName("boostMainTitle");
        auto *titleWrap = new QWidget();
        auto *titleLayout = new QVBoxLayout(titleWrap);
        titleLayout->setContentsMargins(22, 0, 22, 0);
        titleLayout->addWidget(title);
        layout->addWidget(titleWrap);
        about = new QLabel();
        about->setObjectName("boostAbout");
        about->setFont(boostFont(13));
        about->setTextFormat(Qt::RichText);
        about->setWordWrap(true);
        about->setAlignment(Qt::AlignCenter);
        about->setContentsMargins(22, 5, 22, 6);
        layout->addWidget(about);
        features = new QWidget();
        featureLayout = new QVBoxLayout(features);
        featureLayout->setContentsMargins(0, 0, 0, 12);
        featureLayout->setSpacing(0);
        layout->addWidget(features);
        auto *footer = new QHBoxLayout();
        footer->setContentsMargins(16, 12, 16, 12);
        button = new BoostButton(q);
        button->setObjectName("boostSubmit");
        footer->addWidget(button);
        root->addLayout(footer);
        header = new BoostHeader(q);
        header->setObjectName("boostStickyHeader");
        header->setAttribute(Qt::WA_TransparentForMouseEvents);
        pinned = new BoostCaption(false, header);
        pinned->setObjectName("boostPinnedTitle");
        pinned->setGeometry(24, 12, 292, 24);
        pinned->setOpacity(0);
        headerMotion = new NativeVariantAnimation(q);
        headerMotion->setDuration(150);
        QObject::connect(headerMotion, &QVariantAnimation::valueChanged, q, [this](const QVariant& value) {
            header->setOpacity(value.toReal());
            pinned->setOpacity(value.toReal());
        });
        close = new QToolButton(q);
        close->setObjectName("boostClose");
        close->setAccessibleName("Close");
        close->setFixedSize(48, 48);
        close->setIconSize(QSize(24, 24));
        close->setStyleSheet("QToolButton {background:transparent;border:0;padding:0;}");
        QObject::connect(close, &QToolButton::clicked, q, &QDialog::reject);
        QObject::connect(scroll->verticalScrollBar(), &QScrollBar::valueChanged, q, [this](int top) {
            headerMotion->stop();
            headerMotion->setStartValue(header->opacity());
            headerMotion->setEndValue(top > 0 ? 1. : 0.);
            headerMotion->start();
            header->raise();
            close->raise();
        });
        QObject::connect(button, &QPushButton::clicked, q, [this] {
            if (q->contextValid && !q->contextValid()) {
                q->reject();
                return;
            }
            const auto &c = state.counters;
            if (!c.nextLevelBoosts || (c.mine && !state.allowMulti)) {
                q->accept();
                return;
            }
            if (busy || !submit)
                return;
            q->setBusy(true);
            const auto callback = submit;
            callback();
        });
        built = true;
    }
    void refreshButton() {
        const auto &c = state.counters;
        button->setText(!c.nextLevelBoosts || (c.mine && !state.allowMulti) ? "OK"
                        : c.mine                                            ? "Boost Again"
                        : state.group                                       ? "Boost Group"
                                                                            : "Boost Channel");
        button->setEnabled(!busy && (!c.nextLevelBoosts || (c.mine && !state.allowMulti) || bool(submit)));
    }
    void rebuild() {
        while (auto *item = featureLayout->takeAt(0)) {
            if (auto *widget = item->widget()) {
                widget->hide();
                widget->deleteLater();
            }
            delete item;
        }
        const auto &c = state.counters;
        const auto &f = state.features;
        title->setCaption(c.mine               ? "You boosted " + state.name + "!"
                          : !c.nextLevelBoosts ? "Maximum level reached"
                          : c.level            ? state.group ? "Help upgrade group" : "Help upgrade channel"
                          : state.group        ? "Enable stories for group"
                                               : "Enable stories for this channel",
                          c.mine);
        pinned->setCaption(state.group ? "Boost Group" : "Boost Channel", c.mine);
        const int left = std::max(0, c.nextLevelBoosts - c.boosts);
        if (left)
            about->setText(QString("<b>%1</b> needs <b>%2</b> more %3 to unlock new features.")
                               .arg(state.name.toHtmlEscaped())
                               .arg(left)
                               .arg(left == 1 ? "boost" : "boosts"));
        else
            about->setText(
                c.level ? QString("This %1 reached <b>Level %2</b> and can now post <b>%2 %3</b> per day.")
                              .arg(state.group ? "group" : "channel")
                              .arg(c.level)
                              .arg(c.level == 1 ? "story" : "stories")
                        : QString("This %1 reached <b>Level 1</b> and can now post stories.")
                              .arg(state.group ? "group" : "channel"));
        const auto maximum = [](const QMap<int, int> &values) {
            return values.isEmpty() ? 0 : values.lastKey();
        };
        const int low = std::max({f.linkLogoLevel, f.profileIconLevel, f.autotranslateLevel,
                                  f.transcribeLevel, f.emojiPackLevel, f.emojiStatusLevel, f.wallpaperLevel,
                                  f.customWallpaperLevel, maximum(f.nameColorsByLevel),
                                  maximum(f.linkStylesByLevel), maximum(f.profileColorsByLevel)});
        const int high = std::clamp(std::max(low, f.sponsoredLevel), 0, 100),
                  start = std::max(1, c.level + (c.nextLevelBoosts ? 1 : 0));
        int names = 0, links = 0, profiles = 0;
        const auto add = [this](QString text, const QString &icon) {
            auto *row = new BoostFeature(std::move(text), icon);
            row->refresh();
            featureLayout->addWidget(row);
        };
        for (int level = start; level <= high; ++level) {
            if (level > low && level < high)
                continue;
            featureLayout->addWidget(new BoostLevel(level, level == start));
            if (level >= f.sponsoredLevel)
                add("Switch Off Ads", "boost_no_ads");
            if (level >= f.customWallpaperLevel)
                add(state.group ? "Custom Group Background" : "Custom Channel Background",
                    "boost_custom_background");
            if (level >= f.wallpaperLevel)
                add(QString("<b>%1</b> %2 Backgrounds")
                        .arg(f.wallpapersCount)
                        .arg(state.group ? "Group" : "Channel"),
                    "boost_background");
            if (level >= f.emojiStatusLevel)
                add("<b>1000+</b> Emoji Statuses", "boost_status");
            profiles += f.profileColorsByLevel.value(level);
            if (level >= f.profileIconLevel)
                add(state.group ? "Custom Logo for Group Cover" : "Custom Logo for Channel Cover",
                    "boost_profile_icon");
            if (profiles)
                add(QString("<b>%1</b> Colors for %2 Cover")
                        .arg(profiles)
                        .arg(state.group ? "Group" : "Channel"),
                    "boost_profile_color");
            if (!state.group) {
                links += f.linkStylesByLevel.value(level);
                names += f.nameColorsByLevel.value(level);
                if (level >= f.linkLogoLevel)
                    add("Custom Logo for Links and Quotes", "boost_link_icon");
                if (links)
                    add(QString("<b>%1</b> Styles for Links and Quotes").arg(links), "boost_links");
                if (names)
                    add(QString("<b>%1</b> Channel Name Colors").arg(names), "boost_name_color");
                add(QString("<b>%1</b> Custom %2").arg(level).arg(level == 1 ? "Reaction" : "Reactions"),
                    "boost_reactions");
            }
            add(QString("<b>%1</b> %2 Per Day").arg(level).arg(level == 1 ? "Story" : "Stories"),
                "boost_stories");
            if (!state.group && level >= f.autotranslateLevel)
                add("Autotranslation of Messages", "boost_translate");
            if (state.group && level >= f.transcribeLevel)
                add("Voice-to-Text Conversion", "boost_transcribe");
            if (state.group && level >= f.emojiPackLevel)
                add("Custom Emoji Pack", "boost_custom_emoji");
        }
        refreshButton();
        meter->setCounters(c);
        q->setAccessibleDescription("Boost levels and feature catalog for " + state.name);
    }
};
NativeBoostDialog::NativeBoostDialog(NativeBoostData data, QWidget *parent)
    : QDialog(parent), impl_(std::make_unique<Impl>()) {
    setObjectName("peerBoostModal");
    setAttribute(Qt::WA_DeleteOnClose);
    setFixedWidth(364);
    setMaximumHeight(512);
    impl_->q = this;
    impl_->build();
    setData(std::move(data));
    resize(364, 512);
    refreshNativePalette();
}
NativeBoostDialog::~NativeBoostDialog() = default;
void NativeBoostDialog::setData(NativeBoostData data) {
    auto &c = data.counters;
    c.level = std::clamp(c.level, 0, 100);
    c.boosts = std::clamp(c.boosts, 0, 1000000000);
    c.thisLevelBoosts = std::clamp(c.thisLevelBoosts, 0, 1000000000);
    c.nextLevelBoosts = std::clamp(c.nextLevelBoosts, 0, 1000000000);
    c.mine = std::clamp(c.mine, 0, 1000000000);
    impl_->state = std::move(data);
    impl_->rebuild();
}
NativeBoostData NativeBoostDialog::data() const { return impl_->state; }
void NativeBoostDialog::setSubmitHandler(std::function<void()> handler) {
    impl_->submit = std::move(handler);
    impl_->refreshButton();
}
void NativeBoostDialog::setBusy(bool busy) {
    impl_->busy = busy;
    impl_->button->setBusy(busy);
    impl_->refreshButton();
}
QPushButton *NativeBoostDialog::submitButton() const { return impl_->button; }
void NativeBoostDialog::resizeEvent(QResizeEvent *event) {
    QDialog::resizeEvent(event);
    if (!impl_ || !impl_->built)
        return;
    impl_->header->setGeometry(0, 0, width(), 48);
    impl_->pinned->setGeometry(24, 12, std::max(1, width() - 76), 24);
    impl_->close->move(width() - 48, 0);
    impl_->header->raise();
    impl_->close->raise();
}
void NativeBoostDialog::refreshNativePalette() {
    if (!impl_ || !impl_->built || impl_->refreshing)
        return;
    const QScopedValueRollback<bool> guard(impl_->refreshing, true);
    const auto background = native_theme_color("boxBg", Qt::white);
    setStyleSheet(QString("QDialog#peerBoostModal {background:%1;} QScrollArea#boostScroll "
                          "{border:0;background:transparent;}")
                      .arg(background.name()));
    auto colors = impl_->body->palette();
    colors.setColor(QPalette::Window, background);
    impl_->body->setPalette(colors);
    impl_->body->setAutoFillBackground(true);
    impl_->scroll->viewport()->setPalette(colors);
    impl_->scroll->viewport()->setAutoFillBackground(true);
    impl_->header->update();
    impl_->about->setStyleSheet(
        "background:transparent;color:" + native_theme_color("windowFg", Qt::black).name() + ";");
    impl_->close->setIcon(
        desktop_assets::native_icon("compose_close", 24, native_theme_color("windowSubTextFg", Qt::gray)));
    for (auto *widget : findChildren<QWidget *>()) {
        if (auto *feature = dynamic_cast<BoostFeature *>(widget))
            feature->refresh();
        widget->update();
    }
}
void NativeBoostDialog::changeEvent(QEvent *event) {
    QDialog::changeEvent(event);
    if (impl_ && impl_->built &&
        (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange))
        refreshNativePalette();
}

namespace {
// settings_key_navigation.cpp: vertical bands wrap, horizontal neighbors stay
// in their band, and PageUp/PageDown move five entries without wrapping.
class NativeSettingsKeyNavigation final : public QObject {
public:
    NativeSettingsKeyNavigation(QScrollArea* scroll,QWidget* content)
    : QObject(content),scroll_(scroll),content_(content) { qApp->installEventFilter(this); }
    ~NativeSettingsKeyNavigation() override { if(qApp) qApp->removeEventFilter(this); }
protected:
    bool eventFilter(QObject* watched,QEvent* event) override {
        auto* target=qobject_cast<QWidget*>(watched);
        if(!target || !content_ || !content_->isVisible() || !content_->isAncestorOf(target)) return false;
        if(event->type()==QEvent::MouseButtonPress) { clear(); return false; }
        if(event->type()!=QEvent::KeyPress) return false;
        // Only source navigation entries participate. Custom focused controls
        // such as the notification monitor retain their own directional input.
        const bool navigationTarget=target==content_ || dynamic_cast<NativeSettingsRow*>(target) || qobject_cast<QCheckBox*>(target) || qobject_cast<QRadioButton*>(target) || qobject_cast<QSlider*>(target) || target->property("nativeSettingsListItem").toBool();
        if(!navigationTarget) return false;
        // Keep text editing and list/tree navigation with their own controls.
        if(qobject_cast<QLineEdit*>(target) || qobject_cast<QTextEdit*>(target) || qobject_cast<QPlainTextEdit*>(target) || qobject_cast<QAbstractItemView*>(target)) return false;
        auto* key=static_cast<QKeyEvent*>(event);
        if((key->modifiers() & ~(Qt::KeypadModifier|Qt::GroupSwitchModifier))!=Qt::NoModifier) return false;
        const int code=key->key(); const bool submit=code==Qt::Key_Return || code==Qt::Key_Enter || code==Qt::Key_Space;
        const bool horizontal=code==Qt::Key_Left || code==Qt::Key_Right;
        if(!submit && !horizontal && code!=Qt::Key_Up && code!=Qt::Key_Down && code!=Qt::Key_PageUp && code!=Qt::Key_PageDown) return false;
        struct Entry { QWidget* widget; QRect geometry; };
        QVector<Entry> entries;
        for(auto* widget:content_->findChildren<QWidget*>()) {
            const bool eligible=dynamic_cast<NativeSettingsRow*>(widget) || qobject_cast<QCheckBox*>(widget) || qobject_cast<QRadioButton*>(widget) || qobject_cast<QSlider*>(widget) || widget->property("nativeSettingsListItem").toBool();
            if(eligible && widget->isVisibleTo(content_) && widget->isEnabled() && !widget->size().isEmpty()) entries.push_back({widget,QRect(widget->mapTo(content_,QPoint()),widget->size())});
        }
        std::sort(entries.begin(),entries.end(),[](const Entry& a,const Entry& b) { return std::pair(a.geometry.y(),a.geometry.x())<std::pair(b.geometry.y(),b.geometry.x()); });
        if(entries.isEmpty()) return false;
        int start=-1; for(int i=0;i<entries.size();++i) if(entries[i].widget==selected_) { start=i; break; }
        if(start<0) for(int i=0;i<entries.size();++i) if(entries[i].widget==target || entries[i].widget->isAncestorOf(target)) { start=i; break; }
        if(start<0) for(int i=0;i<entries.size();++i) if(entries[i].widget->underMouse()) { start=i; break; }
        if(submit) { if(start<0 || !selected_) return false; if(auto* button=qobject_cast<QAbstractButton*>(entries[start].widget);button && !key->isAutoRepeat()) button->click(); key->accept(); return true; }
        const auto sameBand=[](QRect a,QRect b) { return 2*std::abs(a.center().y()-b.center().y())<std::min(a.height(),b.height()); };
        const auto bandStart=[&](int index) { while(index>0 && sameBand(entries[index-1].geometry,entries[index].geometry)) --index; return index; };
        int next=start;
        if(horizontal) {
            if(start<0) return false;
            if(qobject_cast<QSlider*>(entries[start].widget)) return false;
            const int candidate=start+(code==Qt::Key_Right ? 1 : -1);
            if(candidate>=0 && candidate<entries.size() && sameBand(entries[start].geometry,entries[candidate].geometry)) next=candidate;
        } else if(code==Qt::Key_PageUp || code==Qt::Key_PageDown) {
            if(start<0) return false; next=std::clamp(start+(code==Qt::Key_PageDown ? 5 : -5),0,int(entries.size())-1);
        } else if(start<0) {
            const int top=scroll_ ? scroll_->verticalScrollBar()->value() : 0;
            const int bottom=top+(scroll_ ? scroll_->viewport()->height() : content_->height());
            if(code==Qt::Key_Down) { next=0; while(next+1<entries.size() && entries[next].geometry.bottom()<=top) ++next; }
            else { next=entries.size()-1; while(next>0 && entries[next].geometry.top()>=bottom) --next; next=bandStart(next); }
        } else if(code==Qt::Key_Down) {
            next=start+1; while(next<entries.size() && sameBand(entries[start].geometry,entries[next].geometry)) ++next; if(next>=entries.size()) next=0;
        } else {
            next=start-1; while(next>=0 && sameBand(entries[start].geometry,entries[next].geometry)) --next; next=bandStart(next>=0 ? next : int(entries.size())-1);
        }
        clear(); selected_=entries[next].widget; selected_->setProperty("nativeSettingsKeyboardSelected",true); selected_->setFocus(Qt::OtherFocusReason); selected_->update();
        if(scroll_) scroll_->ensureWidgetVisible(selected_,0,6);
        key->accept(); return true;
    }
private:
    void clear() { if(selected_) { selected_->setProperty("nativeSettingsKeyboardSelected",false); selected_->update(); } selected_.clear(); }
    QPointer<QScrollArea> scroll_; QPointer<QWidget> content_,selected_;
};

}
void install_native_settings_key_navigation(QScrollArea* scroll,QWidget* content) { new NativeSettingsKeyNavigation(scroll,content); }

QString NativeShortcutBindings::canonical(const QKeySequence& key) { return key.toString(QKeySequence::PortableText); }
const NativeShortcutEntry* NativeShortcutBindings::entry(const QString& command) const {
    for(const auto& e:entries_) if(e.command==command) return &e;
    return nullptr;
}
NativeShortcutBindings::NativeShortcutBindings(const QJsonArray& entries,const QVariantMap& saved) {
    for(const auto& v:entries) {
        const auto obj=v.toObject(); NativeShortcutEntry e{obj["command"].toString(),obj["label"].toString(),obj["section"].toInt(),{}};
        for(const auto& key:obj["defaults"].toArray()) { const auto normalized=canonical(QKeySequence(key.toString(),QKeySequence::PortableText)); if(!normalized.isEmpty() && !e.defaults.contains(normalized)) e.defaults.push_back(normalized); }
        if(e.command.isEmpty() || entry(e.command)) continue;
        entries_.push_back(e); values_[e.command]=e.defaults;
    }
    const auto values=saved.value("bindings").toMap();
    for(auto it=values.begin();it!=values.end();++it) if(entry(it.key())) {
        QStringList keys;
        for(const auto& text:it.value().toStringList()) { const auto key=canonical(QKeySequence(text,QKeySequence::PortableText)); if(!key.isEmpty() && !keys.contains(key)) keys.push_back(key); }
        values_[it.key()]=keys;
    }
    const auto owners=saved.value("owners").toMap();
    for(auto it=owners.begin();it!=owners.end();++it) if(entry(it.value().toString()) && values_.value(it.value().toString()).contains(it.key())) owners_[it.key()]=it.value().toString();
}
QStringList NativeShortcutBindings::keys(const QString& command) const { auto result=values_.value(command); return result.isEmpty() ? QStringList{QString()} : result; }
bool NativeShortcutBindings::overridden(const QString& command,const QString& key) const { return !key.isEmpty() && owners_.contains(key) && owners_.value(key)!=command; }
QStringList NativeShortcutBindings::activeCommands(const QKeySequence& sequence) const {
    const auto key=canonical(sequence); QStringList result; if(key.isEmpty()) return result;
    for(const auto& e:entries_) if(values_.value(e.command).contains(key) && !overridden(e.command,key)) result.push_back(e.command);
    return result;
}
bool NativeShortcutBindings::modified() const {
    if(!owners_.isEmpty()) return true;
    for(const auto& e:entries_) { auto now=values_.value(e.command),before=e.defaults; now.removeAll(QString()); std::sort(now.begin(),now.end()); std::sort(before.begin(),before.end()); if(now!=before) return true; }
    return false;
}
void NativeShortcutBindings::notify() { if(changed) changed(); }
bool NativeShortcutBindings::assign(const QString& command,int index,const QKeySequence& sequence) {
    if(!entry(command) || index<0) return false;
    auto keys=values_.value(command); if(keys.isEmpty()) keys.push_back({});
    if(index>=keys.size()) return false;
    const auto old=keys[index],key=canonical(sequence);
    if(old==key && !overridden(command,key)) return false;
    if(owners_.value(old)==command) owners_.remove(old);
    if(key.isEmpty()) keys.removeAt(index);
    else { keys[index]=key; for(int i=keys.size()-1;i>=0;--i) if(i!=index && keys[i]==key) { keys.removeAt(i); if(i<index) --index; } owners_[key]=command; }
    values_[command]=keys; notify(); return true;
}
void NativeShortcutBindings::addEmpty(const QString& command) { if(!entry(command)) return; auto& keys=values_[command]; if(!keys.contains(QString())) keys.push_back({}); notify(); }
void NativeShortcutBindings::remove(const QString& command,int index) {
    if(!entry(command)) return; auto values=values_.value(command); if(index<0 || index>=values.size()) return;
    const auto old=values.takeAt(index); if(owners_.value(old)==command) owners_.remove(old); values_[command]=values; notify();
}
void NativeShortcutBindings::restoreBinding(const QString& command,int index) {
    const auto* e=entry(command); if(!e) return; auto values=values_.value(command); if(values.isEmpty()) values.push_back(QString());
    if(index<0 || index>=values.size()) return;
    const auto missing=std::find_if(e->defaults.begin(),e->defaults.end(),[&](const auto& key) { return !key.isEmpty() && !values.contains(key); });
    if(missing==e->defaults.end()) return;
    const auto old=values[index],key=*missing; if(owners_.value(old)==command) owners_.remove(old); owners_.remove(key);
    for(const auto& other:entries_) if(other.command!=command && !other.defaults.contains(key)) values_[other.command].removeAll(key);
    values[index]=key; values_[command]=values; notify();
}
void NativeShortcutBindings::restore(const QString& command) {
    const auto* e=entry(command); if(!e) return;
    for(auto it=owners_.begin();it!=owners_.end();) { if(it.value()==command || e->defaults.contains(it.key())) it=owners_.erase(it); else ++it; }
    for(const auto& key:e->defaults) for(const auto& other:entries_) if(other.command!=command && !other.defaults.contains(key)) values_[other.command].removeAll(key);
    values_[command]=e->defaults; notify();
}
void NativeShortcutBindings::reset() { owners_.clear(); for(const auto& e:entries_) values_[e.command]=e.defaults; notify(); }
QVariantMap NativeShortcutBindings::save() const {
    QVariantMap result,values,owners;
    for(const auto& e:entries_) { auto keys=values_.value(e.command); keys.removeAll(QString()); if(keys!=e.defaults) values[e.command]=keys; }
    for(auto it=owners_.begin();it!=owners_.end();++it) owners[it.key()]=it.value();
    result["bindings"]=values; result["owners"]=owners; return result;
}
QStringList NativeShortcutBindings::words(QString text) {
    text.replace('#',' '); QString cleaned;
    for(const auto ch:text.normalized(QString::NormalizationForm_KD).toCaseFolded()) if(ch.category()!=QChar::Mark_NonSpacing) cleaned+=ch;
    return cleaned.split(QRegularExpression("[^\\p{L}\\p{N}_]+"),Qt::SkipEmptyParts);
}
bool NativeShortcutBindings::matches(const QStringList& terms,const QStringList& query) {
    for(const auto& word:query) if(std::none_of(terms.begin(),terms.end(),[&](const auto& term) { return term.startsWith(word); })) return false;
    return true;
}

struct NativeShortcutsPane::Impl {
    std::shared_ptr<NativeShortcutBindings> model;
    QJsonObject strings;
    QVBoxLayout* layout=nullptr;
    QPointer<QWidget> searchRow;
    QLineEdit* search=nullptr;
    QLabel* searchIcon=nullptr;
    QToolButton* clear=nullptr;
    struct Row { QString command; int index=0; QPointer<NativeSettingsRow> widget; };
    QVector<Row> rows;
    QVector<QWidget*> separators;
    QPointer<NativeSettingsRow> reset;
    QPointer<QLabel> empty;
    QPointer<QWidget> resetSection;
    QPointer<QMenu> menu;
    QString recordingCommand;
    int recordingIndex=-1;
    bool refreshing=false;
};
NativeShortcutsPane::NativeShortcutsPane(std::shared_ptr<NativeShortcutBindings> bindings,const QJsonObject& strings,QWidget* parent)
: QWidget(parent),impl_(std::make_unique<Impl>()) {
    auto& state=*impl_; state.model=std::move(bindings); state.strings=strings; setObjectName("nativeShortcutsPane");
    state.layout=new QVBoxLayout(this); state.layout->setContentsMargins(0,0,0,6); state.layout->setSpacing(0);
    auto* search=new QWidget(this); search->setObjectName("shortcutSearchRow"); search->setFixedHeight(46); state.searchRow=search;
    auto* line=new QHBoxLayout(search); line->setContentsMargins(8,6,8,6); line->setSpacing(2);
    state.searchIcon=new QLabel(search); state.searchIcon->setFixedSize(32,34); state.searchIcon->setAlignment(Qt::AlignCenter); line->addWidget(state.searchIcon);
    state.search=new QLineEdit(search); state.search->setObjectName("shortcutSearch"); state.search->setPlaceholderText("Search"); state.search->setAccessibleName("Search keyboard shortcuts"); line->addWidget(state.search,1);
    state.clear=new QToolButton(search); state.clear->setObjectName("shortcutSearchClear"); state.clear->setAccessibleName("Clear search"); state.clear->setFixedSize(50,34); state.clear->setIconSize(QSize(32,32)); line->addWidget(state.clear);
    QObject::connect(state.clear,&QToolButton::clicked,this,[this] { impl_->search->clear(); impl_->search->setFocus(); });
    QObject::connect(state.search,&QLineEdit::textChanged,this,[this] { applyFilter(); });
    qApp->installEventFilter(this); refresh();
}
NativeShortcutsPane::~NativeShortcutsPane() { if(qApp) qApp->removeEventFilter(this); }
QWidget* NativeShortcutsPane::searchRow() const { return impl_->searchRow; }
QLineEdit* NativeShortcutsPane::searchField() const { return impl_->search; }
bool NativeShortcutsPane::recording() const { return !impl_->recordingCommand.isEmpty(); }
void NativeShortcutsPane::beginRecording(const QString& command,int index) {
    impl_->recordingCommand=command; impl_->recordingIndex=index; refresh();
    for(const auto& row:impl_->rows) if(row.command==command && row.index==index && row.widget) { row.widget->setFocus(); if(scrollTo) scrollTo(row.widget); break; }
}
void NativeShortcutsPane::cancelRecording() { finishRecording(); }
void NativeShortcutsPane::finishRecording(const std::optional<QKeySequence>& key) {
    if(!recording()) return;
    const auto command=impl_->recordingCommand; const auto index=impl_->recordingIndex;
    impl_->recordingCommand.clear(); impl_->recordingIndex=-1;
    const auto keys=impl_->model->keys(command);
    if(keys.value(index).isEmpty() && keys.size()>1 && (!key || key->isEmpty())) impl_->model->remove(command,index);
    else if(key) impl_->model->assign(command,index,*key);
    refresh();
}
void NativeShortcutsPane::refresh() {
    auto& state=*impl_; if(state.refreshing) return; const QScopedValueRollback<bool> busy(state.refreshing,true);
    state.rows.clear(); state.separators.clear(); state.reset.clear(); state.empty.clear(); state.resetSection.clear();
    while(auto* item=state.layout->takeAt(0)) { if(auto* widget=item->widget()) { widget->hide(); widget->deleteLater(); } delete item; }
    auto separator=[&] {
        auto* widget=new QWidget(this); widget->setFixedHeight(20); auto* box=new QVBoxLayout(widget); box->setContentsMargins(0,6,0,6); box->setSpacing(0);
        auto* bar=createDivider ? createDivider(widget) : new QWidget(widget); bar->setFixedHeight(8); bar->setProperty("shortcutDivider",true); box->addWidget(bar); state.layout->addWidget(widget); state.separators.push_back(widget);
    };
    // SetupShortcutsContent places the conditional Reset block before entries.
    auto* resetSection=new QWidget(this); state.resetSection=resetSection;
    auto* resetLayout=new QVBoxLayout(resetSection); resetLayout->setContentsMargins(0,0,0,0); resetLayout->setSpacing(0);
    const auto addResetDivider=[&] { auto* bar=createDivider ? createDivider(resetSection) : new QWidget(resetSection); bar->setFixedHeight(8); bar->setProperty("shortcutDivider",true); resetLayout->addWidget(bar); };
    addResetDivider(); resetLayout->addSpacing(6);
    state.reset=new NativeSettingsRow(state.strings["reset"].toString("Reset to default"),{}, {},resetSection); state.reset->setObjectName("shortcutsReset"); state.reset->setFixedHeight(38);
    resetLayout->addWidget(state.reset); QObject::connect(state.reset,&QPushButton::clicked,this,[this] { cancelRecording(); if(resetRequested) resetRequested(); });
    resetLayout->addSpacing(6); addResetDivider(); state.layout->addWidget(resetSection); state.layout->addSpacing(6);
    state.empty=new QLabel(state.strings["empty"].toString("No Results"),this); state.empty->setObjectName("shortcutNoResults"); state.empty->setWordWrap(true); state.empty->setAlignment(Qt::AlignCenter); state.empty->setContentsMargins(22,32,22,32); state.layout->addWidget(state.empty);
    int section=-1;
    for(const auto& entry:state.model->entries()) {
        if(section>=0 && section!=entry.section) separator(); section=entry.section;
        const auto keys=state.model->keys(entry.command);
        for(int index=0;index<keys.size();++index) {
            auto* row=new NativeSettingsRow(entry.label,{}, {},this); row->setFixedHeight(38); row->setObjectName("shortcutBindingRow");
            row->setProperty("shortcutCommand",entry.command); row->setProperty("shortcutIndex",index); row->setContextMenuPolicy(Qt::CustomContextMenu);
            row->setStyleSheet("QPushButton {background:transparent;border:none;padding:0;min-height:0;}");
            state.layout->addWidget(row); state.rows.push_back({entry.command,index,row});
            QObject::connect(row,&QPushButton::clicked,this,[this,command=entry.command,index] { if(impl_->menu) { impl_->menu->close(); return; } beginRecording(command,index); });
            QObject::connect(row,&QWidget::customContextMenuRequested,this,[this,guard=QPointer<NativeSettingsRow>(row),command=entry.command,index](QPoint point) {
                if(!guard) return; cancelRecording();
                auto* menu=new QMenu(this); menu->setObjectName("shortcutBindingMenu"); menu->setAttribute(Qt::WA_DeleteOnClose); if(configureMenu) configureMenu(menu); impl_->menu=menu;
                const auto add=[this,menu](const QString& text,const QString& icon,std::function<void()> callback) {
                    if(addMenuAction) addMenuAction(menu,text,icon,std::move(callback));
                    else QObject::connect(menu->addAction(text),&QAction::triggered,this,std::move(callback));
                };
                add(impl_->strings["add_another"].toString("Add another"),":/shortcuts/topics",[this,command] {
                    impl_->model->addEmpty(command); const auto keys=impl_->model->keys(command); beginRecording(command,keys.indexOf(QString()));
                });
                const auto keys=impl_->model->keys(command); const auto key=keys.value(index); const NativeShortcutEntry* entry=nullptr;
                for(const auto& e:impl_->model->entries()) if(e.command==command) { entry=&e; break; }
                const bool defaultsKept=entry && std::all_of(entry->defaults.begin(),entry->defaults.end(),[&](const auto& value) { return value.isEmpty() || keys.contains(value); });
                if(entry && !key.isEmpty() && !entry->defaults.contains(key) && defaultsKept) add("Delete",":/shortcuts/delete",[this,command,index] { impl_->model->remove(command,index); refresh(); });
                else if(entry && ((!key.isEmpty() && !entry->defaults.contains(key)) || key.isEmpty()) && !defaultsKept)
                    add(impl_->strings["reset"].toString("Reset to default"),":/shortcuts/restore",[this,command,index] { impl_->model->restoreBinding(command,index); refresh(); });
                menu->popup(guard->mapToGlobal(point));
            });
        }
    }
    refreshNativePalette(); applyFilter();
}
namespace {
QString native_shortcut_display(const QKeySequence& sequence) {
    // core/shortcuts.cpp ToDisplayString, Windows branch.
    static const QRegularExpression names("(?<=^|[+ ])(Up|Down|Left|Right)(?=$|[+,])");
    const auto text=sequence.toString(QKeySequence::NativeText);
    QString result; int from=0; auto matches=names.globalMatch(text);
    while(matches.hasNext()) {
        const auto match=matches.next(); const auto name=match.captured(1);
        result+=text.mid(from,match.capturedStart()-from);
        result+=QChar(name=="Up" ? 0x2191 : name=="Down" ? 0x2193 : name=="Left" ? 0x2190 : 0x2192);
        from=match.capturedEnd();
    }
    return result+text.mid(from);
}
}
void NativeShortcutsPane::refreshNativePalette() {
    const auto normal=native_theme_color("windowFg",QColor("#222222")); const auto muted=native_theme_color("windowSubTextFg",QColor("#999999"));
    const auto good=native_theme_color("boxTextFgGood",QColor("#4baf51")); const auto bad=native_theme_color("attentionButtonFg",QColor("#d14e4e"));
    impl_->searchIcon->setPixmap(desktop_assets::native_icon("box_search",32,muted).pixmap(32,32)); impl_->clear->setIcon(desktop_assets::native_icon("close",32,muted));
    impl_->search->setStyleSheet(QString("QLineEdit {background:transparent;color:%1;border:none;padding:0;min-height:0;font-size:14px;}").arg(normal.name()));
    impl_->clear->setStyleSheet("QToolButton {background:transparent;border:none;padding:0;min-height:0;}");
    for(auto* bar:findChildren<QWidget*>()) if(bar->property("shortcutDivider").toBool()) { auto palette=bar->palette(); palette.setColor(QPalette::Window,native_theme_color("boxDividerBg",QColor("#f1f1f1"))); bar->setPalette(palette); bar->setAutoFillBackground(true); }
    for(const auto& row:impl_->rows) if(row.widget) {
        const auto key=impl_->model->keys(row.command).value(row.index); const bool recording=impl_->recordingCommand==row.command && impl_->recordingIndex==row.index;
        const bool removed=impl_->model->overridden(row.command,key); row.widget->setValue(recording ? impl_->strings["recording"].toString("Recording...") : native_shortcut_display(QKeySequence(key,QKeySequence::PortableText)));
        row.widget->setProperty("nativeSettingsValueItalic",recording); row.widget->setProperty("nativeSettingsValueStrikeout",removed);
        row.widget->setProperty("nativeSettingsValueInk",recording ? QVariant(good) : removed ? QVariant(bad) : QVariant()); row.widget->update();
    }
    if(impl_->empty) { auto palette=impl_->empty->palette(); palette.setColor(QPalette::WindowText,muted); impl_->empty->setPalette(palette); }
}
void NativeShortcutsPane::applyFilter() {
    const auto query=NativeShortcutBindings::words(impl_->search->text()); bool found=false;
    for(const auto& row:impl_->rows) if(row.widget) {
        auto terms=NativeShortcutBindings::words(row.widget->text()); for(const auto& key:impl_->model->keys(row.command)) terms+=NativeShortcutBindings::words(key);
        const bool shown=NativeShortcutBindings::matches(terms,query); row.widget->setVisible(shown); found|=shown;
    }
    for(auto* separator:impl_->separators) separator->setVisible(query.isEmpty());
    const bool reset=impl_->model->modified() && NativeShortcutBindings::matches(NativeShortcutBindings::words(impl_->strings["reset"].toString("Reset to default")),query);
    if(impl_->resetSection) impl_->resetSection->setVisible(reset); if(impl_->empty) impl_->empty->setVisible(!found && !reset);
    impl_->clear->setVisible(!impl_->search->text().isEmpty()); impl_->layout->invalidate(); impl_->layout->activate();
    setFixedHeight(impl_->layout->sizeHint().height()); updateGeometry();
}
bool NativeShortcutsPane::eventFilter(QObject*,QEvent* event) {
    if(!recording() || !(recordingAllowed ? recordingAllowed() : window()->isActiveWindow())) return false;
    if(event->type()==QEvent::ShortcutOverride) {
        auto* key=static_cast<QKeyEvent*>(event); key->accept(); const int code=key->key(); const auto modifiers=key->modifiers() & ~(Qt::KeypadModifier|Qt::GroupSwitchModifier);
        if(code==Qt::Key_Control || code==Qt::Key_Shift || code==Qt::Key_Alt || code==Qt::Key_Meta) return true;
        const bool clear=modifiers==Qt::NoModifier && (code==Qt::Key_Backspace || code==Qt::Key_Delete);
        const QList<int> service={Qt::Key_Escape,Qt::Key_Tab,Qt::Key_Backspace,Qt::Key_Return,Qt::Key_Enter,Qt::Key_Insert,Qt::Key_Delete,Qt::Key_Pause,Qt::Key_Print,Qt::Key_SysReq,Qt::Key_Clear,Qt::Key_Home,Qt::Key_End,Qt::Key_Left,Qt::Key_Up,Qt::Key_Right,Qt::Key_Down,Qt::Key_PageUp,Qt::Key_PageDown,Qt::Key_CapsLock,Qt::Key_NumLock,Qt::Key_ScrollLock};
        if(modifiers==Qt::NoModifier && !clear && (code<0x80 || service.contains(code))) { if(code!=Qt::Key_Escape) cancelRecording(); return true; }
        if(code!=Qt::Key_unknown) finishRecording(clear ? QKeySequence() : QKeySequence(QKeyCombination(modifiers,Qt::Key(code))));
        return true;
    }
    if(event->type()==QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key()==Qt::Key_Escape) { cancelRecording(); event->accept(); return true; }
    return false;
}
void NativeShortcutsPane::hideEvent(QHideEvent* event) { cancelRecording(); QWidget::hideEvent(event); }


// Native Images::Blur(ignoreAlpha=true), radius3 integer kernel; toolkit legal:
// https://github.com/desktop-app/legal/blob/master/LEGAL
namespace { using uint64=quint64;
inline uint64 BlurGetColors(const uchar *p) {
	return (uint64)p[0]
		+ ((uint64)p[1] << 16)
		+ ((uint64)p[2] << 32)
		+ ((uint64)p[3] << 48);
}
}
QImage native_media_spoiler_blur(QImage image) {

	if (image.isNull()) {
		return std::move(image);
	}
	const auto ratio = image.devicePixelRatio();
	const auto format = image.format();
	if (format != QImage::Format_RGB32
		&& format != QImage::Format_ARGB32_Premultiplied) {
		image = std::move(image).convertToFormat(
			QImage::Format_ARGB32_Premultiplied);
		image.setDevicePixelRatio(ratio);
	}

	auto pix = image.bits();
	if (!pix) {
		return std::move(image);
	}
	const auto w = image.width();
	const auto h = image.height();
	const auto radius = 3;
	const auto r1 = radius + 1;
	const auto div = radius * 2 + 1;
	const auto stride = w * 4;
	if (radius >= 16 || div >= w || div >= h || stride > w * 4) {
		return std::move(image);
	}
	const auto buffer = std::make_unique<uint64[]>(w * h);
	const auto rgb = buffer.get();

	int x, y, i;

	int yw = 0;
	const int we = w - r1;
	for (y = 0; y < h; y++) {
		uint64 cur = BlurGetColors(&pix[yw]);
		uint64 rgballsum = -radius * cur;
		uint64 rgbsum = cur * ((r1 * (r1 + 1)) >> 1);

		for (i = 1; i <= radius; i++) {
			uint64 cur = BlurGetColors(&pix[yw + i * 4]);
			rgbsum += cur * (r1 - i);
			rgballsum += cur;
		}

		x = 0;

#define update(start, middle, end) \
rgb[y * w + x] = (rgbsum >> 4) & 0x00FF00FF00FF00FFLL; \
rgballsum += BlurGetColors(&pix[yw + (start) * 4]) - 2 * BlurGetColors(&pix[yw + (middle) * 4]) + BlurGetColors(&pix[yw + (end) * 4]); \
rgbsum += rgballsum; \
x++;

		while (x < r1) {
			update(0, x, x + r1);
		}
		while (x < we) {
			update(x - r1, x, x + r1);
		}
		while (x < w) {
			update(x - r1, x, w - 1);
		}

#undef update

		yw += stride;
	}

	const int he = h - r1;
	for (x = 0; x < w; x++) {
		uint64 rgballsum = -radius * rgb[x];
		uint64 rgbsum = rgb[x] * ((r1 * (r1 + 1)) >> 1);
		for (i = 1; i <= radius; i++) {
			rgbsum += rgb[i * w + x] * (r1 - i);
			rgballsum += rgb[i * w + x];
		}

		y = 0;
		int yi = x * 4;

#define update(start, middle, end) \
uint64 res = rgbsum >> 4; \
pix[yi] = res & 0xFF; \
pix[yi + 1] = (res >> 16) & 0xFF; \
pix[yi + 2] = (res >> 32) & 0xFF; \
pix[yi + 3] = (res >> 48) & 0xFF; \
rgballsum += rgb[x + (start) * w] - 2 * rgb[x + (middle) * w] + rgb[x + (end) * w]; \
rgbsum += rgballsum; \
y++; \
yi += stride;

		while (y < r1) {
			update(0, y, y + r1);
		}
		while (y < he) {
			update(y - r1, y, y + r1);
		}
		while (y < h) {
			update(y - r1, y, h - 1);
		}

#undef update
	}

	return std::move(image);
}

namespace {
// Desktop App Toolkit spoiler canvas; source and generated frames have separate provenance.
struct NativeSpoilerSheet { QMutex mutex; QImage image,tinted; QColor tint; std::atomic<int> status{0}; };
std::shared_ptr<NativeSpoilerSheet> native_spoiler_sheet(qreal dpr,bool text=false) {
    static std::array<std::array<std::shared_ptr<NativeSpoilerSheet>,3>,2> sheets;
    const int scale=std::clamp(qCeil(dpr),1,3); auto& entry=sheets[text?1:0][scale-1]; if(entry) return entry;
    entry=std::make_shared<NativeSpoilerSheet>(); QFile file(QString(":/native/spoiler/%1_spoiler_%2.png").arg(text?"text":"image").arg(scale));
    if(!file.open(QIODevice::ReadOnly)) { entry->status=-1; return entry; }
    auto bytes=file.readAll(); const auto state=entry;
    // No QObject/widget access or GUI-dispatch dependency in the decoder worker.
    QThreadPool::globalInstance()->start([state,bytes=std::move(bytes)] {
        auto image=QImage::fromData(bytes,"PNG"); const bool valid=!image.isNull(); { QMutexLocker lock(&state->mutex); state->image=std::move(image); } state->status.store(valid?1:-1,std::memory_order_release);
    });
    return entry;
}
int text_spoiler_frame_status(qreal dpr) {return native_spoiler_sheet(dpr,true)->status.load(std::memory_order_acquire);}
void paint_text_spoiler(QPainter& painter,QRect rect,int frame,qreal dpr,const QColor& color,QPoint origin) {
    const auto sheet=native_spoiler_sheet(dpr,true);if(sheet->status.load(std::memory_order_acquire)!=1 || rect.isEmpty()) return;
    // Only the mask decode runs on the worker. Tinting/cache consumption are
    // GUI-thread owned,with the same SourceIn alpha colorization as libUI.
    if(sheet->tinted.isNull() || sheet->tint!=color) {QImage mask;{QMutexLocker lock(&sheet->mutex);mask=sheet->image;}sheet->tinted=mask.convertToFormat(QImage::Format_ARGB32_Premultiplied);QPainter tint(&sheet->tinted);tint.setCompositionMode(QPainter::CompositionMode_SourceIn);tint.fillRect(sheet->tinted.rect(),color);sheet->tint=color;}
    const int scale=std::clamp(qCeil(dpr),1,3),side=128*scale,index=((frame%60)+60)%60;const QRect source((index%10)*side,(index/10)*side,side,side);
    const int left=origin.x()+int(std::floor((rect.x()-origin.x())/128.))*128,top=origin.y()+int(std::floor((rect.y()-origin.y())/128.))*128;
    painter.save();painter.setClipRect(rect,Qt::IntersectClip);for(int y=top;y<rect.y()+rect.height();y+=128) for(int x=left;x<rect.x()+rect.width();x+=128) painter.drawImage(QRect(x,y,128,128),sheet->tinted,source);painter.restore();
}
}

QTextCharFormat native_rich_character_format(const QFont& font,const QString& tags) {return rich_char_format(font,tags);}
int native_text_spoiler_frame_status(qreal dpr) {return text_spoiler_frame_status(dpr);}
void paint_native_text_spoiler(QPainter& painter,QRect rect,int frame,qreal dpr,const QColor& color,QPoint origin) {paint_text_spoiler(painter,rect,frame,dpr,color,origin);}

int native_media_spoiler_frame_status(qreal dpr) { return native_spoiler_sheet(dpr)->status.load(std::memory_order_acquire); }
void paint_native_media_spoiler(QPainter& painter,QRect preview,int frame,qreal dpr) {
    const auto sheet=native_spoiler_sheet(dpr); if(sheet->status.load(std::memory_order_acquire)!=1 || preview.isEmpty()) return;
    QImage image; { QMutexLocker lock(&sheet->mutex); image=sheet->image; }
    const int scale=std::clamp(qCeil(dpr),1,3),side=128*scale,index=((frame%60)+60)%60; const QRect source((index%10)*side,(index/10)*side,side,side);
    painter.save(); painter.setClipRect(preview,Qt::IntersectClip);
    for(int y=preview.y();y<preview.y()+preview.height();y+=128) for(int x=preview.x();x<preview.x()+preview.width();x+=128) painter.drawImage(QRect(x,y,128,128),image,source);
    painter.restore();
}
QImage native_media_spoiler_preview(const QImage& image,QSize preview,qreal dpr) {
    if(image.isNull() || preview.isEmpty()) return {};
    dpr=std::max(1.,dpr); const QSize pixels(std::max(1,qRound(preview.width()*dpr)),std::max(1,qRound(preview.height()*dpr)));
    auto rendered=image.scaled(pixels,Qt::KeepAspectRatioByExpanding,Qt::SmoothTransformation); rendered=rendered.copy((rendered.width()-pixels.width())/2,(rendered.height()-pixels.height())/2,pixels.width(),pixels.height());
    const int skip=qRound(6*dpr),x=std::min(skip,(rendered.width()-1)/2),y=std::min(skip,(rendered.height()-1)/2);
    auto small=rendered.copy(x,y,rendered.width()-2*x,rendered.height()-2*y).scaled(40,40,Qt::KeepAspectRatioByExpanding,Qt::SmoothTransformation);
    auto result=native_media_spoiler_blur(std::move(small)).scaled(pixels,Qt::IgnoreAspectRatio,Qt::SmoothTransformation); result.setDevicePixelRatio(dpr); return result;
}

void paint_native_media_badges(QPainter& p,QRect preview,bool high_quality,int video_quality,qint64 ttl_seconds) {
    if(preview.isEmpty()) return; p.save(); p.setRenderHint(QPainter::Antialiasing); p.setRenderHint(QPainter::SmoothPixmapTransform);
    if(high_quality) {
        QFont font("Open Sans"); font.setPixelSize(11); font.setWeight(QFont::DemiBold); const QFontMetrics fm(font); const qreal dpr=p.device()?std::max(1.,p.device()->devicePixelRatioF()):1.;
        const QSize size(fm.horizontalAdvance("HD")+5,fm.height()+1); QImage badge(QSize(qCeil(size.width()*dpr),qCeil(size.height()*dpr)),QImage::Format_ARGB32_Premultiplied); badge.setDevicePixelRatio(dpr); badge.fill(Qt::transparent);
        { QPainter q(&badge); q.setRenderHint(QPainter::Antialiasing); q.setCompositionMode(QPainter::CompositionMode_Source); q.setPen(QPen(Qt::transparent,1)); q.setBrush(native_theme_color("roundedBg",QColor(0,0,0,80))); q.setFont(font); q.drawRoundedRect(QRectF(QPointF(),QSizeF(size)),fm.height()/3.,fm.height()/3.); q.setPen(native_theme_color("roundedFg",Qt::white)); q.drawText(QPointF(2.5,fm.ascent()+.5),"HD"); }
        p.drawImage(QPoint(preview.x()+3,preview.y()+preview.height()-3-size.height()),badge);
    }
    QFont font("Open Sans"); font.setPixelSize(13); p.setFont(font); const QFontMetrics fm(font);
    const auto pill=[&](const QString& text,bool top,bool once) {
        const QSize size=once?QSize(28,28):QSize(fm.horizontalAdvance(text)+16,fm.height()+4); if(preview.width()<2*size.width() || preview.height()<2*size.height()) return;
        const QRect rect(preview.x()+4,top?preview.y()+4:preview.y()+preview.height()-4-size.height(),size.width(),size.height()); p.setPen(Qt::NoPen); p.setBrush(native_theme_color("msgDateImgBg",QColor(0,0,0,100)));
        if(once) { p.drawEllipse(rect); desktop_assets::native_icon("send_media_once",24,native_theme_color("historyFileThumbIconFg",Qt::white)).paint(&p,rect.adjusted(2,2,-2,-2)); }
        else { p.drawRoundedRect(rect,size.height()/2.,size.height()/2.); p.setPen(native_theme_color("msgDateImgFg",Qt::white)); p.drawText(rect,Qt::AlignCenter,text); }
    };
    if(video_quality>0) pill(QString::number(video_quality)+"p",false,false);
    if(ttl_seconds>0) pill(QString::number(ttl_seconds)+"s",true,ttl_seconds==0x7fffffff);
    p.restore();
}

NativeStoryRecentThumbnails::NativeStoryRecentThumbnails(QWidget* parent):QWidget(parent){
    setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_NoSystemBackground);setFocusPolicy(Qt::NoFocus);parent->installEventFilter(this);refreshGeometry();
}
void NativeStoryRecentThumbnails::setPhotos(std::vector<QImage> photos){
    if(photos.size()>3)photos.resize(3);if(photos_==photos)return;photos_=std::move(photos);refreshGeometry();update();
}
void NativeStoryRecentThumbnails::refreshGeometry(){
    const int width=photos_.empty()?0:37+16*(int(photos_.size())-1);if(parentWidget())setGeometry(parentWidget()->width()-15-width,4,width,29);setVisible(!photos_.empty());
}
bool NativeStoryRecentThumbnails::eventFilter(QObject* object,QEvent* event){
    if(object==parentWidget()&&event->type()==QEvent::Resize)refreshGeometry();return QWidget::eventFilter(object,event);
}
void NativeStoryRecentThumbnails::paintEvent(QPaintEvent*){
    if(photos_.empty())return;const auto dpr=devicePixelRatioF();QImage layer(QSize(qCeil(width()*dpr),qCeil(height()*dpr)),QImage::Format_ARGB32_Premultiplied);layer.setDevicePixelRatio(dpr);layer.fill(Qt::transparent);
    QPainter painter(&layer);painter.setRenderHint(QPainter::Antialiasing);painter.setPen(Qt::NoPen);
    for(int i=int(photos_.size())-1;i>=0;--i){
        const QRectF rect(8+i*16,4,21,21);painter.setCompositionMode(QPainter::CompositionMode_Source);painter.setBrush(Qt::transparent);painter.drawEllipse(rect.adjusted(-1.5,-1.5,1.5,1.5));painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        const auto& photo=photos_[i];if(photo.isNull())continue;const int side=photo.width(),skip=std::max((photo.height()-side)/2,0);auto prepared=photo.copy(0,skip,side,side).scaled(QSize(qRound(21*dpr),qRound(21*dpr)),Qt::IgnoreAspectRatio,Qt::SmoothTransformation);prepared.setDevicePixelRatio(dpr);
        prepared=prepared.convertToFormat(QImage::Format_ARGB32_Premultiplied);QImage mask(prepared.size(),QImage::Format_ARGB32_Premultiplied);mask.fill(Qt::transparent);{QPainter round(&mask);round.setRenderHint(QPainter::Antialiasing);round.setPen(Qt::NoPen);round.setBrush(Qt::white);round.drawEllipse(mask.rect());}{QPainter round(&prepared);round.setCompositionMode(QPainter::CompositionMode_DestinationIn);round.drawImage(QRectF(0,0,prepared.width()/dpr,prepared.height()/dpr),mask);}painter.drawImage(rect,prepared);
    }
    painter.end();QPainter target(this);target.drawImage(QPoint(0,0),layer);
}


namespace {
class NativeStorySelectionButton final : public QAbstractButton {
public:
    NativeStorySelectionButton(bool layer,bool cancel,QWidget* parent):QAbstractButton(parent),layer_(layer),cancel_(cancel),ripple_(this){
        setFocusPolicy(Qt::StrongFocus);setCursor(Qt::PointingHandCursor);setFixedSize(cancel?(layer?48:54):(layer?45:46),layer?56:54);
        connect(this,&QAbstractButton::pressed,this,[this]{const auto mask=rippleRect();ripple_.start(mapFromGlobal(QCursor::pos()),mask);});
        connect(this,&QAbstractButton::released,this,[this]{ripple_.stop();});
    }
    QString key;
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF mask=rippleRect();QPainterPath clip;clip.addEllipse(mask);p.save();p.setClipPath(clip);ripple_.paint(p,native_theme_color("windowBgOver",QColor("#f1f1f1")));p.restore();
        const auto color=native_theme_color(isDown()||underMouse()?"boxTitleCloseFgOver":"boxTitleCloseFg",QColor("#888888"));
        const int side=cancel_?32:24,x=cancel_?(layer_?10:11):(layer_?11:10),y=(height()-side)/2;
        const QRect target(isRightToLeft()?width()-x-side:x,y,side,side);
        desktop_assets::native_icon(key,side,color).paint(&p,target);
    }
    void enterEvent(QEnterEvent* event)override{QAbstractButton::enterEvent(event);update();}
    void leaveEvent(QEvent* event)override{QAbstractButton::leaveEvent(event);update();}
    void hideEvent(QHideEvent* event)override{ripple_.clear();QAbstractButton::hideEvent(event);}
private:
    QRectF rippleRect()const{return cancel_?QRectF(6,layer_?8:6,layer_?40:42,layer_?40:42):QRectF(layer_?3:1,layer_?8:6,layer_?40:42,layer_?40:42);}
    bool layer_,cancel_;NativeRippleAnimation ripple_;
};
}

struct NativeStoryFeedbackToast::Impl {
    Impl(NativeStoryFeedbackToast* owner,NativeStoryFeedbackKind value,int count,QWidget* area)
        :q(owner),kind(value),bounds(area?area:owner->parentWidget()),fade(owner),hold(owner),frames(owner){
        font=QFont("Open Sans");font.setPixelSize(13);font.setWeight(QFont::Normal);
        if(count>0)switch(kind){
        case NativeStoryFeedbackKind::Pin:title=count==1?QStringLiteral("Story pinned"):QString("%1 stories pinned").arg(count);body=count==1?"Now it will be always shown on the top.":"Now they will be always shown on the top.";break;
        case NativeStoryFeedbackKind::Unpin:body=count==1?QStringLiteral("Story unpinned."):QString("%1 stories unpinned").arg(count);break;
        case NativeStoryFeedbackKind::PostProfile:title=count==1?QStringLiteral("Story posted to your profile."):QString("%1 stories are posted on your profile.").arg(count);body="Posted stories can be viewed by others on your profile until you remove them.";break;
        case NativeStoryFeedbackKind::Archive:body=count==1?QStringLiteral("This story is hidden from your profile."):QString("%1 stories are hidden from your profile.").arg(count);break;
        }
        icon=kind==NativeStoryFeedbackKind::Pin||kind==NativeStoryFeedbackKind::Unpin;
        duration=kind==NativeStoryFeedbackKind::Pin||kind==NativeStoryFeedbackKind::PostProfile?4000:1500;
        fade.setObjectName("storyFeedbackFade");fade.setEasingCurve(QEasingCurve::Linear);
        QObject::connect(&fade,&QVariantAnimation::valueChanged,q,[this](const QVariant& value){level=value.toReal();q->update();});
        QObject::connect(&fade,&QVariantAnimation::finished,q,[this,guard=QPointer<NativeStoryFeedbackToast>(q)]{if(guard&&hiding){guard->hide();if(guard)guard->deleteLater();}});
        hold.setObjectName("storyFeedbackHold");hold.setSingleShot(true);QObject::connect(&hold,&QTimer::timeout,q,[this]{dismiss();});
        frames.setObjectName("storyFeedbackFrames");frames.setDuration(1967);frames.setEasingCurve(QEasingCurve::Linear);frames.setStartValue(0.);frames.setEndValue(59.);
        QObject::connect(&frames,&QVariantAnimation::valueChanged,q,[this](const QVariant& value){frame=std::clamp(qRound(value.toReal()),0,59);q->update();});
    }
    QString plain()const{return title.isEmpty()?body:title+'\n'+body;}
    int left()const{return icon?44:19;}
    void layout(){
        auto* parent=q->parentWidget();if(!parent)return;
        const QRect area=bounds&&bounds->window()==parent->window()?QRect(bounds->mapTo(parent,QPoint()),bounds->size()):parent->rect();
        const QFontMetricsF metrics(font);lineHeight=qRound(metrics.height());ascent=qRound(metrics.ascent());
        QFont bold(font);bold.setWeight(QFont::DemiBold);const QFontMetricsF boldMetrics(bold);
        int natural=title.isEmpty()?0:qCeil(boldMetrics.horizontalAdvance(title));for(const auto& line:body.split('\n'))natural=std::max(natural,qCeil(metrics.horizontalAdvance(line)));
        const int width=std::min(std::max(0,std::min(320,area.width()-26)),natural+left()+19);
        const int textWidth=std::max(0,width-left()-19);
        QString text=plain();text.replace('\n',QChar::LineSeparator);textLayout=std::make_unique<QTextLayout>(text,font);
        QTextOption option;option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);textLayout->setTextOption(option);
        if(!title.isEmpty()){QTextLayout::FormatRange range;range.start=0;range.length=title.size();range.format.setFontWeight(QFont::DemiBold);textLayout->setFormats({range});}
        int lines=0;textLayout->beginLayout();while(lines<16){auto line=textLayout->createLine();if(!line.isValid())break;line.setLineWidth(textWidth);line.setPosition(QPointF(0,lines*lineHeight+ascent-line.ascent()));++lines;}textLayout->endLayout();
        const int height=13+lines*lineHeight+12;
        textBox=QRect(q->isRightToLeft()?19:left(),13,textWidth,lines*lineHeight);
        iconBox=icon?QRect(q->isRightToLeft()?width-32:12,(height-20)/2,20,20):QRect();
        const QPoint position(area.x()+(area.width()-width)/2,area.y()+(area.height()-height)/2);
        const QPointer<NativeStoryFeedbackToast> guard=q;q->resize(width,height);if(!guard)return;guard->move(position);if(guard)guard->update();
    }
    void start(){
        if(body.isEmpty()||!q->parentWidget()){q->deleteLater();return;}
        q->setAccessibleName(plain());q->setAccessibleDescription("Story action feedback");q->parentWidget()->installEventFilter(q);if(bounds&&bounds!=q->parentWidget())bounds->installEventFilter(q);
        layout();frame=0;
        q->show();q->raise();fade.setDuration(200);fade.setStartValue(0.);fade.setEndValue(1.);fade.start();hold.start(duration);
        if(icon)frames.start();
    }
    void dismiss(){if(hiding)return;const auto from=level;hiding=true;hold.stop();fade.stop();fade.setDuration(1000);fade.setStartValue(from);fade.setEndValue(0.);fade.start();}
    void paintFrame(QPainter& painter){
        painter.setRenderHint(QPainter::Antialiasing);painter.setPen(Qt::NoPen);painter.setBrush(native_theme_color("toastBg",QColor(44,48,51,229)));painter.drawRoundedRect(QRectF(q->rect()),8,8);
        if(icon){const auto image=desktop_assets::native_story_toast_frame(kind==NativeStoryFeedbackKind::Pin,frame,q->devicePixelRatioF());if(!image.isNull())painter.drawImage(iconBox.topLeft(),image);}
        if(textLayout){painter.save();painter.setClipRect(textBox);painter.setPen(native_theme_color("toastFg",Qt::white));textLayout->draw(&painter,textBox.topLeft());painter.restore();}
    }
    NativeStoryFeedbackToast* q;NativeStoryFeedbackKind kind;QPointer<QWidget> bounds;
    QString title,body;QFont font;std::unique_ptr<QTextLayout> textLayout;QRect textBox,iconBox;
    NativeVariantAnimation fade;QTimer hold;NativeVariantAnimation frames;int duration=1500,frame=0,lineHeight=0,ascent=0;bool icon=false,hiding=false;qreal level=0.;
};
NativeStoryFeedbackToast::NativeStoryFeedbackToast(NativeStoryFeedbackKind kind,int count,QWidget* parent,QWidget* bounds)
    :QWidget(parent),impl_(std::make_unique<Impl>(this,kind,count,bounds)){
    setObjectName("storyFeedbackToast");setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_TranslucentBackground);setFocusPolicy(Qt::NoFocus);impl_->start();
}
NativeStoryFeedbackToast::~NativeStoryFeedbackToast()=default;
void NativeStoryFeedbackToast::dismissAnimated(){impl_->dismiss();}
QString NativeStoryFeedbackToast::plainText()const{return impl_->plain();}
QString NativeStoryFeedbackToast::titleText()const{return impl_->title;}
QRect NativeStoryFeedbackToast::textRect()const{return impl_->textBox;}
QRect NativeStoryFeedbackToast::iconRect()const{return impl_->iconBox;}
int NativeStoryFeedbackToast::holdDuration()const{return impl_->duration;}
int NativeStoryFeedbackToast::iconFrame()const{return impl_->frame;}
qreal NativeStoryFeedbackToast::shownLevel()const{return impl_->level;}
bool NativeStoryFeedbackToast::isFadingOut()const{return impl_->hiding;}
void NativeStoryFeedbackToast::paintEvent(QPaintEvent*){
    QPainter painter(this);if(impl_->level>=1.){impl_->paintFrame(painter);return;}
    const int ratio=std::clamp(qCeil(devicePixelRatioF()),1,8);QImage proxy(size()*ratio,QImage::Format_ARGB32_Premultiplied);proxy.setDevicePixelRatio(ratio);proxy.fill(Qt::transparent);
    {QPainter composition(&proxy);impl_->paintFrame(composition);}painter.setOpacity(impl_->level);painter.drawImage(0,0,proxy);
}
void NativeStoryFeedbackToast::changeEvent(QEvent* event){QWidget::changeEvent(event);if(impl_&&(event->type()==QEvent::LayoutDirectionChange||event->type()==QEvent::FontChange||event->type()==QEvent::PaletteChange||event->type()==QEvent::StyleChange))impl_->layout();}
bool NativeStoryFeedbackToast::eventFilter(QObject* object,QEvent* event){if((object==parentWidget()||object==impl_->bounds)&&(event->type()==QEvent::Resize||event->type()==QEvent::Move||event->type()==QEvent::Show))impl_->layout();return QWidget::eventFilter(object,event);}

struct NativeStorySelectionBar::Impl {
    explicit Impl(NativeStorySelectionBar* owner,bool layer):number(owner),q(owner),layer(layer){
        number.setDuration(150);number.setEasingCurve(QEasingCurve::OutCirc);QObject::connect(&number,&QVariantAnimation::valueChanged,q,[this](const QVariant& v){numberProgress=v.toDouble();q->update();});QObject::connect(&number,&QVariantAnimation::finished,q,[this]{if(pendingNumber>=0){const int pending=std::exchange(pendingNumber,-1);setNumber(pending,true);}});
        opacity=new QGraphicsOpacityEffect(q);opacity->setOpacity(1.);q->setGraphicsEffect(opacity);fade=new NativePropertyAnimation(opacity,"opacity",q);fade->setDuration(150);fade->setEasingCurve(QEasingCurve::Linear);
        QObject::connect(fade,&QPropertyAnimation::finished,q,[this]{if(!value.count)q->hide();});
        for(int i=0;i<5;++i){auto* button=new NativeStorySelectionButton(layer,i==0,q);buttons[i]=button;button->setObjectName(QString("storySelectionAction%1").arg(i));QObject::connect(button,&QAbstractButton::clicked,q,[this,i]{if(value.count<=0)return;auto action=i==0?NativeStorySelectionAction::Clear:i==1?NativeStorySelectionAction::Forward:i==2?NativeStorySelectionAction::Delete:i==3?(value.all_in_profile?NativeStorySelectionAction::Archive:NativeStorySelectionAction::PostProfile):(value.any_pinned?NativeStorySelectionAction::Unpin:NativeStorySelectionAction::Pin);const auto callback=q->actionTriggered;if(callback)callback(action);});}
        refresh();
    }
    ~Impl(){number.stop();fade->stop();}
    QFont font()const{QFont result("Open Sans");result.setPixelSize(layer?16:14);result.setWeight(QFont::DemiBold);return result;}
    struct Digit{QChar from,to;int fromWidth=0,toWidth=0;};
    void setNumber(int value,bool animated){
        if(number.state()==QAbstractAnimation::Running&&animated){pendingNumber=value;return;}
        pendingNumber=-1;number.stop();growing=value>numberValue;numberValue=value;
        const QFontMetricsF metrics(font());digitWidth=0;for(auto ch='0';ch!='9';++ch)digitWidth=std::max(digitWidth,qCeil(metrics.horizontalAdvance(QChar(ch))));
        const auto text=value>0?QString::number(value):QString();while(digits.size()<text.size())digits.push_front({});while(digits.size()>text.size()&&digits.front().to.isNull())digits.pop_front();
        fromWidth=toWidth;toWidth=bothWidth=0;bool changed=false;
        for(int i=0;i<digits.size();++i){auto& d=digits[i];d.from=d.to;d.fromWidth=d.toWidth;d.to=text.size()+i<digits.size()?QChar():text[text.size()+i-digits.size()];d.toWidth=d.to.isNull()?0:qCeil(metrics.horizontalAdvance(d.to));changed|=d.from!=d.to;bothWidth+=digitWidth;if(!d.to.isNull())toWidth+=digitWidth;}
        numberProgress=animated&&changed?0.:1.;if(animated&&changed){number.setStartValue(0.);number.setEndValue(1.);number.start();}q->update();
    }
    int numberWidth()const{return qRound(fromWidth+(toWidth-fromWidth)*numberProgress);}
    void paintNumber(QPainter& p,int outerWidth){
        const QFontMetricsF metrics(font());const int ascent=qRound(metrics.ascent()),height=qRound(metrics.height());const int width=numberWidth();int x=(q->isRightToLeft()?outerWidth-width:0)+width-bothWidth;const int fromTop=qRound(height*numberProgress)*(growing?1:-1),toTop=qRound(height*(1.-numberProgress))*(growing?-1:1);const auto opacity=p.opacity();
        for(const auto& d:digits){if(d.from==d.to){p.setOpacity(opacity);if(!d.from.isNull())p.drawText(x+(digitWidth-d.fromWidth)/2,17+ascent,QString(d.from));}else{if(!d.from.isNull()){p.setOpacity(opacity*(1.-numberProgress));p.drawText(x+(digitWidth-d.fromWidth)/2,17+fromTop+ascent,QString(d.from));}if(!d.to.isNull()){p.setOpacity(opacity*numberProgress);p.drawText(x+(digitWidth-d.toWidth)/2,17+toTop+ascent,QString(d.to));}}x+=digitWidth;}p.setOpacity(opacity);
    }
    void refresh(){
        const std::array<QString,5> keys={"story_select_close","story_select_forward","story_select_delete",display.all_in_profile?"archive":"story_select_profile",display.any_pinned?"unpin":"pin"};
        const std::array<QString,5> labels={"Clear Selection","Forward Selected","Delete Selected",display.all_in_profile?"Archive Story":"Post to Profile",display.any_pinned?"Unpin":"Pin"};
        for(int i=0;i<5;++i){buttons[i]->key=keys[i];buttons[i]->setAccessibleName(labels[i]);buttons[i]->setToolTip(labels[i]);buttons[i]->update();}
        buttons[0]->setVisible(display.count>0);buttons[1]->setVisible(display.count==1&&display.can_forward);buttons[2]->setVisible(display.count>0&&display.can_delete);buttons[3]->setVisible(display.count>0&&display.can_manage);buttons[4]->setVisible(display.count>0&&display.can_manage&&display.can_toggle_pin);
        const auto place=[this](QWidget* w,int x){w->move(q->isRightToLeft()?q->width()-x-w->width():x,0);};place(buttons[0],0);int right=layer?6:4;
        for(int i:{2,3,4,1})if(!buttons[i]->isHidden()){place(buttons[i],q->width()-right-buttons[i]->width());right+=buttons[i]->width();}
        text=QRect(buttons[0]->width(),0,std::max(0,q->width()-buttons[0]->width()-right),56);if(q->isRightToLeft())text.moveLeft(q->width()-text.x()-text.width());
    }
    NativeVariantAnimation number;QList<Digit> digits;int numberValue=0,pendingNumber=-1,digitWidth=0,fromWidth=0,toWidth=0,bothWidth=0;double numberProgress=1.;bool growing=false;
    NativeStorySelectionBar* q;bool layer;NativeStorySelectionState value,display;std::array<NativeStorySelectionButton*,5> buttons{};QRect text;QGraphicsOpacityEffect* opacity=nullptr;NativePropertyAnimation* fade=nullptr;
};
NativeStorySelectionBar::NativeStorySelectionBar(bool layer,QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>(this,layer)){
    setObjectName("storyGridSelectionBar");setFixedHeight(56);resize(parent?parent->width():392,56);setAccessibleName("Selected Stories");if(parent)parent->installEventFilter(this);hide();
}
NativeStorySelectionBar::~NativeStorySelectionBar()=default;
NativeStorySelectionState NativeStorySelectionBar::state()const{return impl_->value;}
QRect NativeStorySelectionBar::actionRect(NativeStorySelectionAction action)const{
    if(!impl_->value.count)return {};
    const int i=action==NativeStorySelectionAction::Clear?0:action==NativeStorySelectionAction::Forward?1:action==NativeStorySelectionAction::Delete?2:action==NativeStorySelectionAction::PostProfile||action==NativeStorySelectionAction::Archive?3:4;
    return impl_->buttons[i]->isHidden()?QRect():impl_->buttons[i]->geometry();
}
void NativeStorySelectionBar::setState(NativeStorySelectionState value,bool animated){
    auto& i=*impl_;const bool was=i.value.count>0;value.count=std::clamp(value.count,0,100);if(value.count>0&&(value.count!=i.display.count||!animated))i.setNumber(value.count,animated);i.value=value;if(value.count>0)i.display=value;i.refresh();setAccessibleDescription(QString::number(value.count)+" selected stories");update();const bool shown=value.count>0;
    if(was==shown&&(!shown||!isHidden()))return;
    i.fade->stop();if(shown){i.opacity->setOpacity(animated?0.:1.);show();raise();}
    if(animated&&parentWidget()&&parentWidget()->isVisible()){i.fade->setStartValue(i.opacity->opacity());i.fade->setEndValue(shown?1.:0.);i.fade->start();}else{i.opacity->setOpacity(shown?1.:0.);setVisible(shown);}
}
void NativeStorySelectionBar::paintEvent(QPaintEvent*){
    auto& i=*impl_;QPainter p(this);p.fillRect(rect(),native_theme_color(i.layer?"boxBg":"windowBg",Qt::white));const auto font=i.font();p.setFont(font);p.setPen(native_theme_color(i.layer?"boxTitleFg":"windowBoldFg",QColor("#222222")));p.setClipRect(i.text);p.translate(i.text.topLeft());i.paintNumber(p,i.text.width());const QFontMetricsF metrics(font);const auto after=metrics.elidedText(i.display.count==1?" Story":" Stories",Qt::ElideRight,std::max(0,i.text.width()-i.numberWidth()));p.drawText(isRightToLeft()?i.text.width()-i.numberWidth()-qCeil(metrics.horizontalAdvance(after)):i.numberWidth(),17+qRound(metrics.ascent()),after);
}
void NativeStorySelectionBar::resizeEvent(QResizeEvent* event){QWidget::resizeEvent(event);impl_->refresh();}
void NativeStorySelectionBar::changeEvent(QEvent* event){QWidget::changeEvent(event);if(event->type()==QEvent::LayoutDirectionChange||event->type()==QEvent::PaletteChange||event->type()==QEvent::StyleChange){impl_->refresh();update();}}
bool NativeStorySelectionBar::eventFilter(QObject* watched,QEvent* event){if(watched==parentWidget()&&event->type()==QEvent::Resize){resize(parentWidget()->width(),56);move(0,0);}return QWidget::eventFilter(watched,event);}

struct NativeStoryAlbumTabs::Impl {
    NativeStoryAlbumTabs* q;std::vector<NativeStoryAlbumTab> tabs;std::vector<QRect> rects;QString active;int full=0,hover=-1,pressed=-1,from=-1,to=-1;double scroll=0,startScroll=0;QPoint start,mouse;bool dragging=false,reorder=false;std::optional<Qt::Orientation> locked;QElapsedTimer elapsed;QTimer tick;NativeVariantAnimation scrollMotion,shiftMotion;std::vector<double> shifts,shiftFrom,shiftTo;
    explicit Impl(NativeStoryAlbumTabs* owner):q(owner),tick(owner),scrollMotion(owner),shiftMotion(owner){elapsed.start();tick.setInterval(16);QObject::connect(&tick,&QTimer::timeout,q,[this]{if(from>=0&&dragging){const int edge=std::clamp(mouse.x()<0?mouse.x():mouse.x()>q->width()?mouse.x()-q->width():0,-50,50);const auto old=scroll;scroll=std::clamp(scroll+edge*.1,0.,double(maxScroll()));start.rx()+=qRound(old-scroll);}q->update();});scrollMotion.setDuration(150);scrollMotion.setEasingCurve(QEasingCurve::OutCirc);QObject::connect(&scrollMotion,&QVariantAnimation::valueChanged,q,[this](const QVariant& value){scroll=value.toDouble();q->update();});shiftMotion.setDuration(150);QObject::connect(&shiftMotion,&QVariantAnimation::valueChanged,q,[this](const QVariant& value){const auto t=value.toDouble();for(std::size_t i=0;i<shifts.size();++i)if(!(dragging&&int(i)==from))shifts[i]=shiftFrom[i]+(shiftTo[i]-shiftFrom[i])*t;q->update();});native_animation_watch(q,[this]{updateTimer();q->update();});}
    QStringList label_titles;
    qreal label_dpr = 0.;
    std::vector<std::unique_ptr<QTextDocument>> labels;

    ~Impl(){tick.stop();}
    QFont font()const{QFont f("Open Sans");f.setPixelSize(13);f.setWeight(QFont::DemiBold);return f;}

    void prepare_labels() {
        QStringList titles;
        for (const auto& tab : tabs) {
            titles.push_back(tab.title);
        }
        const auto dpr = q->devicePixelRatioF();
        if (titles == label_titles && dpr == label_dpr) {
            return;
        }
        label_titles = std::move(titles);
        label_dpr = dpr;
        labels.clear();
        for (const auto& title : label_titles) {
            const auto view = QStringView(title);
            bool has_emoji = false;
            for (int position = 0; position < title.size(); ++position) {
                if (desktop_assets::native_emoji_length(view.mid(position))) {
                    has_emoji = true;
                    break;
                }
            }
            std::unique_ptr<QTextDocument> label;
            if (has_emoji) {
                label = std::make_unique<QTextDocument>();
                label->setDocumentMargin(0.);
                label->setDefaultFont(font());
                auto option = label->defaultTextOption();
                option.setWrapMode(QTextOption::NoWrap);
                label->setDefaultTextOption(option);
                label->setPlainText(title);
                rich_render_native_emoji(*label, dpr);
                label->adjustSize();
            }
            labels.push_back(std::move(label));
        }
    }

    void paint_label(QPainter& painter, int index, const QRect& box, const QColor& color) const {
        if (const auto& label = labels[index]) {
            painter.translate(box.x() + 8, box.y() + (box.height() - label->size().height()) / 2.);
            QAbstractTextDocumentLayout::PaintContext context;
            context.palette.setColor(QPalette::Text, color);
            label->documentLayout()->draw(&painter, context);
        } else {
            painter.drawText(QPoint(box.x() + 8, box.y() + 2 + QFontMetrics(font()).ascent()), tabs[index].title);
        }
    }
    int maxScroll()const{return std::max(0,full-q->width());}
    int shift()const{return qRound(scroll)-(full<q->width()?(q->width()-full)/2:0);}
    void geometry() {
        prepare_labels();
        rects.clear();
        int x = 20;
        const QFontMetrics fm(font());
        const QFontMetricsF metrics(font());
        for (std::size_t index = 0; index < tabs.size(); ++index) {
            const auto width = qCeil(labels[index] ? labels[index]->idealWidth()
                : metrics.horizontalAdvance(tabs[index].title)) + 16;
            rects.push_back({x, 8, width, fm.height() + 4});
            x += width + 2;
        }
        full = tabs.empty() ? 0 : x - 2 + 20;
        scroll = std::clamp(scroll, 0., double(maxScroll()));
        shifts.resize(tabs.size());
        q->setFixedHeight(tabs.empty() ? 0 : fm.height() + 20);
    }
    int hit(QPoint point)const{point.rx()+=shift();for(int i=0;i<int(rects.size());++i)if(rects[i].contains(point))return i;return -1;}
    void animateShifts(std::vector<double> target){if(target==shiftTo&&shiftMotion.state()==QAbstractAnimation::Running)return;shiftMotion.stop();shiftFrom=shifts;shiftTo=std::move(target);shiftMotion.setStartValue(0.);shiftMotion.setEndValue(1.);if(q->isVisible()&&native_animation_allowed(NativeAnimationCategory::Interface))shiftMotion.start();else{shifts=shiftTo;q->update();}}
    void updateTimer(){const bool edge=from>=0&&dragging&&(mouse.x()<0||mouse.x()>q->width());const bool shake=reorder&&native_animation_allowed(NativeAnimationCategory::Interface);if(q->isVisible()&&(edge||shake))tick.start();else tick.stop();}
    void cancel(){pressed=from=to=-1;dragging=false;animateShifts(std::vector<double>(tabs.size()));updateTimer();}
    void ensureActive(){const auto i=std::find_if(tabs.begin(),tabs.end(),[&](const auto& tab){return tab.id==active;});if(i==tabs.end())return;const auto rect=rects[i-tabs.begin()];const int added=std::max(std::min(q->width()/8,(q->width()-rect.width())/2),0);if(scroll+q->width()<rect.right()+1+added||scroll+added>rect.left()){scrollMotion.stop();scrollMotion.setStartValue(scroll);scrollMotion.setEndValue(std::clamp(rect.x()+rect.width()/2-q->width()/2,0,maxScroll()));scrollMotion.start();}}
};
NativeStoryAlbumTabs::NativeStoryAlbumTabs(QWidget* parent):QWidget(parent),impl_(std::make_unique<Impl>(this)){setMouseTracking(true);setFocusPolicy(Qt::StrongFocus);setAccessibleName("Story albums");}
NativeStoryAlbumTabs::~NativeStoryAlbumTabs()=default;
const std::vector<NativeStoryAlbumTab>& NativeStoryAlbumTabs::tabs()const{return impl_->tabs;}
QRect NativeStoryAlbumTabs::tabRect(const QString& id)const{const auto& d=*impl_;for(int i=0;i<int(d.tabs.size());++i)if(d.tabs[i].id==id)return d.rects[i].translated(-d.shift(),0);return {};}
bool NativeStoryAlbumTabs::reorderEnabled()const{return impl_->reorder;}
void NativeStoryAlbumTabs::setTabs(std::vector<NativeStoryAlbumTab> tabs,QString active){auto& d=*impl_;if(d.tabs!=tabs){d.cancel();d.shiftMotion.stop();d.tabs=std::move(tabs);d.shifts.assign(d.tabs.size(),0.);d.shiftTo=d.shifts;d.hover=-1;d.geometry();}if(d.active!=active){d.active=std::move(active);d.ensureActive();}update();}
void NativeStoryAlbumTabs::setReorderEnabled(bool enabled){auto& d=*impl_;if(d.reorder==enabled)return;d.cancel();d.reorder=enabled;d.elapsed.restart();d.updateTimer();update();if(!enabled&&reorderFinished)reorderFinished();}
void NativeStoryAlbumTabs::resizeEvent(QResizeEvent* event){QWidget::resizeEvent(event);impl_->geometry();impl_->ensureActive();}
void NativeStoryAlbumTabs::mousePressEvent(QMouseEvent* event){auto& d=*impl_;if(event->button()!=Qt::LeftButton||!isEnabled())return;d.cancel();d.hover=d.pressed=d.hit(event->position().toPoint());d.start=d.mouse=event->position().toPoint();d.startScroll=d.scroll;d.scrollMotion.stop();if(d.reorder&&d.pressed>=0&&!d.tabs[d.pressed].pinned)d.from=d.to=d.pressed;event->accept();}
void NativeStoryAlbumTabs::mouseMoveEvent(QMouseEvent* event){auto& d=*impl_;d.mouse=event->position().toPoint();if(d.pressed>=0&&(event->buttons()&Qt::LeftButton)){if(!d.dragging&&std::abs(d.mouse.x()-d.start.x())>QApplication::startDragDistance()){d.dragging=true;d.start.rx()+=(d.mouse.x()>d.start.x()?1:-1)*QApplication::startDragDistance();}if(d.dragging){if(d.from>=0){const int delta=d.mouse.x()-d.start.x(),middle=d.rects[d.from].center().x()+delta;d.to=d.from;if(delta>0){for(int i=d.from+1;i<int(d.tabs.size())&&!d.tabs[i].pinned;++i)if(middle>=d.rects[i].center().x())d.to=i;}else for(int i=d.from-1;i>=0&&!d.tabs[i].pinned;--i)if(middle<d.rects[i].center().x())d.to=i;std::vector<double> targets(d.tabs.size());for(int i=std::min(d.from,d.to);i<=std::max(d.from,d.to);++i)if(i!=d.from)targets[i]=d.to>d.from?-d.rects[d.from].width():d.rects[d.from].width();d.animateShifts(std::move(targets));d.shifts[d.from]=delta;d.updateTimer();}else if(!d.reorder)d.scroll=std::clamp(d.startScroll+d.start.x()-d.mouse.x(),0.,double(d.maxScroll()));update();event->accept();return;}}d.hover=d.hit(d.mouse);setCursor(d.hover>=0?Qt::PointingHandCursor:Qt::ArrowCursor);QWidget::mouseMoveEvent(event);}
void NativeStoryAlbumTabs::mouseReleaseEvent(QMouseEvent* event){auto& d=*impl_;if(event->button()!=Qt::LeftButton)return;const int pressed=d.pressed,from=d.from,to=d.to;const bool drag=d.dragging;std::vector<QRect> previous;for(int i=0;i<int(d.rects.size());++i)previous.push_back(d.rects[i].translated(qRound(d.shifts[i]),0));d.cancel();if(d.reorder&&drag&&from>=0&&to>=0&&from!=to){auto item=std::move(d.tabs[from]);auto old=previous[from];d.tabs.erase(d.tabs.begin()+from);previous.erase(previous.begin()+from);d.tabs.insert(d.tabs.begin()+to,std::move(item));previous.insert(previous.begin()+to,old);d.geometry();for(int i=0;i<int(d.rects.size());++i)d.shifts[i]=previous[i].x()-d.rects[i].x();d.animateShifts(std::vector<double>(d.tabs.size()));QStringList ids;for(const auto& tab:d.tabs)if(!tab.pinned)ids.push_back(tab.id);if(reordered)reordered(ids);}else if(!drag&&!(d.reorder&&from>=0)&&pressed>=0&&pressed==d.hit(event->position().toPoint())&&activated)activated(d.tabs[pressed].id);event->accept();}
void NativeStoryAlbumTabs::wheelEvent(QWheelEvent* event){auto& d=*impl_;if(d.reorder){event->ignore();return;}const QPointF delta=event->device()->capabilities().testFlag(QInputDevice::Capability::PixelScroll)?QPointF(event->pixelDelta()):QPointF(event->angleDelta())*QApplication::wheelScrollLines()/6.;const bool horizontal=std::abs(delta.x())>std::abs(delta.y());if(event->phase()==Qt::NoScrollPhase||event->phase()==Qt::ScrollBegin)d.locked.reset();else if(!d.locked)d.locked=horizontal?Qt::Horizontal:Qt::Vertical;if(horizontal){if(d.locked==Qt::Vertical){event->ignore();return;}event->accept();}else{if(d.locked==Qt::Horizontal)event->accept();else event->ignore();return;}d.scrollMotion.stop();d.scroll=std::clamp(d.scroll-delta.x(),0.,double(d.maxScroll()));update();}

void NativeStoryAlbumTabs::contextMenuEvent(QContextMenuEvent* event){const int i=impl_->hit(event->pos());if(i>=0&&contextMenuRequested)contextMenuRequested(impl_->tabs[i].id,event->globalPos());}
void NativeStoryAlbumTabs::keyPressEvent(QKeyEvent* event){if(event->key()==Qt::Key_Escape&&reorderEnabled()){setReorderEnabled(false);event->accept();return;}QWidget::keyPressEvent(event);}
void NativeStoryAlbumTabs::hideEvent(QHideEvent* event){if(impl_->reorder)setReorderEnabled(false);impl_->cancel();impl_->tick.stop();QWidget::hideEvent(event);}
void NativeStoryAlbumTabs::changeEvent(QEvent* event) {
    if (event->type() == QEvent::EnabledChange && !isEnabled()) {
        impl_->cancel();
    }
    QWidget::changeEvent(event);
    if (event->type() == QEvent::DevicePixelRatioChange) {
        impl_->geometry();
        impl_->ensureActive();
    }
    update();
}
void NativeStoryAlbumTabs::paintEvent(QPaintEvent*){const auto& d=*impl_;QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setFont(d.font());const auto bg=native_theme_color("boxDividerBg",QColor("#f1f1f1"));p.fillRect(rect(),bg);const auto now=d.elapsed.elapsed();for(int i=0;i<int(d.tabs.size());++i){p.save();auto box=d.rects[i].translated(-d.shift()+qRound(d.shifts[i]),0);if(d.reorder&&!d.tabs[i].pinned&&native_animation_allowed(NativeAnimationCategory::Interface)){const auto diff=now+(i%2?0:200);const double x=(diff%480)/480.,y=(diff%400)/400.;const auto triangle=[](double t,double step){return t<step?.5*t/step:t<2*step?.5*(2-t/step):t<3*step?-.5*(t/step-2):t<4*step?-.5*(4-t/step):0.;};p.translate(triangle(x,.2),triangle(y,.25));}const bool active=d.tabs[i].id==d.active;if(active){p.setPen(Qt::NoPen);p.setBrush(native_theme_color("windowBgRipple",QColor("#e5e5e5")));p.drawRoundedRect(box,box.height()/2.,box.height()/2.);}p.setPen(native_theme_color(active?"windowBoldFg":"windowSubTextFg",active?Qt::black:Qt::gray));d.paint_label(p,i,box,p.pen().color());p.restore();}if(d.maxScroll()){const int scale=std::clamp(qCeil(devicePixelRatioF()),1,3);auto fade=desktop_assets::native_mask_image("notification_fade",scale,bg);if(!fade.isNull()){fade.setDevicePixelRatio(scale);const int w=fade.width()/scale;for(bool left:{false,true}){p.save();p.setOpacity(std::clamp((left?d.scroll:d.maxScroll()-d.scroll)/(w*.5),0.,1.));if(left){p.translate(w,0);p.scale(-1,1);}else p.translate(width()-w,0);p.drawImage(QRectF(0,0,w,height()),fade);p.restore();}}}}


namespace {
struct NativeOverviewCheckIcon {void paint(QPainter& p,int x,int y,int)const{const int scale=std::clamp(qCeil(p.device()->devicePixelRatioF()),1,3);auto image=desktop_assets::native_mask_image("story_grid_check",scale,native_theme_color("overviewCheckFgActive",Qt::white));image.setDevicePixelRatio(scale);p.drawImage(QPoint(x+4,y+8),image);}};
struct NativeOverviewCheckStyle {int size=29,width=2;double bgDuration=.75,fgDuration=1.;QColor border,bgActive;NativeOverviewCheckIcon check;};
struct NativeOverviewCheckFrames {bool displayInactive=false;QPixmap outerWide,inner,check,inactiveBg,inactiveFg;std::array<QPixmap,23> frames;QString key;};
struct NativeOverviewCheckOwner : QObject {using QObject::QObject;std::array<NativeOverviewCheckFrames,2> styles;};
QPixmap native_overview_check_outer(const NativeOverviewCheckStyle *st,qreal dpr) {
	const auto size = st->size;
	const auto wideSize = size * 3;
	auto result = QImage(
		QSize(wideSize, wideSize) * dpr,
		QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(dpr);
	result.fill(Qt::transparent);
	{
		auto p = QPainter(&result);
		p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::SmoothPixmapTransform);

		p.setPen(Qt::NoPen);
		p.setBrush(st->border);
		const auto half = st->width / 2.;
		p.drawEllipse(QRectF(
			(wideSize - size) / 2 - half,
			(wideSize - size) / 2 - half,
			size + 2. * half,
			size + 2. * half));
	}
	return QPixmap::fromImage(std::move(result));
}

QPixmap native_overview_check_inner(const NativeOverviewCheckStyle *st, bool displayInactive,qreal dpr) {
	const auto size = st->size;
	auto result = QImage(
		QSize(size, size) * dpr,
		QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(dpr);
	result.fill(Qt::transparent);
	{
		auto p = QPainter(&result);
		p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::SmoothPixmapTransform);

		p.setPen(Qt::NoPen);
		p.setBrush(st->bgActive);
		const auto half = st->width / 2.;
		p.drawEllipse(QRectF(
			displayInactive ? 0. : half,
			displayInactive ? 0. : half,
			size - (displayInactive ? 0. : 2. * half),
			size - (displayInactive ? 0. : 2. * half)));
	}
	return QPixmap::fromImage(std::move(result));
}

QPixmap native_overview_check_icon(const NativeOverviewCheckStyle *st,qreal dpr) {
	const auto size = st->size;
	auto result = QImage(
		QSize(size, size) * dpr,
		QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(dpr);
	result.fill(Qt::transparent);
	{
		auto p = QPainter(&result);
		st->check.paint(p, 0, 0, size);
	}
	return QPixmap::fromImage(std::move(result));
}

QRect native_overview_check_rect(
		const NativeOverviewCheckStyle *st,
		int x,
		int y,
		double scale) {
	auto iconSizeFull = 3 * st->size;
	auto iconSize = int(qRound(iconSizeFull * scale));
	if (iconSize % 2 != iconSizeFull % 2) {
		++iconSize;
	}
	auto iconShift = (iconSizeFull - iconSize) / 2;
	auto iconLeft = x - (3 - 1) * st->size / 2 + iconShift;
	auto iconTop = y - (3 - 1) * st->size / 2 + iconShift;
	return QRect(iconLeft, iconTop, iconSize, iconSize);
}

QPixmap native_overview_check_frame(
		const NativeOverviewCheckStyle *st,
		const NativeOverviewCheckFrames &frames,
		double progress,qreal dpr) {
	const auto size = st->size;
	const auto wideSize = size * 3;
	const auto skip = (wideSize - size) / 2;
	auto result = QImage(wideSize * dpr, wideSize * dpr, QImage::Format_ARGB32_Premultiplied);
	result.setDevicePixelRatio(dpr);
	result.fill(Qt::transparent);

	const auto roundProgress = (progress >= st->bgDuration)
		? 1.
		: (progress / st->bgDuration);
	const auto checkProgress = (1. - progress >= st->fgDuration)
		? 0.
		: (1. - (1. - progress) / st->fgDuration);
	{
		auto p = QPainter(&result);
		p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::SmoothPixmapTransform);

		if (!frames.displayInactive) {
			const auto outerMaxScale = (size - st->width) / double(size);
			const auto outerScale = roundProgress
				+ (1. - roundProgress) * outerMaxScale;
			const auto outerTo = native_overview_check_rect(st, skip, skip, outerScale);
			const auto outerFrom = QRect(
				QPoint(0, 0),
				QSize(wideSize, wideSize) * dpr);
			p.drawPixmap(outerTo, frames.outerWide, outerFrom);
		}
		p.drawPixmap(skip, skip, frames.inner);

		const auto divider = checkProgress * st->size;
		const auto checkTo = QRect(skip, skip, divider, st->size);
		const auto checkFrom = QRect(
			QPoint(0, 0),
			QSize(divider, st->size) * dpr);
		p.drawPixmap(checkTo, frames.check, checkFrom);

		p.setCompositionMode(QPainter::CompositionMode_Source);
		p.setPen(Qt::NoPen);
		p.setBrush(Qt::transparent);
		const auto remove = size * (1. - roundProgress);
		p.drawEllipse(QRectF(
			(wideSize - remove) / 2.,
			(wideSize - remove) / 2.,
			remove,
			remove));
	}
	return QPixmap::fromImage(std::move(result));
}


NativeOverviewCheckFrames& native_overview_check_cache(const NativeOverviewCheckStyle& style,qreal dpr,bool selecting){
    static QPointer<NativeOverviewCheckOwner> owner;if(!owner)owner=new NativeOverviewCheckOwner(qApp);auto& cache=owner->styles[selecting?1:0];const auto fg=native_theme_color("overviewCheckFgActive",Qt::white),bg=native_theme_color("overviewCheckBg",QColor(0,0,0,64));const auto key=QString::number(dpr,'g',16)+style.border.name(QColor::HexArgb)+style.bgActive.name(QColor::HexArgb)+fg.name(QColor::HexArgb)+bg.name(QColor::HexArgb);
    if(cache.key!=key){cache={};cache.key=key;cache.displayInactive=selecting;cache.outerWide=native_overview_check_outer(&style,dpr);cache.inner=native_overview_check_inner(&style,selecting,dpr);cache.check=native_overview_check_icon(&style,dpr);
        if(selecting){QImage image(int(87*dpr),int(87*dpr),QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(dpr);image.fill(Qt::transparent);auto foreground=image;{QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::SmoothPixmapTransform);p.setPen(Qt::NoPen);p.setBrush(bg);p.drawEllipse(QRect(29,29,29,29));}{QPainter p(&foreground);p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::SmoothPixmapTransform);p.setPen(QPen(style.border,2));p.setBrush(Qt::NoBrush);p.drawEllipse(QRect(29,29,29,29));}cache.inactiveBg=QPixmap::fromImage(image);cache.inactiveFg=QPixmap::fromImage(foreground);}}
    return cache;
}
}
void paint_native_story_overview_check(QPainter& painter,QPoint position,double progress,bool selecting,double pressed){
    progress=std::clamp(progress,0.,1.);if(progress<=0.&&!selecting)return;const auto dpr=painter.device()?painter.device()->devicePixelRatioF():1.;const NativeOverviewCheckStyle style{29,2,.75,1.,native_theme_color("overviewCheckBorder",Qt::white),native_theme_color("overviewCheckBgActive",QColor("#40a7e3")),{}};auto& cache=native_overview_check_cache(style,dpr,selecting);const auto dest=native_overview_check_rect(&style,position.x(),position.y(),1.-.2*std::clamp(pressed,0.,1.));const QRect source(0,0,int(87*dpr),int(87*dpr));painter.save();painter.setRenderHint(QPainter::Antialiasing);painter.setRenderHint(QPainter::SmoothPixmapTransform);if(selecting)painter.drawPixmap(dest,cache.inactiveBg,source);if(progress>0.){const int frame=qRound(progress*22);auto& pixmap=cache.frames[frame];if(pixmap.isNull())pixmap=native_overview_check_frame(&style,cache,frame/22.,dpr);painter.drawPixmap(dest,pixmap,source);}if(selecting)painter.drawPixmap(dest,cache.inactiveFg,source);painter.restore();
}

} // namespace telegram_like::client::app_desktop
