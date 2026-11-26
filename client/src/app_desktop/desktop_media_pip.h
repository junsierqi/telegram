#pragma once

#include <QImage>
#include <QPointer>
#include <QWidget>
#include <functional>
#include <memory>

namespace telegram_like::client::app_desktop {

class NativeStoryVideoWaitingAnimation;

// Presentation and input only. The media viewer retains its existing decoder.
class NativeMediaPip final : public QWidget {
public:
    struct State {
        QImage frame;
        qint64 position=0,duration=0;
        qreal volume=1.;
        bool paused=true,ended=false,waiting=false;
    };
    struct Areas {
        QRect close,enlarge,volume,volumeSlider,play,seek;
    };
    explicit NativeMediaPip(QWidget* screenOwner);
    ~NativeMediaPip() override;
    void setState(State state);
    void inheritWaiting(const NativeStoryVideoWaitingAnimation& animation,qint64 now);
    void present();
    // Owner retirement never dispatches the user-close callback.
    void retire();
    void cancelInteraction();
    void setContentGeometry(QRect geometry,QRect available);
    [[nodiscard]] QRect contentRect()const;
    [[nodiscard]] QRect contentGeometry()const;
    [[nodiscard]] Areas areas()const;
    [[nodiscard]] static QRect normalizedGeometry(QRect requested,QSize ratio,QRect available);
    [[nodiscard]] static QRect snappedGeometry(QRect geometry,QRect available);
    std::function<void()> toggleRequested,restoreRequested,closeRequested;
    std::function<void(qint64,bool)> seekRequested;
    std::function<void(qreal)> volumeChanged;
protected:
    void paintEvent(QPaintEvent*)override;
    void resizeEvent(QResizeEvent*)override;
    void mouseMoveEvent(QMouseEvent*)override;
    void mousePressEvent(QMouseEvent*)override;
    void mouseReleaseEvent(QMouseEvent*)override;
    void mouseDoubleClickEvent(QMouseEvent*)override;
    void leaveEvent(QEvent*)override;
    void closeEvent(QCloseEvent*)override;
private:
    enum class Hit {None,Body,Close,Enlarge,Volume,VolumeSlider,Seek};
    Hit hit(QPoint point)const;
    void hover(Hit hit);
    void updateSeek(QPoint point,bool finished);
    void updateVolume(QPoint point);
    void savePosition();
    QRect availableAt(QPoint point)const;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::app_desktop
