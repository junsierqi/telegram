#pragma once

#include "app_desktop/desktop_rich_text.h"
#include "app_desktop/desktop_story_media.h"
#include "app_desktop/desktop_story_loading.h"

#include <QDateTime>
#include <QAbstractButton>
#include <QMenu>
#include <QScrollArea>
#include <QImage>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <array>
#include <optional>
#include <vector>
#include <memory>

namespace telegram_like::client::app_desktop {

struct NativeStoryViewPeer {
    QString id,name;
    QImage avatar,photo;
    bool operator==(const NativeStoryViewPeer&)const=default;
};
enum class NativeStoryViewKind {Viewed,Forwarded,Reposted};
struct NativeStoryViewEntry {
    NativeStoryViewPeer peer;
    QDateTime date;
    NativeStoryViewKind kind=NativeStoryViewKind::Viewed;
    QString reaction,status;
    QString id;
    bool operator==(const NativeStoryViewEntry&)const=default;
};
struct NativeStoryViewsSnapshot {
    std::vector<NativeStoryViewPeer> recent;
    std::vector<NativeStoryViewEntry> entries;
    int total=0,reactions=0;
    quint64 revision=0;
    bool operator==(const NativeStoryViewsSnapshot&)const=default;
};
struct NativeStoryRecentViewsGeometry {QRect widget;QPoint avatars,text;int avatarsWidth=0;};
class NativeStoryViewPointerPolicy {
public:
    void reset(QPoint origin){origin_=origin;motions_=0;}
    void moved(){if(motions_<7)++motions_;}
    [[nodiscard]] bool permits(QPoint global,int dragDistance)const{return motions_>6||(origin_-global).manhattanLength()>dragDistance;}
private:
    QPoint origin_;
    int motions_=0;
};
[[nodiscard]] NativeStoryRecentViewsGeometry native_story_recent_views_geometry(QRect outer,int count,int textWidth,int textHeight);
[[nodiscard]] QImage native_story_recent_avatar(const QImage& image,bool topMost,qreal pixelRatio);
class NativeStoryRecentViewsBar final : public QWidget {
public:
    explicit NativeStoryRecentViewsBar(QWidget* parent);
    std::function<void()> openRequested;
    std::function<bool()> contextValid;
    QColor textColor=Qt::white;
    std::function<QSize(const QString&)> measureCounter;
    std::function<void(QPainter&,QRect,const QString&)> paintCounter;
    void setData(std::optional<int> views,std::optional<NativeStoryViewsSnapshot> snapshot);
    void setOuter(QRect outer);
    [[nodiscard]] QString counterText()const{return text_;}
    [[nodiscard]] bool canOpen()const;
    [[nodiscard]] NativeStoryRecentViewsGeometry partsGeometry()const{return parts_;}
protected:
    void paintEvent(QPaintEvent*)override;
    void mousePressEvent(QMouseEvent*)override;
    void mouseReleaseEvent(QMouseEvent*)override;
private:
    void refresh();
    QRect outer_;
    QString text_;
    std::optional<int> views_;
    std::optional<NativeStoryViewsSnapshot> snapshot_;
    NativeStoryRecentViewsGeometry parts_;
    std::array<QImage,4> avatarCache_;
    std::array<qint64,4> avatarKeys_{};
};
class NativeStoryViewRow final : public QAbstractButton {
public:
    explicit NativeStoryViewRow(QWidget* parent);
    ~NativeStoryViewRow()override;
    void setEntry(std::optional<NativeStoryViewEntry> entry);
    void setSelected(bool selected);
    std::function<bool()> contextValid;
    std::function<void(const NativeStoryViewEntry&)> activated;
    std::function<void()> hovered;
    std::function<void()> emptyActivated;
    std::function<bool(QPoint)> pointerAllowed;
    std::function<void(QPoint)> pointerMoved,draggedOutside,releasedOutside;
    std::function<void()> pointerCancelled;
    std::function<void(QPointF,QRect)> pressEffect;
    std::function<void()> releaseEffect,clearEffect;
    std::function<void(QPainter&)> paintEffect;
    // The app can provide its shared native rich-text/emoji painter.
    std::function<void(QPainter&,const NativeStoryViewEntry&,bool)> paintText;
    QColor background{41,45,51},backgroundOver{53,59,68},foreground=Qt::white,subtext{255,255,255,128};
    QImage dateIcon,dateIconOver,reactionImage;
    QPoint dateIconPosition{50,16};
    int scrollBarSkip=0;
    void cancelPointer(bool invalidate=false);
protected:
    void paintEvent(QPaintEvent*)override;
    void enterEvent(QEnterEvent*)override;
    void leaveEvent(QEvent*)override;
    void mousePressEvent(QMouseEvent*)override;
    void mouseMoveEvent(QMouseEvent*)override;
    void mouseReleaseEvent(QMouseEvent*)override;
    void hideEvent(QHideEvent*)override;
private:
    std::optional<NativeStoryViewEntry> entry_;
    bool selected_=false;
    Qt::MouseButton pointerButton_=Qt::NoButton;
    bool invalidated_=false;
};

enum class NativeStoryLoadState {Ready,Loading,Stopped};
struct NativeStoryPhoto {
    QString id;
    QImage image;
    QDateTime posted;
    std::optional<int> views;
    QImage thumbnail;
    NativeStoryLoadState load=NativeStoryLoadState::Ready;
    std::optional<double> downloadProgress;
    NativeRichTextState caption;
    std::optional<NativeStoryViewsSnapshot> viewers;
    std::optional<NativeStoryVideo> video;
};
struct NativeStoryRadialState {double opacity=0;int from=0,length=0;bool active=false;};
enum class NativeCaptionScrollPhase {None,Begin,Update,Momentum,End};
struct NativeCaptionScrollState {
    int fullSize=0,visibleFrom=0,visibleTill=0;
    bool operator==(const NativeCaptionScrollState&)const=default;
};
struct NativeCaptionBarGeometry {QRect area,thumb;};
[[nodiscard]] NativeCaptionBarGeometry native_caption_bar_geometry(NativeCaptionScrollState state,int width,int height);
// Default Ui::ScrollArea geometry; the owner supplies the vertical3px inset.
[[nodiscard]] NativeCaptionBarGeometry native_scroll_area_bar_geometry(NativeCaptionScrollState state,int width,int height);
class NativeCaptionScrollBar final : public QWidget {
public:
    explicit NativeCaptionScrollBar(QWidget* parent);
    std::function<void(int)> scrollTo;
    std::function<bool()> animationAllowed;
    QColor trackColor{0,0,0,26},trackOverColor{0,0,0,44},thumbColor{0,0,0,83},thumbOverColor{0,0,0,122};
    void setScrollState(NativeCaptionScrollState state);
    void setScrollAreaStyle();
    void setShown(bool shown);
    void stop();
    [[nodiscard]] NativeCaptionBarGeometry barGeometry()const{return geometry_;}
protected:
    bool event(QEvent*)override;
    void paintEvent(QPaintEvent*)override;
    void resizeEvent(QResizeEvent*)override;
    void enterEvent(QEnterEvent*)override;
    void leaveEvent(QEvent*)override;
    void mouseMoveEvent(QMouseEvent*)override;
    void mousePressEvent(QMouseEvent*)override;
    void mouseReleaseEvent(QMouseEvent*)override;
    void hideEvent(QHideEvent*)override;
    void wheelEvent(QWheelEvent*)override;
private:
    struct Fade {double from=0,to=0;qint64 started=0;};
    void refreshGeometry();
    void retarget(Fade& fade,double target);
    [[nodiscard]] double value(const Fade& fade)const;
    void highlight(bool before);
    [[nodiscard]] int scaleToBar(int delta)const;
    QTimer hideTimer_,animationTimer_;
    NativeCaptionScrollState state_;
    NativeCaptionBarGeometry geometry_;
    Fade shownFade_,overFade_,highlightFade_;
    bool shown_=false,over_=false,overBar_=false,dragging_=false;
    bool scrollAreaStyle_=false;
    QPoint dragPosition_;
    int dragOverscroll_=0;
};
class NativeStoryViewsMenu final : public QMenu {
public:
    explicit NativeStoryViewsMenu(QWidget* parent);
    ~NativeStoryViewsMenu()override;
    std::function<bool()> contextValid;
    std::function<void(const NativeStoryViewEntry&)> chosen;
    std::function<void()> activating;
    std::function<void(int)> requestMore;
    std::function<void(NativeStoryViewRow*,const NativeStoryViewEntry&)> configureRow;
    std::function<void(NativeStoryViewRow*)> configureSurface;
    std::function<bool()> animationAllowed;
    void setSnapshot(NativeStoryViewsSnapshot snapshot);
    void popupAbove(QRect anchor);
    [[nodiscard]] int rowCount()const{return int(rows_.size());}
    [[nodiscard]] int pageLimit()const{return limit_;}
protected:
    void keyPressEvent(QKeyEvent*)override;
    void hideEvent(QHideEvent*)override;
private:
    void rebuild();
    void updateScrollBar();
    void selectRow(int index);
    void dragTo(QPoint global);
    void releaseTo(QPoint global);
    [[nodiscard]] int rowAt(QPoint global)const;
    QWidget* padded_=nullptr;
    QWidget* body_=nullptr;
    QScrollArea* scroll_=nullptr;
    NativeCaptionScrollBar* bar_=nullptr;
    std::vector<NativeStoryViewRow*> rows_;
    NativeStoryViewsSnapshot snapshot_;
    int limit_=50,selected_=-1,requested_=0;
    bool rebuilding_=false;
    NativeStoryViewPointerPolicy pointer_;
    QString dragEntry_,dragPeer_;
    bool crossDrag_=false;
    int dragRow_=-1;
};
struct NativeCaptionElasticState {
    int offset=0,accumulated=0;
    double velocity=0;
    bool returning=false;
};
// ElasticScroll Real sides with zero default/pull distance, as used by the
// original CaptionFullView. Event timestamps and receipt clocks are distinct;
// styleScalePercent is logical interface scaling, not the display's pixel ratio.
class NativeCaptionElasticMotion {
public:
    void track(NativeCaptionScrollPhase phase,int delta,qint64 eventTime,qint64 now,int styleScalePercent=100);
    void addOverscroll(int delta,bool touch=false,int styleScalePercent=100);
    // ReconcileStretchAndScroll consumes reverse input1:1 before the force
    // mapping. Callers cancel a return for new direct input before this step.
    [[nodiscard]] int reconcile(int delta);
    void startReturn(int side,qint64 now);
    void advance(qint64 now,bool animations=true);
    void cancelReturn();
    void reset();
    [[nodiscard]] NativeCaptionElasticState state()const{return {offset_,accumulated_,velocity_,returning_};}
private:
    void finish();
    int offset_=0,accumulated_=0,pending_=0,side_=0;
    qint64 lastEvent_=0,velocityTime_=0,returnStart_=0;
    double velocity_=0,x0_=0,v0_=0,peak_=0;
    bool lastMomentum_=false,returning_=false;
};
// Source touchUpdateSpeed/touchDeaccelerate. QPoint's integer operations are
// intentional: smoothing and flick deltas must use the original rounding.
class NativeCaptionTouchVelocity {
public:
    void sample(QPoint position,qint64 now,bool automatic=false);
    void decelerate(int elapsed);
    void reset();
    [[nodiscard]] QPoint speed()const{return speed_;}
    [[nodiscard]] QPoint delta(int elapsed)const{return speed_*elapsed/1000;}
private:
    QPoint position_,speed_;
    qint64 time_=0;
    bool valid_=false;
};
// Ui::RadialAnimation arithmetic; photo callers apply the source350ms shift.
class NativeStoryRadialAnimation {
public:
    void start(double progress,qint64 now);
    void update(double progress,bool finished,qint64 now,bool animations=true);
    void stop();
    [[nodiscard]] NativeStoryRadialState state(bool rtl=false,bool animations=true)const;
private:
    qint64 first_=0,lastStart_=0,lastTime_=0;
    double from_=0,to_=0,current_=0,rotation_=0,opacity_=0;
    bool active_=false,finished_=false;
};
struct NativeStoryLayout {
    QRect content,header,slider,views;
    bool outsideHeader=false;
};

// Photo/video playback. The controller supplies guarded menus, source
// navigation/title controls and account ownership when integrating this widget.
class NativeStoriesPhotoViewer final : public QWidget {
public:
    using Clock=std::function<qint64()>;
    NativeStoriesPhotoViewer(std::vector<NativeStoryPhoto> photos,int index,
        QImage avatar={},QWidget* parent=nullptr,Clock clock={});
    ~NativeStoriesPhotoViewer() override;
    [[nodiscard]] static NativeStoryLayout layoutFor(QSize size,int topNotch=0);
    [[nodiscard]] static QString timestamp(QDateTime posted,QDateTime now);
    [[nodiscard]] NativeStoryLayout storyLayout() const;
    [[nodiscard]] QRect headerInfoRect() const;
    [[nodiscard]] QRect radialRect()const;
    [[nodiscard]] NativeStoryRadialState radialState()const;
    [[nodiscard]] NativeStoryVideoWaitingState videoWaitingState()const;
    void setVideoWaiting(bool waiting);
    [[nodiscard]] bool imageReady()const;
    [[nodiscard]] QImage currentMediaFrame()const;
    [[nodiscard]] const NativeStoryPhoto& currentPhoto() const;
    [[nodiscard]] int currentIndex() const {return index_;}
    [[nodiscard]] double progress() const;
    [[nodiscard]] qint64 playback_position_ms() const;
    [[nodiscard]] bool paused() const {return paused_;}
    [[nodiscard]] bool playbackRunning() const;
    [[nodiscard]] bool closed() const {return closed_;}
    [[nodiscard]] QString counterText() const;
    void step(int delta);
    void set_owner_name(const QString& name);
    void set_embedded_layout(bool enabled);
    void setPaused(bool paused);
    void setMenuPaused(bool paused);
    void setLayerPaused(bool paused);
    void setCaptionPaused(bool paused);
    void setContentFade(double opacity);
    void setInactive(bool inactive);
    void replacePhotos(std::vector<NativeStoryPhoto> photos);
    void setBottomShadow(QImage shadow);
    void setThumbnailPrepare(std::function<QImage(QImage)> prepare);
    void poll();
    std::function<bool()> contextValid;
    std::function<bool()> animationAllowed;
    std::function<void()> selectionChanged,closedRequested;
    std::function<void(int)> navigation_starting;
    std::function<void()> geometryChanged,destructionCleanup;
    std::function<void()> copyRequested,saveRequested;
    std::function<void()> playbackError;
    std::function<void(QPoint)> contextMenuRequested;
protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched,QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
private:
    [[nodiscard]] bool playing() const;
    [[nodiscard]] bool playbackAllowed()const;
    void syncVideo();
    void syncMediaControls();
    void resetVideo();
    void refreshIdentity();
    void pollLoading();
    void syncLoading();
    std::vector<NativeStoryPhoto> photos_;
    int index_=0;
    QString owner_name_ = QStringLiteral("My Story");
    bool embedded_layout_ = false;
    QImage avatar_;
    QImage bottomShadow_;
    Clock clock_;
    QTimer timer_;
    QTimer loading_timer_;
    NativeStoryRadialAnimation radial_;
    QString radialId_;
    std::function<QImage(QImage)> thumbnailPrepare_;
    QImage preparedThumbnail_;
    qint64 thumbnailKey_=0;
    qint64 elapsed_=0,last_=0;
    double contentFade_=0;
    bool paused_=false,held_=false,menu_=false,layer_=false,caption_=false,inactive_=false,closed_=false,tooltip_=false;
    struct VideoState;
    std::unique_ptr<VideoState> video_;
};

} // namespace telegram_like::client::app_desktop
