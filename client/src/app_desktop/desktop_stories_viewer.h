#pragma once

#include "app_desktop/desktop_rich_text.h"

#include <QDateTime>
#include <QImage>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <optional>
#include <vector>

namespace telegram_like::client::app_desktop {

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
};
struct NativeStoryRadialState {double opacity=0;int from=0,length=0;bool active=false;};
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

// Photo playback foundation. The controller supplies guarded menus, source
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
    [[nodiscard]] bool imageReady()const{return !currentPhoto().image.isNull();}
    [[nodiscard]] const NativeStoryPhoto& currentPhoto() const;
    [[nodiscard]] int currentIndex() const {return index_;}
    [[nodiscard]] double progress() const;
    [[nodiscard]] bool paused() const {return paused_;}
    [[nodiscard]] bool playbackRunning() const;
    [[nodiscard]] bool closed() const {return closed_;}
    [[nodiscard]] QString counterText() const;
    void step(int delta);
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
    std::function<void()> geometryChanged,destructionCleanup;
    std::function<void()> copyRequested,saveRequested;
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
    void refreshIdentity();
    void pollLoading();
    void syncLoading();
    std::vector<NativeStoryPhoto> photos_;
    int index_=0;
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
    bool paused_=false,held_=false,menu_=false,layer_=false,caption_=false,inactive_=false,closed_=false;
};

} // namespace telegram_like::client::app_desktop
