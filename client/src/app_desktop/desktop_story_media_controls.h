#pragma once

#include <QObject>
#include <QRect>
#include <functional>
#include <memory>

class QWidget;

namespace telegram_like::client::app_desktop {

// Embedded Story header controls. Every surface belongs to the viewer; no
// separate popup window is created while hovering or fading.
class NativeStoryMediaControls final : public QObject {
public:
    struct State {
        bool video=false,silent=false,paused=false,inactive=false,retry=false;
        bool operator==(const State&)const=default;
    };
    explicit NativeStoryMediaControls(QWidget* viewer);
    ~NativeStoryMediaControls() override;
    void setState(State state);
    void place(QRect header,QRect content);
    void hidePopups();
    [[nodiscard]] qreal volume()const;
    std::function<void()> toggleRequested;
    std::function<void(qreal)> volumeChanged;
    std::function<void(bool)> tooltipShownChanged;
protected:
    bool eventFilter(QObject*,QEvent*)override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace telegram_like::client::app_desktop
