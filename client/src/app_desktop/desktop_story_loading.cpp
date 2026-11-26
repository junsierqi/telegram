#include "app_desktop/desktop_story_loading.h"

#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace telegram_like::client::app_desktop {
namespace {
constexpr int full=5760,minimum=360,maximum=4320;
constexpr qint64 sineDuration=1000,sinePeriod=3000,sineShift=1500;
int interpolate(int from,int to,double progress){return qRound(from+(to-from)*progress);}
double sine(double progress){return -.5*(std::cos(std::numbers::pi*progress)-1.);}
}

double NativeStoryVideoWaitingAnimation::opacity(qint64 now)const{
    if(!fading_)return fadeTarget_;
    const auto progress=std::clamp((now-fadeStarted_)/double(fadeDuration_),0.,1.);
    return fadeFrom_+(fadeTarget_-fadeFrom_)*progress;
}
void NativeStoryVideoWaitingAnimation::fadeTo(double target,qint64 now,int duration,bool animations){
    fadeFrom_=opacity(now);fadeTarget_=target;fadeStarted_=now;fadeDuration_=duration;fading_=animations;
}
void NativeStoryVideoWaitingAnimation::advance(qint64 now,bool animations){
    if(due_&&now>=*due_){
        const auto at=*due_;due_.reset();started_=std::max<qint64>(at,1);
        fadeTo(1.,at,500,animations);
    }
    if(fading_&&(!animations||now-fadeStarted_>=fadeDuration_))fading_=false;
    if(!waiting_&&!fading_)started_.reset();
}
void NativeStoryVideoWaitingAnimation::setWaiting(bool waiting,qint64 now,bool animations){
    advance(now,animations);if(waiting_==waiting)return;waiting_=waiting;
    if(waiting){
        if(started_){due_.reset();fadeTo(1.,now,200,animations);}
        else due_=now+500;
    }else{
        due_.reset();if(started_)fadeTo(0.,now,200,animations);
        advance(now,animations);
    }
}
void NativeStoryVideoWaitingAnimation::reset(){*this={};}
bool NativeStoryVideoWaitingAnimation::needsTicks(bool animations)const{
    return due_.has_value()||(started_&&(animations||fading_));
}
NativeStoryVideoWaitingState NativeStoryVideoWaitingAnimation::state(qint64 now,bool animations){
    advance(now,animations);if(!started_)return {};
    NativeStoryVideoWaitingState result{true,opacity(now),1.};
    if(!animations){result.length=full;return result;}
    const auto linear=full-int(((now*full)/1000)%full);
    if(now<=*started_){
        result.arcOpacity=(now-(*started_-sineDuration))/double(sineDuration);
        result.from=linear;result.length=interpolate(full,minimum,sine(std::clamp(result.arcOpacity,0.,1.)));return result;
    }
    const auto cycles=(now-*started_)/sinePeriod,relative=(now-*started_)%sinePeriod;
    const auto basic=int((linear+minimum+cycles*(full+minimum-maximum))%full);
    constexpr auto small=sineShift-sineDuration;
    if(relative<=small){result.from=basic-minimum;result.length=minimum;}
    else if(relative<=small+sineDuration){
        result.length=interpolate(minimum,maximum,sine((relative-small)/double(sineDuration)));result.from=basic-result.length;
    }else if(relative<=sinePeriod-sineDuration){result.from=basic-maximum;result.length=maximum;}
    else{
        const auto shrink=interpolate(0,maximum-minimum,sine((relative-(sinePeriod-sineDuration))/double(sineDuration)));
        result.from=basic-maximum;result.length=maximum-shrink;
    }
    return result;
}

void native_paint_story_video_waiting(QPainter& p,QRect outer,int outerWidth,
        NativeStoryVideoWaitingState state,bool rtl,bool animations,QColor background,QColor foreground){
    if(!state.active)return;
    p.save();p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);
    p.setOpacity(state.backgroundOpacity);p.setBrush(background);p.drawEllipse(outer);
    auto arc=outer.marginsRemoved(QMargins(3,3,3,3));
    if(rtl)arc.moveLeft(outerWidth-arc.x()-arc.width());
    p.setOpacity(state.arcOpacity);p.setBrush(Qt::NoBrush);
    QPen pen(foreground);pen.setWidthF(3);pen.setCapStyle(Qt::RoundCap);pen.setJoinStyle(Qt::RoundJoin);p.setPen(pen);
    if(animations)p.drawArc(arc,state.from,state.length);
    else{
        // anim::DrawStaticLoading: a clock, rather than a frozen spinning arc.
        const QRectF rect(arc);p.drawEllipse(rect);const auto center=rect.center();
        const auto first=QPointF(center.x(),rect.y()+4.5);const auto delta=center.y()-first.y();
        if(delta>0){QPainterPath path;path.moveTo(first);path.lineTo(center);path.lineTo(QPointF(center.x()+delta*2/3.,center.y()));p.drawPath(path);}
    }
    p.restore();
}

} // namespace telegram_like::client::app_desktop
