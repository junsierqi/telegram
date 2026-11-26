#pragma once

#include <QWidget>
#include <functional>
#include <memory>

namespace telegram_like::client::app_desktop {

// Core PlaybackControls geometry and input, shared with the media viewer.
// Position and duration always come from the decoder, never a UI timer.
class NativeMediaPlaybackControls final : public QWidget {
public:
    struct State {
        qint64 position=0,duration=0;
        qreal volume=1.;
        bool paused=true,ended=false,fullScreen=false,ready=false,retry=false;
    };
    explicit NativeMediaPlaybackControls(QWidget* parent);
    ~NativeMediaPlaybackControls() override;
    void setState(State state);
    // Retire pointer/wheel state before changing media or closing the viewer.
    void cancelInteraction();
    void setFadeOpacity(qreal opacity);
    [[nodiscard]] bool interacting() const;
    [[nodiscard]] static QString durationText(qint64 milliseconds);
    std::function<void()> toggleRequested,fullScreenRequested;
    std::function<void(qint64,bool)> seekRequested;
    std::function<void(qreal)> volumeChanged;
protected:
    void resizeEvent(QResizeEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
private:
    void layoutControls();
    void refreshTimes();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::app_desktop
