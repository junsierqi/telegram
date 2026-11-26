#pragma once

#include <QColor>
#include <QRect>
#include <QtGlobal>
#include <optional>

class QPainter;

namespace telegram_like::client::app_desktop {

struct NativeStoryVideoWaitingState {
    bool active=false;
    double backgroundOpacity=0.,arcOpacity=0.;
    int from=0,length=0;
};

// Streaming::Document waiting transitions and Ui::InfiniteRadialAnimation.
// The clock is explicit so a pending wait never invents download progress.
class NativeStoryVideoWaitingAnimation final {
public:
    void setWaiting(bool waiting,qint64 now,bool animations=true);
    void reset();
    [[nodiscard]] NativeStoryVideoWaitingState state(qint64 now,bool animations=true);
    [[nodiscard]] bool needsTicks(bool animations=true)const;
private:
    void advance(qint64 now,bool animations);
    void fadeTo(double target,qint64 now,int duration,bool animations);
    [[nodiscard]] double opacity(qint64 now)const;
    bool waiting_=false,fading_=false;
    std::optional<qint64> due_,started_;
    qint64 fadeStarted_=0;
    int fadeDuration_=0;
    double fadeFrom_=0.,fadeTarget_=0.;
};

// The source streamed-media consumer uses independent background/arc opacity.
void native_paint_story_video_waiting(QPainter& painter,QRect outer,int outerWidth,
    NativeStoryVideoWaitingState state,bool rtl,bool animations,
    QColor background,QColor foreground);

} // namespace telegram_like::client::app_desktop
