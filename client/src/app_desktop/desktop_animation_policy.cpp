#include "desktop_animation_policy.h"

#include <QCoreApplication>
#include <QEvent>
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <algorithm>
#include <vector>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace telegram_like::client::app_desktop {
namespace {

constexpr quint32 kAll=(1U<<11)-1;
struct Observer { QPointer<QObject> owner; std::function<void()> changed; };
class Policy final : public QObject {
public:
    explicit Policy(QObject* parent):QObject(parent) {
        poll_.setInterval(10000); connect(&poll_,&QTimer::timeout,this,[this] { reload(); }); poll_.start(); reload();
    }
    QString prefix() const { return preview?"preview/power/":"desktop/power/"; }
    std::optional<bool> battery() const {
        if(preview) return QSettings().value("preview/power/current_battery_saving",false).toBool();
        const auto forcedValue=qApp->property("nativeBatterySavingOverride"); if(forcedValue.isValid()) return forcedValue.toBool();
#ifdef Q_OS_WIN
        SYSTEM_POWER_STATUS status{};
        if(GetSystemPowerStatus(&status) && status.SystemStatusFlag<=1) return status.SystemStatusFlag==1;
#endif
        return std::nullopt;
    }
    void reload() {
        prune();
        QSettings settings; const auto keys=native_animation_keys(); quint32 next=0;
        for(int i=0;i<keys.size();++i) if(settings.value(prefix()+keys[i],true).toBool()) next|=quint32(1)<<i;
        const auto batteryNow=battery(); const bool force=settings.value(prefix()+"automatic",true).toBool() && batteryNow.value_or(false);
        if(initialized && next==allowed && force==forced && notifiedPreview==preview && batteryNow==lastBattery) return;
        initialized=true; allowed=next; forced=force; notifiedPreview=preview; lastBattery=batteryNow;
        prune(); const auto snapshot=observers; for(const auto& observer:snapshot) if(observer.owner) observer.changed();
    }
    void prune() { std::erase_if(observers,[](const auto& observer) { return !observer.owner; }); }
    bool preview=false,notifiedPreview=false,forced=false,initialized=false;
    quint32 allowed=kAll; std::vector<Observer> observers;
    std::optional<bool> lastBattery;
private:
    QTimer poll_;
};
Policy& policy() { static QPointer<Policy> value; if(!value) value=new Policy(QCoreApplication::instance()); return *value; }
bool motion_allowed(NativeAnimationCategory category) { return native_animation_allowed(NativeAnimationCategory::Interface) && native_animation_allowed(category); }
void finish_motion(QPointer<QVariantAnimation> animation) {
    if(!animation || animation->state()==QAbstractAnimation::Stopped) return;
    const auto sequence=animation->property("nativeMotionSequence"); const int loops=animation->loopCount(); animation->setLoopCount(1);
    if(!animation || animation->property("nativeMotionSequence")!=sequence) return;
    animation->setCurrentTime(animation->direction()==QAbstractAnimation::Backward?0:animation->duration());
    if(animation && animation->property("nativeMotionSequence")==sequence) { animation->stop(); if(animation && animation->property("nativeMotionSequence")==sequence && animation->loopCount()==1) animation->setLoopCount(loops); }
}
void track_motion(QVariantAnimation* animation,std::function<NativeAnimationCategory()> category) {
    const QPointer<QVariantAnimation> guard=animation;
    native_animation_watch(animation,[guard,category] { if(guard && !motion_allowed(category())) finish_motion(guard); });
    QObject::connect(animation,&QAbstractAnimation::stateChanged,animation,[guard,category](QAbstractAnimation::State state) {
        if(state!=QAbstractAnimation::Running || !guard) return;
        guard->setProperty("nativeMotionSequence",guard->property("nativeMotionSequence").toULongLong()+1);
        if(guard->property("nativeInstantMotion").toBool() || motion_allowed(category())) return;
        // Base-class/meta-object starts keep their caller's state setup intact.
        QTimer::singleShot(0,guard,[guard,category] { if(guard && !motion_allowed(category())) finish_motion(guard); });
    });
}
void start_motion(QVariantAnimation* animation,NativeAnimationCategory category,QAbstractAnimation::DeletionPolicy deletion,quint64& generation) {
    const auto epoch=++generation;
    if(motion_allowed(category)) { animation->QAbstractAnimation::start(deletion); return; }
    const int loops=animation->loopCount(); const QPointer<QVariantAnimation> guard=animation;
    animation->setProperty("nativeInstantMotion",true); animation->setLoopCount(1); animation->QAbstractAnimation::start(deletion);
    if(guard && epoch==generation && animation->state()==QAbstractAnimation::Running) animation->setCurrentTime(animation->direction()==QAbstractAnimation::Backward?0:animation->duration());
    if(guard) { animation->setProperty("nativeInstantMotion",false); if(epoch==generation && animation->loopCount()==1) animation->setLoopCount(loops); }
}
class TimerBinding final : public QObject {
public:
    TimerBinding(QTimer* timer,QObject* owner,std::function<bool()> wanted,NativeAnimationCategory category,std::function<void()> paused)
        :QObject(owner),timer_(timer),owner_(owner),wanted_(std::move(wanted)),paused_(std::move(paused)),category_(category) {
        owner->installEventFilter(this); native_animation_watch(this,[this] { sync(); }); queue();
    }
protected:
    bool eventFilter(QObject*,QEvent* event) override {
        if(event->type()==QEvent::Show || event->type()==QEvent::Hide || event->type()==QEvent::WindowStateChange) queue();
        return false;
    }
private:
    void queue() { if(queued_) return; queued_=true; QTimer::singleShot(0,this,[this] { queued_=false; sync(); }); }
    void sync() {
        if(!timer_ || !owner_) return;
        const bool allowed=native_animation_allowed(category_),wanted=wanted_();
        if(allowed && wanted) { if(!timer_->isActive()) timer_->start(); }
        else { timer_->stop(); if(!allowed && paused_) paused_(); }
    }
    QPointer<QTimer> timer_; QPointer<QObject> owner_; std::function<bool()> wanted_; std::function<void()> paused_; NativeAnimationCategory category_; bool queued_=false;
};

} // namespace

