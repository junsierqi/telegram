#pragma once

#include <QColor>
#include <QImage>
#include <QPainterPath>
#include <QString>
#include <QObject>
#include <QTimer>
#include <QElapsedTimer>
#include <QWidget>
#include <QPushButton>
#include <memory>
#include <deque>
#include <vector>
#include <QStringList>
#include <functional>
#include <optional>

namespace telegram_like::client::app_desktop {

struct NativeQrGiftLook {
    quint64 id=0;
    QString model,pattern;
    QColor patternColor;
    explicit operator bool()const{return id!=0;}
    bool operator==(const NativeQrGiftLook&)const=default;
};
struct NativePeerQrAppearance {
    QColor edge{0x0e,0x0f,0x0f};
    QColor center{0x36,0x37,0x38};
    QStringList emoji;
    NativeQrGiftLook gift;
    bool operator==(const NativePeerQrAppearance&)const=default;
};

enum class NativeQrThemeKind {Default,Backdrop,Gift};
struct NativeQrThemeKey {
    NativeQrThemeKind kind=NativeQrThemeKind::Default;
    int id=0;
    quint64 gift=0;
    QStringList emoji;
    bool operator==(const NativeQrThemeKey&)const=default;
};
struct NativeQrSwatch {
    NativeQrThemeKey key;
    NativePeerQrAppearance appearance;
    bool operator==(const NativeQrSwatch&)const=default;
};
struct NativeQrAppearanceState {
    std::vector<NativeQrSwatch> swatches;
    std::optional<NativeQrSwatch> current,served,chosen,pending;
    std::optional<NativeQrThemeKey> saving;
    QStringList emojiPicks;
    bool canSave=false,shown=false;
};

// A pick previews; closing a panel/box invokes save(). Requests retain the
// primary API's per-peer ordering rather than racing two appearance writes.
class NativeQrAppearanceController final : public QObject {
public:
    explicit NativeQrAppearanceController(QObject* parent=nullptr):QObject(parent){}
    std::function<bool()> contextValid;
    std::function<void(const NativeQrAppearanceState&)> changed;
    std::function<void(quint64,const NativeQrThemeKey&)> requestSave;
    std::function<void(QString)> notice;
    void setCatalog(std::vector<NativeQrSwatch> swatches);
    void setServed(NativeQrSwatch swatch,bool kept=false);
    void setCanSave(bool can);
    void markShown();
    void chooseBackdrop(const NativeQrThemeKey& key);
    void toggleEmoji(QString key);
    void chooseGift(NativeQrSwatch swatch);
    void revert();
    void save();
    void completeSave(quint64 ticket,bool success,QString error={});
    NativeQrAppearanceState value()const{return value_;}
private:
    struct Save {quint64 ticket=0;NativeQrSwatch swatch;};
    bool current();
    void publish();
    void applyServed(const NativeQrSwatch& swatch);
    void dispatchNext();
    NativeQrAppearanceState value_;
    std::deque<Save> queue_;
    std::optional<Save> active_;
    quint64 serial_=0;
    bool invalidated_=false;
};
struct NativePeerQrColors {QColor ink,foreground,control,glass;bool operator==(const NativePeerQrColors&)const=default;};
struct NativePeerQrImageRequest {
    QString link,label;
    NativePeerQrAppearance appearance;
    int scale=4;
    // A laid-out card retains its screen line breaks when exported.
    bool keepScreenLines=true;
};

// Sandbox source backing scale: ceil display DPR and clamp to1..3.
int native_peer_qr_device_ratio(qreal ratio);
NativePeerQrColors native_peer_qr_colors(const NativePeerQrAppearance& appearance);
QImage native_peer_qr_export_image(const NativePeerQrImageRequest& request);

// A null frame means media is not ready. The host calls repaint when readiness
// changes; firstFrame is used for deterministic export, paused for power saving.
struct NativeQrArtSource {
    using Frame=std::function<QImage(QString,int,qint64,bool,bool,QColor)>;
    Frame emoji,model,pattern;
};
struct NativeQrControlShape {
    QPainterPath path;
    double opacity=1.;
    bool fading=false;
};

// Native card/backdrop surface. Original drawing primitives are shared with
// image export; geometry belongs to the surrounding source-style box.
class NativePeerQrSurface final : public QWidget {
public:
    explicit NativePeerQrSurface(QWidget* parent=nullptr);
    ~NativePeerQrSurface() override;
    void setContent(QString link,QString label,bool countdown=false);
    void setCardGeometry(QRect card);
    void setCardPlacement(QPointF topLeft,double scale=1.);
    void resetCardPlacement();
    void setAppearance(NativePeerQrAppearance appearance);
    void setArtSource(NativeQrArtSource source);
    void setControlShapes(std::function<std::vector<NativeQrControlShape>()> source);
    void setAnimationsEnabled(bool enabled);
    void setAnimationOptions(bool interface,bool background,bool emoji,bool gifts);
    NativePeerQrAppearance appearance()const;
    NativePeerQrColors displayColors()const;
    std::function<void()> colorsChanged;
    QImage exportImage()const;
    std::function<QImage()> prepareExportImage()const;
    QStringList fittedLines()const;
    QRect cardGeometry()const;
protected:
    void paintEvent(QPaintEvent*) override;
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
private:
    friend struct NativeQrSurfaceEffects;
    void prepareBackdrop();
    void refreshCard();
    void refreshLabel(bool animated=false);
    void animate();
    struct State;
    std::unique_ptr<State> state_;
};

enum class NativeQrPrivacy {Nobody,Contacts,Everyone};
enum class NativeOwnQrLinkKind {Contact,Phone,Username};
struct NativeOwnQrInput {
    QString username,usernameLink,phone,phoneLabel,phoneLink;
    std::optional<NativeQrPrivacy> phonePrivacy,addedByPhonePrivacy;
};
struct NativeOwnQrLink {
    NativeOwnQrLinkKind kind=NativeOwnQrLinkKind::Contact;
    QString link,label,error;
    qint64 expires=0;
    quint64 epoch=0;
    bool pending=false;
    bool usable(qint64 nowSeconds)const{return !pending&&error.isEmpty()&&!link.isEmpty()&&(!expires||expires>nowSeconds);}
};

// GUI-thread adaptation of OwnQrLinkState. Expiry is functional, independent
// of decorative animation settings. A ticket rejects superseded responses.
class NativeOwnQrLinkController final : public QObject {
public:
    explicit NativeOwnQrLinkController(QObject* parent=nullptr);
    std::function<bool()> contextValid;
    std::function<qint64()> nowMilliseconds;
    std::function<void(quint64)> requestContact;
    std::function<void(const NativeOwnQrLink&)> changed;
    void updateInput(NativeOwnQrInput input);
    void complete(quint64 ticket,QString link,qint64 expires);
    void fail(quint64 ticket,QString error);
    void poll();
    NativeOwnQrLink value()const{return value_;}
    quint64 activeTicket()const{return pendingTicket_;}
    int nextTickInterval()const{return timer_.interval();}
private:
    bool current();
    void request();
    void publish(NativeOwnQrLink value);
    void schedule();
    qint64 now()const;
    NativeOwnQrInput input_;
    NativeOwnQrLink value_;
    QTimer timer_;
    quint64 serial_=0,pendingTicket_=0;
    bool contact_=false,failed_=false,invalidated_=false;
};

enum class NativeFreeQrMode {Fee,Temporary,Permanent};
enum class NativeFreeQrRequest {Temporary,ResetTemporary,Permanent,ResetPermanent};
struct NativeFreeQrState {
    NativeFreeQrMode mode=NativeFreeQrMode::Fee;
    int price=0;
    bool temporaryOnly=false;
    std::optional<NativeFreeQrRequest> requesting;
    QString link;
    qint64 expires=0,arrival=0,deadline=0;
    quint64 generation=0,menuGeneration=0;
};
// Source FreeCodes state and monotonic expiry, independent of animation ticks.
class NativeFreeQrController final : public QObject {
public:
    explicit NativeFreeQrController(QObject* parent=nullptr);
    std::function<bool()> contextValid;
    std::function<qint64()> nowMilliseconds,monotonicMilliseconds;
    std::function<void(quint64,NativeFreeQrRequest)> requestCode;
    std::function<void(const NativeFreeQrState&)> changed;
    std::function<void(QString)> notice;
    void setPlain(NativeOwnQrLink plain);
    void setPrice(int price);
    void request(NativeFreeQrRequest what);
    void complete(quint64 ticket,QString link,qint64 expires);
    void fail(quint64 ticket,QString error);
    void restore();
    void poll();
    void clockChanged();
    NativeFreeQrState value()const{return value_;}
    qint64 remainingMilliseconds()const{return value_.deadline-monotonic();}
    bool imageUsable()const;
private:
    bool current();
    qint64 utc()const;
    qint64 monotonic()const;
    void dropPending();
    void fee();
    void publish();
    void schedule();
    void notify(QString text);
    NativeOwnQrLink plain_;
    NativeFreeQrState value_;
    QTimer timer_;
    QElapsedTimer elapsed_;
    qint64 plainDeadline_=0;
    bool invalidated_=false;
};

class NativePeerQrFeePill final : public QWidget {
public:
    explicit NativePeerQrFeePill(QWidget* parent=nullptr);
    ~NativePeerQrFeePill() override;
    QPushButton* button()const;
    QPainterPath pillPath()const;
    void setPillPosition(int centerX,int top);
    void setAnimationsEnabled(bool enabled);
    void setColors(NativePeerQrColors colors);
    void setQrState(NativeFreeQrState state,qint64 remainingMilliseconds,
                    NativePeerQrColors colors);
protected:
    void paintEvent(QPaintEvent*) override;
private:
    struct State;
    std::unique_ptr<State> state_;
};


struct NativeQrPanelPhase {
    qint64 elapsed=0;
    bool shown=false,animating=false;
    std::optional<qint64> openedAtClose;
};
class NativePeerQrPanel final:public QWidget {
public:
    explicit NativePeerQrPanel(QWidget* parent=nullptr);
    ~NativePeerQrPanel()override;
    void setContent(QWidget* content,bool masked);
    void setIslandRect(QRect island);
    void setColors(QColor island,QColor open);
    void setToggled(bool shown,bool animated=true);
    bool toggled()const;
    double progress()const;
    NativeQrPanelPhase phase()const;
    QPainterPath glassPath()const;
    bool insideGlass(QPoint point)const;
    std::function<void()> changed,outsidePressed;
protected:
    void paintEvent(QPaintEvent*)override;
    void resizeEvent(QResizeEvent*)override;
    void mousePressEvent(QMouseEvent*)override;
private:
    void advance();
    void updateContent();
    struct State;
    std::unique_ptr<State> state_;
};
class NativePeerQrColorsPanel final:public QWidget {
public:
    explicit NativePeerQrColorsPanel(NativePeerQrPanel* parent);
    ~NativePeerQrColorsPanel()override;
    static int height_for_width(int width);
    void setSwatches(std::vector<NativeQrSwatch> swatches);
    void setSelected(std::optional<NativeQrThemeKey> key,bool animated=true);
    void scrollToSelected();
    std::function<void(NativeQrThemeKey)> picked;
protected:
    void paintEvent(QPaintEvent*)override;
    void mouseMoveEvent(QMouseEvent*)override;
    void mousePressEvent(QMouseEvent*)override;
    void mouseReleaseEvent(QMouseEvent*)override;
    void wheelEvent(QWheelEvent*)override;
    void keyPressEvent(QKeyEvent*)override;
    void resizeEvent(QResizeEvent*)override;
private:
    QRectF circleRect(int index)const;
    int circleAt(QPoint point)const;
    int selectedIndex()const;
    double circleSize()const;
    int scrollMaximum()const;
    struct State;
    std::unique_ptr<State> state_;
};

class NativePeerQrGiftsPanel final:public QWidget {
public:
    explicit NativePeerQrGiftsPanel(NativePeerQrPanel* parent);
    ~NativePeerQrGiftsPanel()override;
    void setGifts(std::vector<NativeQrSwatch> gifts,bool complete);
    void setLoading(bool loading,QString error={});
    void setBrowseShown(bool shown,bool own);
    void setColors(NativePeerQrColors colors);
    void setArtSource(NativeQrArtSource source);
    void setSelected(std::optional<NativeQrThemeKey> key,bool animated=true);
    void setAnimationsEnabled(bool enabled);
    void setAnimationOptions(bool interface,bool models);
    void scrollToSelected();
    int openHeight(int width)const;
    std::function<void(NativeQrSwatch)> picked;
    std::function<void()> browse,loadMore,openHeightChanged;
protected:
    void paintEvent(QPaintEvent*)override;
    void resizeEvent(QResizeEvent*)override;
    void mousePressEvent(QMouseEvent*)override;
    void mouseReleaseEvent(QMouseEvent*)override;
    void mouseMoveEvent(QMouseEvent*)override;
    void wheelEvent(QWheelEvent*)override;
    void showEvent(QShowEvent*)override;
    void hideEvent(QHideEvent*)override;
private:
    void relayout();
    void checkLoadMore();
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace telegram_like::client::app_desktop
