#pragma once

#include <QPropertyAnimation>
#include <QVariantAnimation>
#include <QStringList>
#include <functional>
#include <optional>

class QTimer;

namespace telegram_like::client::app_desktop {

// Source PowerSaving flag order; preferences store allowed, not disabled bits.
enum class NativeAnimationCategory { Interface, StickersPanel, StickersChat, EmojiPanel, EmojiReactions, EmojiChat, ChatBackground, ChatSpoiler, Calls, EmojiStatus, ChatEffects };
[[nodiscard]] QStringList native_animation_keys();
[[nodiscard]] bool native_animation_allowed(NativeAnimationCategory category);
[[nodiscard]] bool native_animation_forced();
[[nodiscard]] bool native_animation_preview_scope();
[[nodiscard]] QString native_animation_settings_prefix();
[[nodiscard]] std::optional<bool> native_animation_battery_saving();
void native_animation_set_preview(bool preview);
void native_animation_reload();
void native_animation_watch(QObject* owner,std::function<void()> changed);
// Decorative timers only. Callers retain functional request/expiry/media clocks.
void native_animation_bind_timer(QTimer* timer,QObject* owner,std::function<bool()> wanted,
    NativeAnimationCategory category=NativeAnimationCategory::Interface,std::function<void()> paused={});

class NativeVariantAnimation final : public QVariantAnimation {
    Q_OBJECT
public:
    explicit NativeVariantAnimation(QObject* parent=nullptr);
    void start(DeletionPolicy policy=KeepWhenStopped);
    void setNativeCategory(NativeAnimationCategory category) { category_=category; }
    [[nodiscard]] NativeAnimationCategory nativeCategory() const { return category_; }
private:
    NativeAnimationCategory category_=NativeAnimationCategory::Interface;
    quint64 generation_=0;
};

class NativePropertyAnimation final : public QPropertyAnimation {
    Q_OBJECT
public:
    explicit NativePropertyAnimation(QObject* parent=nullptr);
    NativePropertyAnimation(QObject* target,const QByteArray& property,QObject* parent=nullptr);
    void start(DeletionPolicy policy=KeepWhenStopped);
    void setNativeCategory(NativeAnimationCategory category) { category_=category; }
    [[nodiscard]] NativeAnimationCategory nativeCategory() const { return category_; }
private:
    NativeAnimationCategory category_=NativeAnimationCategory::Interface;
    quint64 generation_=0;
};

} // namespace telegram_like::client::app_desktop
