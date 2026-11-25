#pragma once

#include <QDateTime>
#include <QImage>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <optional>
#include <vector>

namespace telegram_like::client::app_desktop {

struct NativeStoryPhoto {
    QString id;
    QImage image;
    QDateTime posted;
    std::optional<int> views;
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
    void setInactive(bool inactive);
    void replacePhotos(std::vector<NativeStoryPhoto> photos);
    void setBottomShadow(QImage shadow);
    void poll();
    std::function<bool()> contextValid;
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
    std::vector<NativeStoryPhoto> photos_;
    int index_=0;
    QImage avatar_;
    QImage bottomShadow_;
    Clock clock_;
    QTimer timer_;
    qint64 elapsed_=0,last_=0;
    bool paused_=false,held_=false,menu_=false,layer_=false,inactive_=false,closed_=false;
};

} // namespace telegram_like::client::app_desktop
