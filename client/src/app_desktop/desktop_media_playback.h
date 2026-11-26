#pragma once

#include <QWidget>
#include "app_desktop/desktop_media_timestamps.h"
#include <functional>
#include <memory>
#include <optional>

namespace telegram_like::client::app_desktop {

// Core PlaybackControls geometry and input, shared with the media viewer.
// Position and duration always come from the decoder, never a UI timer.
class NativeMediaPlaybackControls final : public QWidget {
public:
    struct State {
        qint64 position=0,duration=0;
        qreal volume=1.;
        bool paused=true,ended=false,fullScreen=false,ready=false,retry=false;
        qreal speed=1.;
    };
    explicit NativeMediaPlaybackControls(QWidget* parent);
    ~NativeMediaPlaybackControls() override;
    void setState(State state);
    // Retire pointer/wheel state before changing media or closing the viewer.
    void cancelInteraction();
    void setFadeOpacity(qreal opacity);
    void setSettingsActive(bool active);
    void setCaption(const QString& text,qint64 duration);
    bool hasTimestamps()const;
    std::optional<NativeMediaTimestamp> nextTimestamp(qreal progress)const;
    std::optional<NativeMediaTimestamp> prevTimestamp(qreal progress)const;
    [[nodiscard]] bool interacting() const;
    [[nodiscard]] static QString durationText(qint64 milliseconds);
    std::function<void()> toggleRequested,fullScreenRequested,pictureInPictureRequested;
    std::function<void(qint64,bool)> seekRequested;
    std::function<void(qreal)> volumeChanged;
    std::function<void(QPoint)> settingsRequested;
protected:
    void resizeEvent(QResizeEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
private:
    void layoutControls();
    void refreshTimes();
    void updateChapterLabel();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Source speed menu slider: preview is immediate, decoder changes commit on
// release or the1000ms debounce. Destruction cancels uncommitted work.
class NativeMediaSpeedSlider final : public QWidget {
public:
    explicit NativeMediaSpeedSlider(qreal speed,QWidget* parent=nullptr);
    ~NativeMediaSpeedSlider() override;
    void setSpeed(qreal speed);
    void cancelInteraction();
    [[nodiscard]] qreal speed()const;
    [[nodiscard]] bool interacting()const;
    [[nodiscard]] static qreal normalizedSpeed(qreal speed);
    [[nodiscard]] static qreal speedAt(qreal position);
    std::function<void(qreal,bool)> changed;
protected:
    void resizeEvent(QResizeEvent*)override;
    void paintEvent(QPaintEvent*)override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// OverlayWidget's temporary hold gesture is independent of the saved speed
// menu. Its owner applies rates to the current decoder without persistence.
class NativeMediaSpeedBoost final : public QWidget {
public:
    enum class Release { None, Tap, Held };
    explicit NativeMediaSpeedBoost(QWidget* parent);
    ~NativeMediaSpeedBoost() override;
    void begin(qreal savedSpeed,bool mouse,int x=0);
    void movePointer(int x);
    Release finish(bool mouse);
    void cancel();
    bool pending()const;
    bool active()const;
    qreal speed()const;
    std::function<bool()> current;
    std::function<void(qreal)> applySpeed;
protected:
    void paintEvent(QPaintEvent*)override;
private:
    void stop(bool animate);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::app_desktop