QStringList native_animation_keys() { return {"interface","stickers_panel","stickers_chat","emoji_panel","emoji_reactions","emoji_chat","chat_background","chat_spoiler","calls","emoji_status","chat_effects"}; }
bool native_animation_allowed(NativeAnimationCategory category) { const auto& state=policy(); return !state.forced && (state.allowed & (quint32(1)<<int(category))); }
bool native_animation_forced() { return policy().forced; }
bool native_animation_preview_scope() { return policy().preview; }
QString native_animation_settings_prefix() { return policy().prefix(); }
std::optional<bool> native_animation_battery_saving() { return policy().battery(); }
void native_animation_set_preview(bool preview) { auto& state=policy(); if(state.preview!=preview) { state.preview=preview; state.reload(); } }
void native_animation_reload() { policy().reload(); }
void native_animation_watch(QObject* owner,std::function<void()> changed) { auto& state=policy(); state.prune(); state.observers.push_back({owner,std::move(changed)}); }
void native_animation_bind_timer(QTimer* timer,QObject* owner,std::function<bool()> wanted,NativeAnimationCategory category,std::function<void()> paused) { new TimerBinding(timer,owner,std::move(wanted),category,std::move(paused)); }

NativeVariantAnimation::NativeVariantAnimation(QObject* parent):QVariantAnimation(parent) { track_motion(this,[this] { return category_; }); }
void NativeVariantAnimation::start(DeletionPolicy deletion) { start_motion(this,category_,deletion,generation_); }
NativePropertyAnimation::NativePropertyAnimation(QObject* parent):QPropertyAnimation(parent) { track_motion(this,[this] { return category_; }); }
NativePropertyAnimation::NativePropertyAnimation(QObject* target,const QByteArray& name,QObject* parent):QPropertyAnimation(target,name,parent) { track_motion(this,[this] { return category_; }); }
void NativePropertyAnimation::start(DeletionPolicy deletion) { start_motion(this,category_,deletion,generation_); }

} // namespace telegram_like::client::app_desktop
